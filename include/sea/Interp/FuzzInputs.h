// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- FuzzInputs.h - the input values of one fuzz trial --------*- C++ -*-===//
//
// The inputs of the fuzz guidance library (docs/design/FuzzGuidance.md,
// section 5): where an executor reads one trial's input values. The
// strategy (sea-run --fuzz, --fuzz-serve) makes them and owns the random
// stream; the executor only reads. The interpreter reads them through a
// NondetSource wrapper inside the library, which also keeps the origins of
// the values and handles the bounded math ops.
//
// No API stability promise (docs/guide/extending.md: pin a commit).
//
//===----------------------------------------------------------------------===//

#ifndef SEA_INTERP_FUZZINPUTS_H
#define SEA_INTERP_FUZZINPUTS_H

#include "sea/Interp/Interpreter.h"

#include "llvm/ADT/APInt.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/StringRef.h"

#include <cstdint>
#include <memory>
#include <string>

namespace sea {

/// The input values of one trial, made by the strategy. The executor asks
/// for each value when the run reads it, in execution order, and only for
/// the inputs the run reaches; a key (site and context, memory cell, or
/// function and arguments) has one value per trial (the first answer;
/// asking again returns it). A key the trial has no value for gets a fresh
/// one from the strategy at that moment: a fresh value can depend on the
/// values read before it (a range bound over other sites), so the order of
/// first reads is part of what makes a seeded run reproducible. The values
/// read are the trial's input: written one per line, a corpus file that
/// sea-run --input-file replays. Bounded math ops (`ulp`) and the origins
/// of the values are the business of the interpreter's wrapper
/// (library-internal); an external executor refuses programs with bounded
/// math ops.
///
/// Only the library creates one (FuzzInputs::Impl, which no installed
/// header defines).
class FuzzInputs {
public:
  /// The strategy's side: the preset values, the values read, the fresh
  /// value callback. Library-internal.
  class Impl;

  FuzzInputs(const FuzzInputs &) = delete;
  FuzzInputs &operator=(const FuzzInputs &) = delete;
  ~FuzzInputs();

  /// The value of value site `site` (sea.nondet; sea.struct.nondet: the
  /// bits of its leaves) in context `ctx`, of `width` bits. Fails (the run
  /// ends with status Error at the site op) on a seed value that does not
  /// fit the width, or when the strategy has no value to give (serve mode
  /// with missing inputs an error).
  mlir::FailureOr<llvm::APInt> value(uint64_t site, SiteCtx ctx, unsigned width,
                                     std::string &error);
  /// The value of a cell of the memory made at memory site `site` (memSiteOf)
  /// in context `ctx`: `object` empty and `addr` the address for a placed
  /// memory; the object's name (ObjectInfo::name, as the interpreter names
  /// it) and the offset for an abstract one. Fails as value() does.
  mlir::FailureOr<llvm::APInt> cell(uint64_t site, SiteCtx ctx,
                                    llvm::StringRef object,
                                    const llvm::APInt &addr, unsigned cellWidth,
                                    std::string &error);
  /// The value of the sea.uf function `fn` (ufNameOf) at `args`: one row
  /// per function and argument tuple. Fails as value() does.
  mlir::FailureOr<llvm::APInt> fnValue(llvm::StringRef fn,
                                       llvm::ArrayRef<llvm::APInt> args,
                                       unsigned width, std::string &error);

private:
  explicit FuzzInputs(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl;
};

} // namespace sea

#endif // SEA_INTERP_FUZZINPUTS_H
