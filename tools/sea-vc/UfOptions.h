// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- UfOptions.h - sea-vc's function options ------------------*- C++ -*-===//
//
// Uninterpreted functions, their axioms, and the sea.fp math ops encoded as
// such (--link-override-uf: InputOptions.h). The cl::opt objects of the help
// page `uf`: they register themselves, so --help and --help-page list them.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_UFOPTIONS_H
#define SEA_VC_TOOL_UFOPTIONS_H

#include "sea/Support/HelpPages.h"

#include "llvm/Support/CommandLine.h"

#include <cstdint>

namespace sea::vcrun {

/// --fp-math
enum class FpMath { Refuse, Uf };
/// --uf-instantiate (UninterpretedFunctions.md, 9.4): the instances of the
/// axioms marked `trigger`, inserted before sea-lower-lemmas
enum class UfInstantiate { None, Unary };

struct UfOptions {
  /// the help category (and page) of the options below
  llvm::cl::OptionCategory &category;

  // sea.fp.exp (docs/design/UninterpretedFunctions.md, section 5)
  llvm::cl::opt<unsigned> pairsWarn{
      "uf-pairs-warn",
      llvm::cl::desc(
          "Warn vc.uf-pairs-large above this many functional-consistency "
          "constraints of uninterpreted functions; default 10000 "
          "(untuned)"),
      llvm::cl::init(10000), sea::helpPageOnly, llvm::cl::cat(category)};

  llvm::cl::opt<FpMath> fpMath{
      "fp-math",
      llvm::cl::desc("The sea.fp math ops without an exact encoding (exp, "
                     "log, rsqrt; sqrt / reciprocal with `ulp n`); default "
                     "refuse"),
      llvm::cl::values(clEnumValN(FpMath::Refuse, "refuse",
                                  "error vc.fp-op-unsupported (default)"),
                       clEnumValN(FpMath::Uf, "uf",
                                  "an uninterpreted function per (op, type, "
                                  "mode, n): bound and special values not "
                                  "encoded; a sat is replayed with the "
                                  "model's values and with run B (uf-cex:)")),
      llvm::cl::init(FpMath::Refuse),
      sea::helpMain,
      llvm::cl::cat(category)};

  // axioms over uninterpreted functions (UninterpretedFunctions.md, 9.6)
  llvm::cl::opt<bool> axiomsConsistency{
      "uf-axioms-consistency",
      llvm::cl::desc("After an unsat with axiom instances: check the axioms "
                     "satisfiable there (uf.axioms-vacuous); default on"),
      llvm::cl::init(true), sea::helpPageOnly, llvm::cl::cat(category)};

  llvm::cl::opt<UfInstantiate> instantiate{
      "uf-instantiate",
      llvm::cl::desc(
          "Instances of axioms marked `trigger`: unary (default: one "
          "after each application of the trigger function) or none"),
      llvm::cl::values(clEnumValN(UfInstantiate::Unary, "unary",
                                  "after each application (default)"),
                       clEnumValN(UfInstantiate::None, "none", "manual only")),
      llvm::cl::init(UfInstantiate::Unary),
      sea::helpPageOnly,
      llvm::cl::cat(category)};

  llvm::cl::opt<uint64_t> instancesWarn{
      "uf-instances-warn",
      llvm::cl::desc(
          "Warn uf.instances-large above this many triggered instances; "
          "0: never; default 1000 (untuned)"),
      llvm::cl::init(1000), sea::helpPageOnly, llvm::cl::cat(category)};

  llvm::cl::opt<uint64_t> instanceSizeWarn{
      "uf-instance-size-warn",
      llvm::cl::desc(
          "Warn uf.instance-size-large for a triggered axiom with more "
          "ops in requires / when / ensures; 0: never; default 64 "
          "(untuned)"),
      llvm::cl::init(64), sea::helpPageOnly, llvm::cl::cat(category)};
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_UFOPTIONS_H
