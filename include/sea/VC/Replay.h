// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- Replay.h - replay a solver model in the interpreter ------*- C++ -*-===//
//
// Counterexamples come from the interpreter, not from the model: the model
// only supplies nondet values, which the interpreter asks for lazily (as it
// executes each sea.nondet) by evaluating that nondet's VC constant in the
// model. Validation compares every value the interpreter computes with the
// model's value of the same SSA value; a mismatch is a bug in the VC or the
// interpreter.
//
//===----------------------------------------------------------------------===//

#ifndef SEA_VC_REPLAY_H
#define SEA_VC_REPLAY_H

#include "sea/Expr/Smt/Model.hh"
#include "sea/Interp/Interpreter.h"
#include "sea/VC/OpSem.h"

#include "llvm/ADT/DenseSet.h"

namespace sea {

/// The value of a bit-vector numeral as a `width`-bit APInt, or std::nullopt
/// if `num` is not a numeral of that width.
std::optional<llvm::APInt> numeralToAPInt(expr::Expr num, unsigned width);

/// Nondet values from a model. Origin `default`: a value the model leaves
/// unconstrained (its evaluation without completion is a term, not a value),
/// or a cell no constraint reads (solver::Model::defaultCell). The model
/// names each site op's input (its VC constant), so the context of a read
/// is the op's own: the replayed program is loop-free.
class ModelSource : public NondetSource {
public:
  /// \p ufFromModel: under --fp-math=uf (SeaOpSem::fpMathUf), a math op
  /// the VC abstracts (isFpMathUf) takes the model's value of its
  /// application at the argument bits (ufValue; run A of
  /// docs/design/UninterpretedFunctions.md, section 6); false (run B): the
  /// model's value where the op's declaration allows it (within its `ulp`
  /// bound of the reference; without one, the reference), else the
  /// reference (docs/design/FpMath.md, 7.3). A sea.uf call always takes the
  /// model's value (no implementation in the module, section 7).
  ModelSource(solver::Model &model, SeaOpSem &sem, OpSemContext &ctx,
              bool ufFromModel = true)
      : model(model), sem(sem), ctx(ctx), ufFromModel(ufFromModel) {}

  mlir::FailureOr<llvm::APInt> get(NondetOp op, SiteCtx siteCtx,
                                   std::string &origin,
                                   std::string &error) override;
  mlir::FailureOr<llvm::APInt> getCell(mlir::Operation *siteOp, SiteCtx siteCtx,
                                       const llvm::APInt &addr,
                                       llvm::StringRef object,
                                       unsigned cellWidth, std::string &origin,
                                       std::string &error) override;
  std::optional<llvm::APInt> peekCell(mlir::Operation *siteOp, SiteCtx siteCtx,
                                      const llvm::APInt &addr,
                                      llvm::StringRef object,
                                      unsigned cellWidth,
                                      std::string &origin) override;
  /// A math op under --fp-math=uf, a sea.uf call: the model's value of
  /// FAPP(fn.<name>, args) (origin `model`, or `default` at arguments no
  /// application of the query has: 0, as the model's table); run B as
  /// above.
  mlir::FailureOr<std::optional<llvm::APInt>>
  ufValue(mlir::Operation *op, llvm::ArrayRef<llvm::APInt> args,
          std::string &origin, std::string &error) override;
  /// The sea.uf calls answered so far (values of a function with a model
  /// only: a run that took one holds for the model's table only).
  unsigned modelOnly() const { return modelOnlyReads; }
  /// The values answered so far that make a run depend on a table: the
  /// sea.uf calls, and in run B the bounded math ops' values other than
  /// the reference (within the bound; FpMath.md, 7.3).
  unsigned tableDependent() const { return modelOnlyReads + tableReads; }

private:
  solver::Model &model;
  SeaOpSem &sem;
  OpSemContext &ctx;
  bool ufFromModel;
  unsigned modelOnlyReads = 0, tableReads = 0;
};

struct ValueMismatch {
  mlir::Value value;
  llvm::APInt interp;
  std::optional<llvm::APInt> model;
};

/// One split pointer load of the replayed run under the A-PTRINT
/// discharge (sea-vc --ptr-companion=check): the property of that query is
/// the guard to_bits(c) = bits of every split load, c the pointer last
/// stored at the load's address (OpSem companionLoad). The replay keeps a
/// concrete companion beside each pointer-indexed memory, as OpSem builds
/// it (written by pointer stores, whole or the offset-0 byte of a split
/// one; copied by a memmove; kept by every other update; empty at a root)
/// and checks the guard on the run's values.
struct PtrIntObservation {
  mlir::Operation *fromBits; ///< the sea.addr.from_bits
  mlir::Operation *load;     ///< the load of its first byte
  llvm::APInt addr;          ///< the load's address
  llvm::APInt bits;          ///< the loaded bits
  /// the bits of the pointer last stored at addr; none: no pointer was
  /// stored there (the VC's companion cell is fresh)
  std::optional<llvm::APInt> stored;
  bool holds() const { return stored && *stored == bits; }
};

struct ReplayResult {
  RunResult run;
  /// --ptr-companion=check (SeaOpSem::ptrIntChecking): the split pointer
  /// loads the run executed, in order (each execution)
  llvm::SmallVector<PtrIntObservation> ptrInt;
  /// the number of ptrInt entries whose guard fails
  unsigned ptrIntFailed() const {
    unsigned n = 0;
    for (const PtrIntObservation &o : ptrInt)
      n += !o.holds();
    return n;
  }
  uint64_t checked = 0;
  /// values the model leaves unconstrained (its evaluation is not a
  /// numeral: the value does not matter); not compared
  uint64_t dontCare = 0;
  llvm::SmallVector<ValueMismatch> mismatches;
  /// loads whose value was compared and equal to the model's
  llvm::DenseSet<mlir::Value> matchedLoads;
  /// under --fp-math=uf: the program's blocks the run entered, in order
  /// (the path; uf-cex: path=same|diverged)
  std::vector<mlir::Block *> blocks;
};

/// Runs `program` with nondet values from `model` and, for every value it
/// computes, compares it with the model's value of that SSA value.
/// Runs `program` with nondet values from `model` for its print ops only
/// (docs/design/Print.md): the same execution as replayAndValidate, which
/// skips prints so that its model evaluations do not depend on them.
RunResult replayPrints(ProgramOp program, solver::Model &model, SeaOpSem &sem,
                       OpSemContext &ctx, const RunOptions &options);

/// \p perturbOp (test only, sea-vc --x-replay-perturb): the model's value
/// of every result of an op of that name has its low bit flipped before it
/// is compared, so a test shows the comparison fires (a perturbed model
/// itself would be read by both sides alike).
ReplayResult replayAndValidate(ProgramOp program, solver::Model &model,
                               SeaOpSem &sem, OpSemContext &ctx,
                               bool addr0IsNull = true,
                               bool memhavocNullNoop = true,
                               llvm::StringRef perturbOp = {});

/// Run B of a sat under uninterpreted functions
/// (docs/design/UninterpretedFunctions.md, section 6): `program` on the
/// model's inputs, each abstracted math op taking the model's value where
/// its declaration allows it and the reference elsewhere (ModelSource with
/// ufFromModel false; FpMath.md, 7.3), no validation (replayOriginal's
/// shape); the path in ReplayResult::blocks.
ReplayResult replayReal(ProgramOp program, solver::Model &model, SeaOpSem &sem,
                        OpSemContext &ctx, bool addr0IsNull = true,
                        bool memhavocNullNoop = true);

/// A run of the original program (the input before the lowering, sea-vc
/// --replay-original) on the inputs of the model of the lowered one, and
/// where each input came from. The origins (NondetRead / CellRead::origin):
///  - `model`: the model's value, read lazily through the lowered program's
///    op of the same site and context: nondet sites are stable across the
///    lowering, and a site in a loop of the original program (run with
///    the contexts of Interpreter.cpp) reads the unrolled copy of its
///    context (sea-unroll gives it the same one); a
///    cell `<object>+<offset>` of an abstract memory is the cell at the
///    object's placed base (its sea.segment) plus the offset; a byte of a
///    widened memory (aligned k-byte words) is its byte of the word,
///    little-endian;
///  - `default`: the model leaves it unconstrained (ModelSource): 0;
///  - `unmapped`: the lowered program has no op of that site (folded away)
///    or no segment of that object (an object it never accesses): 0. A
///    memhavoc the lowering dropped (sea-drop-fresh-memhavoc: a fresh
///    object's) reads its cells from its chain's sea.mem.nondet, as the
///    lowered program does (origin `model`).
/// The run defers memory-safety violations (RunOptions::deferMemoryErrors):
/// one that reaches the failing assert ends as MemoryError.
struct OriginalReplay {
  RunResult run;
  uint64_t nondets = 0, cells = 0; ///< inputs read
  uint64_t defaulted = 0;          ///< origin default
  uint64_t unmapped = 0;           ///< origin unmapped
};

/// Gives every sea.assert of `program` a stable id (kAssertIdAttr: 0, 1,
/// ... in program order), before the clone of sea-vc --replay-original,
/// so that a run of the original program and of the lowered one name the
/// same assert by the same id, also when asserts share a location or have
/// none.
void tagAsserts(ProgramOp program);

/// The id of the failing assert of `run` (RunResult::assertOp), if any.
std::optional<uint64_t> assertIdOf(const RunResult &run);

OriginalReplay replayOriginal(ProgramOp original, ProgramOp lowered,
                              solver::Model &model, SeaOpSem &sem,
                              OpSemContext &ctx, bool addr0IsNull = true,
                              bool memhavocNullNoop = true);

/// The cause of a failed validation when it is the program's own Mem-SSA
/// no-clobber claim, not the VC (docs/design/Memory.md, "Loads of a version
/// after its consumer"): the loads of an earlier memory version the run
/// executed (RunResult::earlierVersionLoads) whose value is a mismatch, or
/// that a mismatched value depends on (operands, block arguments through
/// the branches, memory chains included) and whose own value was not
/// confirmed by the model; then the memmoves from an earlier version
/// (earlierVersionMemmoves) that a mismatched value depends on. A memmove
/// result is a memory value, with none of its own to confirm: a memmove
/// suspect only may have copied a clobbered cell (not checked per cell).
/// Each group in the order first executed. A replayed program has no
/// is_modified (sea-lower-tracking makes it a shadow-memory load).
llvm::SmallVector<mlir::Operation *>
noClobberSuspects(const ReplayResult &replay);

} // namespace sea

#endif // SEA_VC_REPLAY_H
