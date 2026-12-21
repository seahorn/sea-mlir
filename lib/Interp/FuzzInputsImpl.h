// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- FuzzInputsImpl.h - the strategy's side of FuzzInputs -----*- C++ -*-===//
//
// Library-private (not installed): the input representation of the fuzzer
// (Key, Entry), the strategy's side of a trial's inputs (FuzzInputs::Impl)
// and the interpreter's NondetSource wrapper over FuzzInputs
// (docs/design/FuzzGuidance.md, sections 5 and 11).
//
//===----------------------------------------------------------------------===//

#ifndef SEA_LIB_INTERP_FUZZINPUTSIMPL_H
#define SEA_LIB_INTERP_FUZZINPUTSIMPL_H

#include "sea/Interp/FuzzInputs.h"

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <tuple>

namespace sea {
namespace fuzz_detail {

/// A site (cell empty) or a memory cell, in a context (ctxText, `[]` for the
/// empty context; empty: every context, in a given value): the key of an
/// assignment.
struct Key {
  uint64_t site = 0;
  std::string ctx, cell;
  /// a sea.uf function's row (Assignment::fn): cell holds the arguments
  std::string fn = {};
  auto tie() const { return std::tie(site, ctx, cell, fn); }
  bool operator<(const Key &o) const { return tie() < o.tie(); }
  bool operator==(const Key &o) const { return tie() == o.tie(); }
  /// `site 7`, `site 7 ctx [3,0]`, `cell 16 of memory site 7`
  std::string text() const;
};
/// The values of one trial's inputs, by key (ordered: deterministic; the
/// order is part of the random stream, as a mutation picks the k-th entry).
using Entry = std::map<Key, llvm::APInt>;

} // namespace fuzz_detail

/// The strategy's side of a trial's inputs: values preset by the entry,
/// else the seed's text (parsed at the read width), else fresh ones from
/// the strategy's callback, drawn when the run first reads the key. A key
/// gets one value per trial.
class FuzzInputs::Impl {
public:
  using Key = fuzz_detail::Key;
  using Entry = fuzz_detail::Entry;
  /// `fresh` makes the value of a key the trial has none for, at a width,
  /// given the trial's values so far. It returns none when a key without a
  /// value stops the run (serve mode, Missing::Error).
  using Fresh = std::function<std::optional<llvm::APInt>(const Key &, unsigned,
                                                         const Entry &)>;

  /// New inputs, with no trial started.
  static FuzzInputs make(Fresh fresh);
  static Impl &of(FuzzInputs &inputs) { return *inputs.impl; }

  explicit Impl(Fresh fresh) : fresh(std::move(fresh)) {}

  /// Starts a trial on `preset` (and `seedText`, a seed's values).
  void reset(Entry preset, const std::map<Key, std::string> *seedText);

  /// The value of `key` at `width`: the trial's, the seed's text, else
  /// fresh (lastFresh). Fails (with `error`) on a seed value that does not
  /// fit (badSeed) or when `fresh` gives none.
  mlir::FailureOr<llvm::APInt> lookup(const Key &key, unsigned width,
                                      std::string &error);
  /// The trial's value of `key` at `width`, if it has one: no draw,
  /// nothing recorded.
  std::optional<llvm::APInt> peek(const Key &key, unsigned width) const;
  /// Replaces the value of `key`, read in this trial, by `v`.
  void replace(const Key &key, const llvm::APInt &v);

  static Key valueKey(uint64_t site, SiteCtx ctx);
  static Key cellKey(uint64_t site, SiteCtx ctx, llvm::StringRef object,
                     const llvm::APInt &addr);
  static Key fnKey(llvm::StringRef fn, llvm::ArrayRef<llvm::APInt> args);

  /// The values the trial read.
  Entry used;
  /// Set when a seed value did not fit its site (the run stopped with an
  /// error that is the corpus's, not the program's).
  bool badSeed = false;
  /// The lookup's error then: the fuzzer reports it, not the run's
  /// message (an external executor's message need not carry it).
  std::string badSeedError;
  /// The last lookup made a fresh value.
  bool lastFresh = false;

private:
  Fresh fresh;
  Entry values;
  const std::map<Key, std::string> *text = nullptr;
};

/// The interpreter's nondet source over a trial's FuzzInputs: keeps the
/// origins of the values (`nondet:` lines) and moves the value of a bounded
/// math op into its bound (fpMathDrawWithin).
class FuzzNondetSource : public NondetSource {
public:
  explicit FuzzNondetSource(FuzzInputs &inputs) : inputs(inputs) {}

  /// The origin of a read value (NondetRead / CellRead): from the preset or
  /// the text, and fresh.
  std::string givenOrigin = "fuzz", freshOrigin = "fuzz";
  /// The trial took a value of a sea.uf function so far, or a bounded math
  /// value other than the reference.
  bool ufTaken = false;

  /// Starts a trial on `preset` (and `seedText`).
  void reset(FuzzInputs::Impl::Entry preset,
             const std::map<FuzzInputs::Impl::Key, std::string> *seedText) {
    FuzzInputs::Impl::of(inputs).reset(std::move(preset), seedText);
    ufTaken = false;
  }
  FuzzInputs::Impl &impl() { return FuzzInputs::Impl::of(inputs); }

  mlir::FailureOr<llvm::APInt> get(NondetOp op, SiteCtx ctx,
                                   std::string &origin,
                                   std::string &error) override;
  mlir::FailureOr<llvm::APInt> get(StructNondetOp op, SiteCtx ctx,
                                   std::string &origin,
                                   std::string &error) override;
  mlir::FailureOr<llvm::APInt> getCell(mlir::Operation *siteOp, SiteCtx ctx,
                                       const llvm::APInt &addr,
                                       llvm::StringRef object,
                                       unsigned cellWidth, std::string &origin,
                                       std::string &error) override;
  std::optional<llvm::APInt> peekCell(mlir::Operation *siteOp, SiteCtx ctx,
                                      const llvm::APInt &addr,
                                      llvm::StringRef object,
                                      unsigned cellWidth,
                                      std::string &origin) override;
  /// A sea.uf call: a value of the trial, keyed by the function and the
  /// arguments, as a site's (mutated and kept as every input). A bounded
  /// math op (FpMath.md, 6.2) alike, its value moved into the op's bound
  /// (fpMathDrawWithin, picked by the value's low bits) and kept so;
  /// another op is computed.
  mlir::FailureOr<std::optional<llvm::APInt>>
  ufValue(mlir::Operation *op, llvm::ArrayRef<llvm::APInt> args,
          std::string &origin, std::string &error) override;

private:
  /// `origin` of the last read.
  void setOrigin(std::string &origin) {
    origin = impl().lastFresh ? freshOrigin : givenOrigin;
  }
  FuzzInputs &inputs;
};

} // namespace sea

#endif // SEA_LIB_INTERP_FUZZINPUTSIMPL_H
