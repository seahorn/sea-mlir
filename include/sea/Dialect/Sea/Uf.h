// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- Uf.h - uninterpreted function applications in the IR -----*- C++ -*-===//
//
// The ops sea-vc may abstract as uninterpreted functions
// (docs/design/UninterpretedFunctions.md): the one place that says whether
// an op is an application of such a function, and of which: a math op
// without an exact encoding (sea::isFpMathUf: exp, log, rsqrt, bounded
// sqrt / reciprocal; abstracted under sea-vc --fp-math=uf, FpMath.md 7.2)
// and a `sea.call` of a `sea.uf`
// declaration (always; section 7). The function's name is sea::ufNameOf's.
//
// Also the attribute that marks an axiom instance (section 9.2) on the
// `sea.assume` sea-lower-lemmas makes of it.
//
//===----------------------------------------------------------------------===//

#ifndef SEA_DIALECT_SEA_UF_H
#define SEA_DIALECT_SEA_UF_H

#include "mlir/IR/Operation.h"
#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/StringRef.h"

#include <optional>
#include <string>

namespace sea {

class LemmaOp;

/// On the `sea.assume` of an axiom instance (`!R(t) | !G(t) | E(t)`, R its
/// requires, G its guard `when`, each true when absent; named
/// `apply.<L>.<k>.implication`): the axiom's name. sea-vc encodes it as a
/// global conjunct of the query, not guarded by its block (OpSemContext::
/// addSide; docs/design/UninterpretedFunctions.md, 9.2); the interpreter
/// stops with status lemma-violated when it is false (the axiom is false
/// for the function the run computes), not assume-blocked.
inline constexpr llvm::StringLiteral kAxiomInstanceAttr = "sea.axiom";

/// On a program that sea-lower-lemmas instantiated axioms in: their names
/// (an array of strings). An assume with kAxiomInstanceAttr counts as an
/// instance only if its program lists the axiom here (isAxiomInstance):
/// the lowering makes instances, a hand-written attribute does not
/// (sea-vc refuses one, lemma.axiom-forged).
inline constexpr llvm::StringLiteral kAxiomsAttr = "sea.axioms";

/// The axiom \p op (a sea.assume) is an instance of: its kAxiomInstanceAttr
/// when its program lists that axiom in kAxiomsAttr; else null.
mlir::StringAttr axiomInstanceOf(mlir::Operation *op);

/// An assume of \p root's programs with kAxiomInstanceAttr that is no
/// instance (axiomInstanceOf null); null if none.
mlir::Operation *forgedAxiomInstance(mlir::Operation *root);

/// The operand cone of the axiom instances in \p root (every op with
/// kAxiomInstanceAttr, listed or not): the instances and every op whose
/// result reaches one through operands; block arguments end the walk.
/// An instance is a global conjunct of the query (9.2), sound as an
/// instance at any terms, but not when partly rewritten (some occurrences
/// of a term changed, others not), which a fact that holds on some paths
/// only does (a dominating assume, assert or edge: sea-assume-fold,
/// sea-range-fold, sea-prune-edges); so no use in the cone is rewritten
/// with one. A fold of an operand a branch passes to a block argument
/// changes the argument's term as a whole (the VC's join, or canonicalize
/// replacing it), for every use at once: an instance at another term, so
/// the walk stops there. Rewrites valid on every execution (sccp, folds
/// of constants, cse, canonicalize) keep an instance an instance.
void axiomInstanceCone(mlir::Operation *root,
                       llvm::SmallPtrSetImpl<mlir::Operation *> &cone);

/// An application of a function the VC may abstract: \p fn names the
/// function (sea::ufNameOf: fpMathFnName without `fn.`, such as
/// `sea.fp.exp.f32` or `sea.fp.sqrt.f32.rtp.ulp1`, or the sea.uf symbol; the
/// VC's declaration is `fn.<fn>`), its arguments are the op's operands.
/// Also a call of a definition that replaced a sea.uf declaration
/// (sea::ufOverriddenCallee, \p fn its symbol): the function the axioms
/// over the declaration name, for their trigger and sea-run's checks.
struct UfApplication {
  mlir::Operation *op = nullptr;
  std::string fn;
  mlir::OperandRange args() const { return op->getOperands(); }
};

/// \p op as an application of an uninterpreted function, or none.
std::optional<UfApplication> ufApplication(mlir::Operation *op);

/// The trigger of an axiom (docs/design/UninterpretedFunctions.md, 9.4):
/// the application in its requires / when / ensures whose operands are the
/// axiom's arguments in order (a unary trigger); none when there is no such
/// application or applications of two functions are.
std::optional<UfApplication> triggerOf(LemmaOp axiom);

/// The first application in \p root's regions or in a sea.func they call
/// (transitively) that \p pred accepts; null if none.
mlir::Operation *
findUfApplication(mlir::Operation *root,
                  llvm::function_ref<bool(const UfApplication &)> pred);

/// The first application in \p root's regions or in a sea.func they call
/// (transitively): a math op isFpMathUf when \p math, a sea.call of a
/// sea.uf declaration always; null if none (lemma.uf, lemma.axiom-no-uf).
mlir::Operation *firstUfApplication(mlir::Operation *root, bool math = true);

/// An axiom of \p module over a function that sea-link replaced by a
/// definition (an application with ufOverriddenCallee in its regions or the
/// macros they call): the axiom and that application, or {null, null}.
/// sea-vc refuses one (link.uf-axiom-overridden): no obligation is built.
std::pair<LemmaOp, mlir::Operation *> overriddenAxiom(mlir::Operation *module);

} // namespace sea

#endif // SEA_DIALECT_SEA_UF_H
