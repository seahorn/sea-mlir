// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- NarrowStep.h - --narrow-offsets as a step of a run -------*- C++ -*-===//
//
//  ReadObjects  the object the addresses of a read index lie in. Two steps
//               ask for it: NarrowStep and --ack-own; one object per run,
//               for its cache.
//  NarrowStep   --narrow-offsets (docs/design/Ackermann.md, "Narrowed
//               offsets"): the read indices that may be narrowed, given to
//               every Ackermannizer of the run; the counters of the choice;
//               the `vc.narrow*` lines and the A-INB sites of the ledger.
//               Each run (a retry, a part of a split) makes its own, so the
//               counters start from zero there.
//
// The Ackermannizer narrows, and counts what it narrowed
// (Ackermannizer::Stats). The proof of the narrowed indices, --narrow-check,
// is in NarrowCheck.h.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_NARROWSTEP_H
#define SEA_VC_TOOL_NARROWSTEP_H

#include "OptionRules.h"
#include "RunMode.h"
#include "sea/Expr/Ackermann.hh"
#include "sea/Expr/BaseRegistry.hh"
#include "sea/Expr/SeaMRules.hh"
#include "sea/Support/Assume.h"
#include "sea/Support/Stats.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace sea::vcrun {

class ReadObjects {
public:
  using Read = expr::AccessOrigins::Entry;

  struct Object {
    enum class State {
      Known,    // every address of the read is in this one object
      NoObject, // no address, an unknown object, or several
      Size,     // one object, of size 0 or 2^63 and more
    };
    State state = State::NoObject;
    // Known only:
    expr::Expr base;      ///< erased, as the query has it
    unsigned k = 0;       ///< the least width with 2^k >= size
    bool aligned = false; ///< the placed base is a multiple of 2^k
  };

  /// The entries of \p reads stay where they are while this object lives.
  ReadObjects(const expr::AccessOrigins &reads, const expr::BaseRegistry &bases,
              const expr::seam::Rules &rules)
      : bases(bases), rules(rules) {
    for (const auto &kv : reads.byIndex)
      ordered.push_back(&kv.second);
    std::sort(ordered.begin(), ordered.end(), [](const Read *a, const Read *b) {
      return a->key->getId() < b->key->getId();
    });
  }

  /// The reads in a deterministic order.
  const std::vector<const Read *> &inOrder() const { return ordered; }

  /// Computed once, at the first call for \p read: it makes terms (the
  /// offsets of the views) and counts them (view.offset-*).
  const Object &of(const Read &read) {
    auto [it, isNew] = cache.try_emplace(&read);
    if (isNew)
      it->second = find(read);
    return it->second;
  }

private:
  Object find(const Read &read) const {
    Object r;
    expr::Expr base;
    const expr::ObjectBase *object = nullptr;
    for (const expr::Expr &addr : read.addrs) {
      // the address, or each leaf of an ite of addresses (a pointer phi),
      // is in one object
      std::vector<expr::Expr> leaves, stack{addr};
      while (!stack.empty()) {
        expr::Expr x = stack.back();
        stack.pop_back();
        if (expr::isOpX<expr::ITE>(x)) {
          stack.push_back(expr::Expr(x->arg(1)));
          stack.push_back(expr::Expr(x->arg(2)));
          continue;
        }
        leaves.push_back(x);
        if (leaves.size() > expr::Ackermannizer::kMaxSplitLeaves)
          return r;
      }
      for (const expr::Expr &x : leaves) {
        std::optional<expr::seam::PtrView> v = rules.view(x);
        const expr::ObjectBase *o = v ? bases.lookup(v->base) : nullptr;
        if (!o || (base && base != v->base))
          return r;
        base = v->base;
        object = o;
      }
    }
    if (!object)
      return r;
    if (object->size.isZero() || object->size.getActiveBits() > 63) {
      r.state = Object::State::Size;
      return r;
    }
    r.state = Object::State::Known;
    r.base = rules.erase(base);
    r.k = std::max(1u, (object->size - 1).getActiveBits());
    r.aligned = expr::BaseRegistry::alignedTo(*object, r.k);
    return r;
  }

  const expr::BaseRegistry &bases;
  const expr::seam::Rules &rules;
  std::vector<const Read *> ordered;
  std::unordered_map<const Read *, Object> cache;
};

class NarrowStep {
public:
  /// An index that may be narrowed, for the check: the read addresses it had
  /// and the object they are in.
  struct Site {
    expr::Expr key, base;
    unsigned k;
    std::vector<expr::Expr> addrs;
  };
  /// The counters of a lowering; null: the query was not lowered, which
  /// --ackermannize=auto decides after the step is made.
  using Lowered = const expr::Ackermannizer::Stats *;

  /// With the premises only (A-INB implies them): a run without them, such
  /// as the one after an out-of-object fallback, narrows nothing. --seam is
  /// no condition here: optionRules refuse --narrow-offsets without it.
  NarrowStep(const Checked<NarrowOptions> &options, const RunMode &mode)
      : isAsked(options->offsets), isOn(options->offsets && mode.premises) {}
  // the Ackermannizers hold a pointer to the table
  NarrowStep(const NarrowStep &) = delete;
  NarrowStep &operator=(const NarrowStep &) = delete;

  /// --narrow-offsets is given, whether or not it runs.
  bool asked() const { return isAsked; }
  bool on() const { return isOn; }

  /// Chooses the indices whose every select is an own read of a program load
  /// (Rules::noteOwnReads) into one object of known size; nothing with the
  /// step off.
  void build(ReadObjects &objects) {
    if (!isOn)
      return;
    for (const ReadObjects::Read *read : objects.inOrder()) {
      ++count.indices;
      if (read->many) {
        ++count.many;
        continue;
      }
      if (read->shadow) {
        ++count.shadow;
        continue;
      }
      if (read->shared) {
        ++count.shared;
        continue;
      }
      if (read->notOwn) {
        ++count.notOwn;
        continue;
      }
      const ReadObjects::Object &object = objects.of(*read);
      if (object.state == ReadObjects::Object::State::NoObject) {
        ++count.noObject;
        continue;
      }
      if (object.state == ReadObjects::Object::State::Size) {
        ++count.size;
        continue;
      }
      ++(object.aligned ? count.baseAligned : count.baseUnaligned);
      table.byIndex.emplace(read->key.get(),
                            expr::NarrowTable::Entry{object.base, object.k});
      chosen.push_back({read->key, object.base, object.k, read->addrs});
    }
  }

  /// Makes \p ack narrow the chosen reads. The step outlives \p ack.
  void apply(expr::Ackermannizer &ack) const {
    if (isOn)
      ack.setNarrow(&table);
  }

  /// `vc.narrow`: whether it ran, and why not; then what it narrowed.
  void report(stats::Report &r, Lowered lowered) const {
    if (!isAsked)
      return;
    r.line("vc.narrow")
        .value(!isOn      ? "off-no-premises"
               : !lowered ? "off-no-ackermann"
                          : "on");
    if (!isOn || !lowered)
      return;
    r.line("vc.narrow-indices").value(count.indices);
    r.line("vc.narrow-eligible").value(chosen.size());
    r.line("vc.narrow-base-aligned").value(count.baseAligned);
    r.line("vc.narrow-base-unaligned").value(count.baseUnaligned);
    r.line("vc.narrow-skip-not-own").value(count.notOwn);
    r.line("vc.narrow-skip-shared-boundary").value(count.shared);
    r.line("vc.narrow-skip-no-object").value(count.noObject);
    r.line("vc.narrow-skip-shadow").value(count.shadow);
    r.line("vc.narrow-skip-size").value(count.size);
    r.line("vc.narrow-skip-many").value(count.many);
    r.line("vc.narrow-skip-shape").value(lowered->narrowShape);
    r.line("vc.narrow-reads").value(lowered->narrowReads);
    r.line("vc.narrow-objects").value(lowered->narrowObjects);
    r.line("vc.narrow-k-max").value(lowered->narrowKMax);
    r.line("vc.narrow-pairs").value(lowered->narrowPairs);
    r.line("vc.narrow-pair-bits").value(lowered->narrowPairBits);
    r.line("vc.narrow-mixed").value(lowered->narrowMixed);
  }

  /// Every narrowed read rests on the A-INB of its access; the k-bit pairs
  /// compare two of them.
  void assumes(assume::Ledger &ledger, Lowered lowered) const {
    if (!isOn || !lowered)
      return;
    ledger.site(assume::Name::AInb, "narrow-reads", lowered->narrowReads);
    ledger.site(assume::Name::AInb, "narrow-pairs", lowered->narrowPairs);
  }

  /// The chosen indices, in a deterministic order.
  const std::vector<Site> &sites() const { return chosen; }

private:
  /// The read indices of the query: all of them, those not chosen by the
  /// first reason that applies, and the chosen ones by the placed base of
  /// their object (a multiple of 2^k: bvadd(base, zext(low_k)) is
  /// carry-free).
  struct Counters {
    uint64_t indices = 0;
    uint64_t many = 0, shadow = 0, shared = 0, notOwn = 0, noObject = 0,
             size = 0;
    uint64_t baseAligned = 0, baseUnaligned = 0;
  };

  const bool isAsked, isOn;
  expr::NarrowTable table;
  std::vector<Site> chosen;
  Counters count;
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_NARROWSTEP_H
