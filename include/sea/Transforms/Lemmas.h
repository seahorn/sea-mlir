// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- Lemmas.h - sea-lower-lemmas: lemmas -> obligations + checks -*- C++
//-*-===//
//
// The meaning of lemmas for the VC (docs/design/Lemmas.md, "Lowering";
// lib/Transforms/LowerLemmas.cpp): each sea.apply becomes `assert
// requires; assume ensures`, and each program gets every lemma's
// obligation as a branch chosen by a nondet at a new entry block.
//
//===----------------------------------------------------------------------===//

#ifndef SEA_TRANSFORMS_LEMMAS_H
#define SEA_TRANSFORMS_LEMMAS_H

#include "mlir/IR/BuiltinOps.h"
#include "mlir/Pass/Pass.h"

namespace sea {

/// On every assert of a lemma's obligation branch: the lemma's name.
inline constexpr llvm::StringLiteral kLemmaAttr = "sea.lemma";
/// On every assert of the obligation branch of a lemma with z3_params: the
/// parameters (an array of `key=value` strings), which sea-vc
/// --split-asserts gives the assert's part.
inline constexpr llvm::StringLiteral kLemmaZ3ParamsAttr = "sea.lemma_z3_params";

/// On every program of a module with lemmas: the names of the lemmas whose
/// obligations the lowering added (an array of strings), so that a job that
/// checks only some asserts can say which obligations it left unchecked.
inline constexpr llvm::StringLiteral kLemmasAttr = "sea.lemmas";

/// What lowerLemmas did: the lemmas of the module, the applications in its
/// programs (not counting those in lemma bodies), and whether any lemma has
/// z3_params.
struct LemmaCounts {
  uint64_t lemmas = 0, applies = 0;
  bool z3Params = false;
};

/// Lowers the lemmas of `module` into every sea.program (and erases them).
/// A module without lemmas is left as it is. Failure (with an error) on a
/// postcondition violation (sea-lower-lemmas.postcondition).
mlir::FailureOr<LemmaCounts> lowerLemmas(mlir::ModuleOp module);

/// The pass (on a module: the lemmas are siblings of the programs).
std::unique_ptr<mlir::Pass> createLowerLemmasPass();

} // namespace sea

#endif // SEA_TRANSFORMS_LEMMAS_H
