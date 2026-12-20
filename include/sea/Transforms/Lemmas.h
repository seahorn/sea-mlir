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

#include <string>
#include <utility>
#include <vector>

namespace sea {

/// On every assert of a lemma's obligation branch: the lemma's name.
inline constexpr llvm::StringLiteral kLemmaAttr = "sea.lemma";
/// On every assert of the obligation branch of a lemma with z3_params: the
/// parameters (an array of `key=value` strings), which sea-vc
/// --split-asserts gives the assert's part.
inline constexpr llvm::StringLiteral kLemmaZ3ParamsAttr = "sea.lemma_z3_params";
/// On every assert of the obligation branch of a lemma with an engine: the
/// engine's name (`z3`, `yices`, `bitwuzla`), the solver sea-vc must prove
/// the assert with (docs/design/LemmaJobs.md, section 5).
inline constexpr llvm::StringLiteral kLemmaEngineAttr = "sea.lemma_engine";

/// On every program of a module with lemmas other than axioms: the names of
/// the module's lemmas, axioms excluded (an array of strings), so that a job
/// that checks only some asserts can say which obligations it left unchecked.
/// The obligations are branches of the program (LemmaLowering::Obligations) or
/// nowhere (AssumeImplication: none checked). On a part of sea-split-lemmas:
/// the lemmas the program applies directly (and, on `lemma.<L>`, L first); only
/// L's obligation is in the part.
inline constexpr llvm::StringLiteral kLemmasAttr = "sea.lemmas";

/// On every program in which a lowering built obligation branches
/// (sea-lower-lemmas in mode obligations: every theorem; a part
/// `lemma.<L>` of sea-split-lemmas: L): the names of those lemmas (an
/// array of strings). sea-vc refuses an input assert whose kLemmaAttr its
/// program does not list (lemma.obligation-forged, forgedLemmaMark): such
/// a mark would count the lemma's obligation as checked in this run
/// (assume.lemma-obligations) while the assert is not the obligation.
inline constexpr llvm::StringLiteral kLemmaObligationsAttr =
    "sea.lemma_obligations";

/// The first sea.assert under \p root whose kLemmaAttr names a lemma its
/// program does not list in kLemmaObligationsAttr (or that is in no
/// program), or that carries kLemmaEngineAttr or kLemmaZ3ParamsAttr without
/// kLemmaAttr, else null: a mark no lowering made.
mlir::Operation *forgedLemmaMark(mlir::Operation *root);

/// On the i1 `sea.nondet "lemma.<L>"` of the dispatch that
/// LemmaLowering::Obligations puts at a program's new entry (true: L's
/// obligation branch): a unit attribute. sea-vc's consistency query of the
/// axiom instances sets every selector false, so it asks about the
/// program's own branch, the one with the instances
/// (docs/design/UninterpretedFunctions.md, "As implemented (axioms)").
/// A selector a later pass rebuilt without it leaves that query
/// unrestricted (weaker: an obligation branch may make it sat).
inline constexpr llvm::StringLiteral kLemmaSelectorAttr = "sea.lemma_selector";

/// What lowerLemmas did: the lemmas of the module (axioms included), the
/// applications in its programs (not counting those in lemma bodies),
/// whether any lemma has z3_params, and the axioms and their applications
/// (instances; docs/design/UninterpretedFunctions.md, section 9).
struct LemmaCounts {
  uint64_t lemmas = 0, applies = 0;
  bool z3Params = false;
  uint64_t axioms = 0, instances = 0;
  /// axioms over a function with a linked body, proved as theorems
  /// (proveOverriddenAxioms): counted in lemmas, not in axioms
  uint64_t provedAxioms = 0;
};

/// How sea-lower-lemmas lowers (docs/design/Lemmas.md, "Lowering").
enum class LemmaLowering {
  /// each application `assert requires; assume ensures`, each lemma's
  /// obligation a branch of every program: one run checks them all
  Obligations,
  /// each application `assume (requires => ensures)`, no obligation
  /// branch: for the jobs that drop the program's asserts (--check-inb,
  /// --check-align, --check-ptr-index), whose answers then rest on the
  /// obligations (assume.lemma-obligations), checked by the program's own
  /// run
  AssumeImplication,
};

/// Lowers the lemmas of `module` into every sea.program (and erases them).
/// A module without lemmas is left as it is. Failure (with an error) on a
/// postcondition violation (sea-lower-lemmas.postcondition).
mlir::FailureOr<LemmaCounts>
lowerLemmas(mlir::ModuleOp module,
            LemmaLowering mode = LemmaLowering::Obligations);

/// The pass (on a module: the lemmas are siblings of the programs); option
/// `mode=obligations|assume-implication` (default obligations).
std::unique_ptr<mlir::Pass> createLowerLemmasPass();

/// sea-split-lemmas (docs/design/LemmaJobs.md, section 4): one part of a
/// module with lemmas per run, `which=main` (the programs, each application
/// `assert requires; assume ensures`, no obligation) or `which=lemma.<L>`
/// (L's obligation as a program of its own); `which=list manifest=<file>`
/// writes the JSON manifest of the parts and leaves the module unchanged.
std::unique_ptr<mlir::Pass> createSplitLemmasPass();

/// sea-instantiate-axioms (docs/design/UninterpretedFunctions.md, 9.4):
/// the tripwires, untuned values (0: never).
struct AxiomInstantiateOptions {
  /// warn uf.instances-large above this many instances in all
  uint64_t maxInstances = 1000;
  /// warn uf.instance-size-large for an instantiated axiom with more ops
  /// in requires / when / ensures
  uint64_t maxSize = 64;
};

/// What instantiateAxioms inserted: per axiom with `trigger` (module order)
/// its instances, and their total.
struct AxiomInstanceCounts {
  std::vector<std::pair<std::string, uint64_t>> perAxiom;
  uint64_t total = 0;
};

/// A `sea.apply @A(args)` after each application of the trigger function of
/// every axiom A with `trigger`, in every program (one round). Failure
/// (with an error) on an application outside a program block or a call
/// that reaches one (uf-instantiate.region / .call).
mlir::FailureOr<AxiomInstanceCounts>
instantiateAxioms(mlir::ModuleOp module,
                  const AxiomInstantiateOptions &options = {});

/// The axioms of \p module over a function --link-override-uf replaced by a
/// definition (sea::overriddenAxiom) made theorems, in place: the function
/// has a body, so such an axiom is a claim about it, proved rather than
/// trusted (docs/design/UninterpretedFunctions.md, section 9, "Override").
/// Axiom A with requires R, guard G (`when`) and ensures E becomes the
/// theorem with requires R, ensures `!G | E` (E without a guard), body one
/// `sea.lemma.end`, no `trigger`: its obligation `assume R; assert !G | E`
/// is `R & G -> E`, an application `assert R; assume !G | E`. Warning
/// link.uf-axiom-proved per axiom; error link.uf-axiom-mixed (failure) when
/// one also mentions an uninterpreted function (a sea.uf declaration or a
/// math op without an exact encoding), in its regions or the macros they
/// call. Returns the number made theorems. lowerLemmas calls it first.
mlir::FailureOr<unsigned> proveOverriddenAxioms(mlir::ModuleOp module);

/// The pass sea-instantiate-axioms (options max-instances, max-size);
/// prints `uf.instances: lemma=<A> n=<n>` per trigger axiom on stderr.
std::unique_ptr<mlir::Pass> createInstantiateAxiomsPass();

} // namespace sea

#endif // SEA_TRANSFORMS_LEMMAS_H
