// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- ReadObjects.h - the objects of a run's reads -------------*- C++ -*-===//
//
// ReadObjects: the object the addresses of a read index lie in. Two steps ask
// for it, NarrowStep and OwnStep; one ReadObjects per run, for its cache.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_READOBJECTS_H
#define SEA_VC_TOOL_READOBJECTS_H

#include "sea/Expr/Ackermann.hh"
#include "sea/Expr/BaseRegistry.hh"
#include "sea/Expr/SeaMRules.hh"

#include <algorithm>
#include <optional>
#include <unordered_map>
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

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_READOBJECTS_H
