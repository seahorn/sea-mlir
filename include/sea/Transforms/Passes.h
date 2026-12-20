// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- Passes.h - sea-mlir passes -------------------------------*- C++ -*-===//

#ifndef SEA_TRANSFORMS_PASSES_H
#define SEA_TRANSFORMS_PASSES_H

#include "mlir/Pass/Pass.h"

#include <memory>
#include <string>

namespace mlir {
class PassManager;
class ModuleOp;
class OpBuilder;
} // namespace mlir

namespace sea {

class ProgramOp;
class CoverOp;

// IR handles across passes (docs/agents/rules.md, "IR handles"). Every pass
// below rewrites a program in place: the sea.program op stays, so a
// ProgramOp held across the pass is valid after it, while an Operation *,
// Value or Block * inside the program is valid only if the pass's contract
// keeps it. One pass consumes its input program: sea-split-asserts replaces
// it by its parts and erases it. Drivers make the parts one at a time with
// makeSplitAssertsPart instead, which leaves the input.

/// sea-place-static: lowers abstract pointers to addresses by placing every
/// object at a constant address (docs/design/Memory-Step2.md) and records
/// the placement as sea.segment ops; a segment's result (the object's base
/// address) replaces the object's uses.
std::unique_ptr<mlir::Pass> createPlaceStaticPass();

/// sea-place-static's default max-symbolic-size: the units it reserves for
/// an allocation of non-constant size (assumed or asserted to fit).
inline constexpr uint64_t kPlaceMaxSymbolicSize = 4096;

/// External placement (sea-place-static place-in / place-out; sea-vc
/// --place-in / --place-out): `out` writes the placement the pass computed,
/// one object per line; `in` takes every object's base from such a file
/// instead of computing it, and checks it as placement does (an object the
/// file does not name is an error). Empty: not used.
/// The options of sea-place-static that sea-vc sets: `in`, `out` (above)
/// and `symbolicSize`, `maxSymbolicSize`, the pass options symbolic-size
/// (assume, assert, refuse) and max-symbolic-size (sea-vc --symbolic-size,
/// --max-symbolic-size), and `slots`, the pass option slots (none, aligned;
/// sea-vc --place-slots), and `redzone`, the pass option redzone (sea-vc
/// --place-redzone, kPlaceRedzoneDefault).
/// The units of free address space placement leaves after every object
/// (sea-place-static redzone, sea-vc --place-redzone): at least 1, so the
/// one-past-the-end address of an object is never the address of another
/// object or in it. 1 is the least that gives it; the aligned slots
/// (2^s > room) always had it, so the default changes no slotted placement.
inline constexpr uint64_t kPlaceRedzoneDefault = 1;
struct PlaceFiles {
  std::string in, out;
  std::string symbolicSize = "assume";
  uint64_t maxSymbolicSize = kPlaceMaxSymbolicSize;
  std::string slots = "aligned";
  uint64_t redzone = kPlaceRedzoneDefault;
};
std::unique_ptr<mlir::Pass> createPlaceStaticPass(const PlaceFiles &files);

/// sea-split-wide-access: loads and stores spanning several cells become
/// cell accesses joined with sea.concat / split with sea.extract.
std::unique_ptr<mlir::Pass>
createSplitWideAccessPass(bool keepByteWide = false);
/// sea-merge-asserts: many sea.assert ops -> one exit block with the only
/// assert and halt (BMC form; ctac's ua merge).
/// reportConstFalse: warn fold.assert-false for each assert of constant 0.
std::unique_ptr<mlir::Pass>
createMergeAssertsPass(bool reportConstFalse = true);
/// sea-recover-asserts: SeaHorn's one error block -> one sea.assert per
/// edge into it (the inverse of sea-merge-asserts on SeaHorn's export;
/// docs/design/RecoverAsserts.md). `markers`: mode B (option markers).
std::unique_ptr<mlir::Pass> createRecoverAssertsPass(bool markers = false);
/// sea-split-asserts (a module pass): each program with k > 0 asserts ->
/// k programs `<name>.assert<i>`, part i keeping assert i, the other
/// asserts assumed, pruned to assert i's block and its CFG ancestors (the
/// counterpart of sea-merge-asserts; SplitAsserts.cpp). \p program: split
/// only that program (empty: all).
/// Consumes its input program (see "IR handles across passes" above).
std::unique_ptr<mlir::Pass> createSplitAssertsPass(std::string program = "");
/// sea-split-asserts one part at a time, the way the drivers run it (only
/// one part in memory at a time; the pass makes every part at once).
/// splitAssertsCount: the number of parts of \p program, its sea.assert
/// ops (0: no part); fails after error split-asserts.cover or
/// split-asserts.lemma (a sea.apply left).
mlir::FailureOr<unsigned> splitAssertsCount(ProgramOp program);
/// Part \p index of the \p count parts of \p program (count from
/// splitAssertsCount): a new program `<name>.assert<index>` at \p b's
/// insertion point, as the pass makes it (kSplitAssertAttr included).
/// Leaves \p program as it is. Null after an error (split-asserts.cycle,
/// the postcondition), with no new program left.
ProgramOp makeSplitAssertsPart(ProgramOp program, unsigned index,
                               unsigned count, mlir::OpBuilder &b);
/// On an assert sea-recover-asserts made of a split condition: conjunct i
/// of n (array<i64: i, n>, i from 1); sea-vc's split-asserts.part shows it.
inline constexpr llvm::StringLiteral kRecoveredConjunctAttr =
    "sea.recovered_conjunct";
/// On each part of sea-split-asserts: {index = i, count = k} (i64s).
inline constexpr llvm::StringLiteral kSplitAssertAttr = "sea.split_assert";
/// sea-sink-assumes: every sea.assume of a BMC-form program -> one assume
/// of the conjunction of the assumes on the path (an i1 carried along the
/// CFG), right before the final assert (SeaHorn's UnifyAssumes; sea-vc
/// --sink-assumes). `moved`, if given, receives the number of assumes
/// replaced.
std::unique_ptr<mlir::Pass> createSinkAssumesPass(unsigned *moved = nullptr);
/// The name sea-merge-asserts wraps an original assert's location in, on
/// the branches it puts in the assert's place (`loc("sea.assert"(<loc>))`):
/// the interpreter reports it as the failing assert, not as a branch.
inline constexpr llvm::StringLiteral kMergedAssertLocName = "sea.assert";
/// A stable id of a sea.assert (an i64 discardable attribute; sea-vc
/// --replay-original sets it before the lowering). sea-merge-asserts copies
/// it onto the branches it makes of the assert, and RunResult::assertOp
/// is the op that carries it for the failing assert.
inline constexpr llvm::StringLiteral kAssertIdAttr = "sea.assert_id";
/// On a sea.assert that sea-unroll copied into a block copy with a
/// non-empty context: that context (an ArrayAttr of i64, outermost first,
/// as a site op's `ctx`; docs/design/Unroll.md, "Names"). It tells apart
/// the copies of one assert, which share their location. sea-merge-asserts
/// copies it onto the branch it makes of the assert (not onto the landing
/// block's), and the interpreter reports it as the failing assert's
/// context (RunResult::assertCtx). Asserts that passes make after
/// sea-unroll (bounds checks, premise asserts) have none.
inline constexpr llvm::StringLiteral kAssertCtxAttr = "sea.assert_ctx";
/// sea-lower-seaimp: seaimp variables -> SSA values by MLIR's Mem2Reg; a
/// read before any write is the variable's nondet initial value
/// (docs/design/SeaImp.md). First in the VC lowering. A program with a
/// seaimp.call is error lower.proc-call (sea-inline-procs first).
std::unique_ptr<mlir::Pass> createLowerSeaImpPass();
/// The same lowering on one sea.program or seaimp.proc (a procedure keeps
/// its seaimp.return ops; docs/design/Procedures.md, section 3). Failure:
/// sea-lower-seaimp.postcondition, reported.
mlir::LogicalResult lowerSeaImp(mlir::Operation *programOrProc);
/// sea-erase-mem-ssa: the Mem-SSA chain of a program's one memory -> a
/// seaimp memory variable and region accesses (sea -> seaimp; the inverse
/// of the region part of sea-lower-seaimp; docs/design/SeaImp.md).
std::unique_ptr<mlir::Pass> createEraseMemSsaPass();
/// sea-lower-ptr-index: sea.ptr.index -> mul / add / ptr.add (the no-wrap
/// flags dropped; docs/design/PtrIndex.md).
std::unique_ptr<mlir::Pass> createLowerPtrIndexPass();
/// sea-check-align: assert every `align` promise (the A-ALIGN discharge
/// job's instrumentation); drops the program's own asserts.
std::unique_ptr<mlir::Pass> createCheckAlignPass();
/// sea-check-ptr-index: assert the no-wrap promise of every flagged
/// sea.ptr.index at the accesses that use it; drop the program's asserts
/// (the paranoid job of the trusted GEP flags, docs/design/PtrIndex.md
/// section 6).
std::unique_ptr<mlir::Pass> createCheckPtrIndexPass(bool assumeAsserts = false);
/// sea-check-shadow-start: before every range operation of a pair-form
/// (pointer-keyed) shadow memory, assert that its start offset is not
/// negative (signed), named kShadowStartAssertName; drop the program's
/// asserts (docs/design/ShadowMemories.md, "Ranges that start before their
/// object").
std::unique_ptr<mlir::Pass> createCheckShadowStartPass();
/// The name (NameLoc) of sea-check-shadow-start's asserts.
inline constexpr llvm::StringLiteral kShadowStartAssertName =
    "sea.shadow.start";
/// sea-check-inb: before every access of an abstract program, assert that
/// its span lies in its pointer's object (sea.ptr.dereferenceable; the
/// A-INB discharge job's instrumentation, docs/design/CheckInb.md); drop
/// the program's asserts. \p staticDischarge: tier (a), no assert for a
/// check proved with constants. \p memhavocNullNoop: a memhavoc of null is
/// a no-op (sea-vc --memhavoc-null=noop), its check passes.
std::unique_ptr<mlir::Pass> createCheckInbPass(bool staticDischarge = true,
                                               bool memhavocNullNoop = true);
/// On each assert sea-check-inb inserts: its id (an i64; the checks in
/// program order, statically discharged ones included).
inline constexpr llvm::StringLiteral kInbCheckAttr = "sea.inb_check";
/// On the sea.program after sea-check-inb: its counters (a dictionary of
/// i64 attributes: checks, static, left, zero-length).
inline constexpr llvm::StringLiteral kCheckInbStatsAttr = "sea.check_inb";
/// On each sea.ptr.dereferenceable sea-check-inb inserts (a unit
/// attribute): a bounds check of the job, which sea-lower-fat-pointers
/// {ptr-meta-addr=check} strengthens with the address check (the
/// program's own dereferenceable ops are not marked: one in an assume must
/// not be strengthened).
inline constexpr llvm::StringLiteral kInbDerefAttr = "sea.inb_deref";

/// sea-expand-intrinsics: intrinsic ops (min/max, abs, bswap, funnel shifts,
/// overflow bits) become core bit-vector ops; with \p keepMulOverflow,
/// sea.umulo / sea.smulo stay (for a solver that encodes them natively).
std::unique_ptr<mlir::Pass>
createExpandIntrinsicsPass(bool keepMulOverflow = false);

/// sea-wrap-flags: turns the nsw / nuw promises of add / sub / mul / shl
/// (and the nsw of abs: is_int_min_poison) into sea.assume (mode=assume) or
/// sea.assert (mode=assert) of "no overflow", or drops them (mode=drop);
/// removes the flags.
std::unique_ptr<mlir::Pass> createWrapFlagsPass();
/// The same with its mode set ("assume", "assert" or "drop").
std::unique_ptr<mlir::Pass> createWrapFlagsPass(llvm::StringRef mode);

/// sea-print-strengthen / sea-print-weaken: convert print ops between the
/// weak form (names) and the strong form (SSA operands)
/// (docs/design/Print.md).
std::unique_ptr<mlir::Pass> createPrintStrengthenPass();
std::unique_ptr<mlir::Pass> createPrintWeakenPass();
/// The form tools give a program's prints before a lowering (sea-vc /
/// sea-run --print-refs).
enum class PrintRefs { AsIs, Weak, Strong };
/// Adds sea-print-weaken / sea-print-strengthen (nested on programs) for
/// `refs` (nothing for AsIs).
void addPrintRefsPass(mlir::OpPassManager &pm, PrintRefs refs);
/// sea-test-insert-prints (tests only): prints after every value.
std::unique_ptr<mlir::Pass> createTestInsertPrintsPass();
/// sea-scalarize-structs: struct values become their leaves (struct ops,
/// struct selects and struct block arguments go away).
std::unique_ptr<mlir::Pass> createScalarizeStructsPass();

/// sea-expand-memset: a memset with a symbolic length becomes a bounded
/// chain of stores (option max-length, default 16) with an explicit
/// assume / assert of the bound.
std::unique_ptr<mlir::Pass> createExpandMemSetPass();

/// sea-expand-mem-fill: each sea.mem.fill -> one store per cell of the
/// memory's cell type, in order (docs/design/MemFill.md). \p keepBytes
/// (option keep-bytes; sea-vc --seam): the fills of byte memories
/// (MemType::isByteCells) are kept, SeaM encodes them as terms.
std::unique_ptr<mlir::Pass> createExpandMemFillPass();
std::unique_ptr<mlir::Pass> createExpandMemFillPass(bool keepBytes);
/// The VC's expansion of a memory operation into stores: refused above
/// kVCMaxExpandedCells cells (vc.mem-op-too-long, vc.box-set-large,
/// vc.mem-fill-large), a warning above kVCWarnExpandedCells
/// (vc.mem-op-expanded-large, vc.box-set-expanded-large,
/// vc.mem-fill-expanded-large). Shared by memset/memhavoc (OpSem),
/// sea-expand-box-set and sea-expand-mem-fill.
inline constexpr uint64_t kVCMaxExpandedCells = uint64_t(1) << 16;
inline constexpr uint64_t kVCWarnExpandedCells = 1024;
/// sea-expand-box-set: each sea.box.set of a constant count -> one store
/// per written cell, the body cloned at each index (docs/design/BoxSet.md).
/// A non-constant count is an error (vc.box-set-symbolic). \p keep
/// (option keep; sea-vc --mem=lambda): every sea.box.set stays.
std::unique_ptr<mlir::Pass> createExpandBoxSetPass();
std::unique_ptr<mlir::Pass> createExpandBoxSetPass(bool keep);
/// Which sets sea-expand-box-set keeps: none (expand constant counts,
/// refuse others), all (--mem=lambda), or the sets SeaM encodes as mgen
/// terms (--seam): those of a symbolic count only, or every one.
enum class BoxSetKeep { None, All, SeamSymbolic, SeamAll };
/// \p deferPointerShadow (option defer-pointer-shadow): a set of a
/// pointer-indexed shadow memory that is not kept stays, for a second run
/// after sea-lower-shadow, which expands it over pair keys; without it
/// such a set is an error (box-set.shadow-pointer-expand): its cells
/// (obj, off + stride*t) do not wrap, a ptr.add would.
std::unique_ptr<mlir::Pass>
createExpandBoxSetPass(BoxSetKeep keep, bool deferPointerShadow = false);
/// On the sea.program after sea-expand-mem-fill, when it has a fill: its
/// counters (a dictionary of i64 attributes, the keys of
/// `vc.expand-mem-fill`).
inline constexpr llvm::StringLiteral kExpandMemFillStatsAttr =
    "sea.expand_mem_fill";
/// On the sea.program after sea-expand-memset (mode=assume): the bounded
/// expansions, each a sea.assume(n <= K), a dictionary {count = <n>, bound
/// = <K>} of i64 (K the largest; absent: none). Counted where the bound is
/// made: one a later fold proves redundant, or whose memset the lowering
/// erases, still counts (conservative). An under-approximation sea-vc
/// reports as `assume.memset-bound: count=<n> bound=<K>`. Before, the same
/// name was an i64 K on each such assume; sea-vc still counts those
/// (programs lowered by an older sea-mlir).
inline constexpr llvm::StringLiteral kMemSetBoundAttr = "sea.memset_bound";
/// On the sea.program after sea-place-static (symbolic-size=assume): the
/// allocations of non-constant size it bounded by sea.assume(size <= R), a
/// dictionary {allocs = <n>, room = <R>} of i64 (absent: none). Counted
/// where the assumption is made: a bound a later fold proves redundant, or
/// whose allocation the lowering erases, still counts (conservative).
/// sea-vc reports it as `assume.symbolic-size-bound: allocs=<n> room=<R>`.
inline constexpr llvm::StringLiteral kSymbolicSizeBoundAttr =
    "sea.symbolic_size_bound";
/// On the sea.program after sea-place-static: numbers of the placement, read
/// from the bases (not the rule that made them, so a place-in of a written
/// placement makes the same program), a dictionary {objects, slot-bits-max,
/// span-up, span-stack, over-aligned} of i64. objects: the placed
/// objects but null; slot-bits-max: the largest slot exponent s =
/// bitwidth(max(room, 1)) of them; span-up / span-stack: the bytes from the
/// lowest base to the highest end (base + max(room, 1)) of the objects
/// other than stack ones / of the stack objects (0: none); over-aligned:
/// the objects whose
/// base is a multiple of a power of two larger than their align (read from
/// the numerals, in every layout). sea-vc reports it as place.* lines.
inline constexpr llvm::StringLiteral kPlaceStatsAttr = "sea.place_stats";
/// A premise assert: a sea.assert of a premise the answer would otherwise
/// rest on, asserted instead of assumed (sea-place-static
/// symbolic-size=assert: "symbolic-size-bound", the name of the assumption
/// it replaces, a string). Its failure is not the property's: sea-vc
/// reports it as `premise.failed:` (exit status 4). sea-merge-asserts copies
/// it onto the branches it makes of the assert (as kAssertIdAttr); a branch
/// of an assert that held drops it.
inline constexpr llvm::StringLiteral kPremiseAttr = "sea.premise";
/// sea-expand-small-memmove: a memmove of a constant length <= maxBytes
/// index units as loads of every source cell, then stores in address order
/// (exact). \p ptrCompanion: keep every memmove (sea-vc --ptr-companion).
std::unique_ptr<mlir::Pass>
createExpandSmallMemMovePass(unsigned maxBytes, bool ptrCompanion = false);
/// The largest max-bytes of sea-expand-small-memmove: a guard against a
/// mistaken K, well above the measured crossover (expansion pays only for
/// short copies; docs/design/SeaM-memops.md).
inline constexpr unsigned kMaxExpandMemMoveBytes = 1024;
std::unique_ptr<mlir::Pass> createExpandSmallMemMovePass();
/// On the sea.program after sea-expand-small-memmove: its counters (a
/// dictionary of i64 attributes, the keys of `vc.expand-memmove`).
inline constexpr llvm::StringLiteral kExpandMemMoveStatsAttr =
    "sea.expand_memmove";
/// On the sea.program: the number of memhavocs sea-drop-fresh-memhavoc
/// dropped whose soundness rests on A-SEP (a run through the memhavoc may
/// access the memory as it was before it, read or write through any
/// pointer, in any order, or its range is not provably in its object; an i64;
/// absent: none). sea-vc reports it as `assume.a-sep: drop-fresh-memhavoc=<n>`.
/// On the sea.program: the number of memhavocs sea-guard-null-memhavoc
/// guarded (their pointer may be null), plus those of a pointer that may be
/// null sea-drop-fresh-memhavoc dropped as no-ops. sea-vc reports it as
/// `assume.memhavoc-null-noop: vc sites=<n>`.
inline constexpr llvm::StringLiteral kMemhavocNullGuardsAttr =
    "sea.memhavoc_null_guards";
inline constexpr llvm::StringLiteral kDropFreshInbAttr =
    "sea.a_inb.drop_fresh_memhavoc";

/// sea-split-critical-edges: a new block on every critical edge.
std::unique_ptr<mlir::Pass> createSplitCriticalEdgesPass();

/// sea-split-at-checks: every sea.assume, sea.assert and sea.unreachable
/// starts a block, entered from a block that ends right before it (sea-vc
/// --reach=checks); `blocks`: every block is split at its front (--reach=
/// blocks). Adds the splits to `*splits`.
/// sea-split-assert-failures: before each sea.assert with a reach site k,
/// `cond_br c, ^pass, ^fail`, ^fail holding the reach-site marker of k's
/// failure (kAssertFailMarker), both branching to the assert: a reach
/// target reached iff an execution reaches the assert with c false
/// (sea-vc --reach-failures). The program means the same (the marker is a
/// print).
/// sea-split-covers: each sea.cover %c -> `cond_br %c, ^hit, ^pass`, ^hit
/// holding the reach-site marker of the cover (kCoverMarker; the cover's
/// location and reach site), both branching to the rest of the block: a
/// reach target reached iff an execution reaches the cover with %c = 1
/// (sea-vc --reach, kind covers). The cover is erased; the program means
/// the same (a cover and the marker change nothing).
/// sea-erase-covers: every sea.cover of the module erased (the safety
/// query, and reach runs without kind covers, ignore covers); adds their
/// number to `*erased`.
std::unique_ptr<mlir::Pass> createSplitAssertFailuresPass();
std::unique_ptr<mlir::Pass> createSplitCoversPass();
/// sea-split-covers on one cover (in a program's body); returns its marker,
/// or null after an error (reach.cover-nested: a cover in a nested region).
mlir::Operation *splitCover(CoverOp cover);
std::unique_ptr<mlir::Pass> createEraseCoversPass(unsigned *erased = nullptr);
std::unique_ptr<mlir::Pass> createSplitAtChecksPass(bool blocks = false,
                                                    unsigned *splits = nullptr);

/// sea-reach-target: R_T of the reach target `id` (sea/Interp/ReachTargets.h;
/// `blocks`: a block target), the program with every assert dropped and an
/// assert(false) at the top of T (lib/Transforms/ReachTarget.cpp).
std::unique_ptr<mlir::Pass> createReachTargetPass(std::string id,
                                                  bool blocks = false);
std::unique_ptr<mlir::Pass> createReachTargetPass();

/// R_T of the target whose op (a block target: the block's first op) is
/// `target`, in place; the new assert gets kReachTargetAttr = `id`. Fails
/// (postcondition) only on a bug.
mlir::LogicalResult buildReachTargetProgram(ProgramOp program,
                                            mlir::Operation *target,
                                            llvm::StringRef id);

/// R_T's sea.assert carries kReachTargetAttr (sea/Interp/ReachTargets.h).

/// sea-apply-tracking: tracking_on/off markers -> `tracked` updates.
std::unique_ptr<mlir::Pass> createApplyTrackingPass();

/// sea-verify-shadow: the shadow-memory refusals (verifyShadowMemories,
/// sea/Dialect/Sea/ShadowMemory.h); the program is not changed.
std::unique_ptr<mlir::Pass> createVerifyShadowPass();

/// sea-lower-shadow: pair keys (sea.shadow.key) for the pointer-indexed
/// shadow memories not of the per-object form.
std::unique_ptr<mlir::Pass> createLowerShadowPass();

/// sea-lower-tracking: modification tracking -> shadow memory chains keyed
/// by object base.
std::unique_ptr<mlir::Pass> createLowerTrackingPass();

/// The address companion of the fat-pointer lowering (sea-lower-fat-
/// pointers ptr-meta-addr, sea-vc --ptr-meta-addr; LowerFatPointers.cpp):
/// Off: none; a pointer loaded from memory is assumed to carry the
///   metadata of the pointer whose bytes the cell holds (the named
///   assumption ptr-meta-intact, counted in kPtrMetaAttr);
/// Check: a third companion, the address the metadata belongs to, kept in
///   memory with the others; every bounds check of sea-check-inb
///   (kInbDerefAttr) also requires the pointer's address to be that one.
enum class PtrMetaAddr { Off, Check };
/// The offset / size companions of a root memory (sea.mem.nondet,
/// sea.mem.const) in the fat-pointer lowering (sea-lower-fat-pointers
/// ptr-meta-root, sea-vc --ptr-meta-root; LowerFatPointers.cpp):
/// Zero (default): constant 0, the metadata of a pointer made from an
/// integer: a pointer loaded from a cell no pointer was stored to has size
/// 0, is not dereferenceable, and fails every bounds check of a non-empty
/// access; Free: unconstrained (the program's own assumes about such a
/// pointer constrain them).
enum class PtrMetaRoot { Free, Zero };
/// sea-lower-fat-pointers: explicit offset / size companions of pointers
/// and of pointer-holding memories; sea.ptr.base / dereferenceable become
/// arithmetic on them.
std::unique_ptr<mlir::Pass>
createLowerFatPointersPass(PtrMetaAddr metaAddr = PtrMetaAddr::Off,
                           PtrMetaRoot metaRoot = PtrMetaRoot::Zero);
/// On the sea.program after sea-lower-fat-pointers, when some metadata
/// query (sea.ptr.base / dereferenceable) is about a pointer loaded from
/// memory (through ptr.add, ptr.index, select, block arguments): a
/// dictionary of i64 {loads, unchecked, checked, int_writes, int_loads,
/// partial_ptr_writes, aligned_ptr_writes, root_zero, unwritten_loads}.
/// loads: the pointer loads of the program; unchecked: the queries whose
/// answer rests on the metadata of a loaded pointer without an address
/// check (every such query with ptr-meta-addr=off; with check, the
/// program's own queries, which are not marked kInbDerefAttr); checked:
/// the marked queries that got the address check (check). Counted where
/// the lowering makes them (a query a later fold removes still counts).
/// int_writes: the integer stores, memsets, memhavocs and fills of a
/// pointer-holding memory; int_loads: the integer loads from one;
/// partial_ptr_writes: its pointer stores and memmoves that may cover part
/// of a stored pointer (align below the pointer's size, or a memmove
/// length that is not a constant multiple of it); aligned_ptr_writes: the
/// others, whole cells by their trusted align annotations (all syntactic,
/// by def-use class of the memory); root_zero: 1 with
/// ptr-meta-root=zero; unwritten_loads (zero only): the pointer loads
/// from a memory value no pointer store, memset or fill reaches through
/// def-use (memory operands, memmove sources, block arguments): each
/// warned fat.ptr-load-unwritten, the loaded pointer has size 0. The
/// dictionary is also there when only unwritten_loads is nonzero. A
/// pointer block argument counts as loaded when the program has a pointer
/// load (conservative).
/// Read by readPtrMetaCounts; what rests on which assumption is
/// PtrMetaCounts' (sea-vc's assume lines, --check-inb's under=).
inline constexpr llvm::StringLiteral kPtrMetaAttr = "sea.ptr_meta";
/// The counters of kPtrMetaAttr (all 0 without it).
struct PtrMetaCounts {
  uint64_t loads = 0, unchecked = 0, checked = 0, intWrites = 0, intLoads = 0,
           partialPtrWrites = 0, alignedPtrWrites = 0, unwrittenLoads = 0;
  bool rootZero = false;
  /// ptr-meta-intact: any query of a loaded pointer's metadata without the
  /// address check, unless the companions provably belong to the cell's
  /// bytes. An integer write, a pointer store over part of another, or a
  /// cell no pointer was stored to with free root companions (which the
  /// program's own assumes may constrain) each leave metadata that does
  /// not. With zero roots (rootZero) and neither integer writes nor
  /// partial pointer writes into a pointer-holding memory, a cell's
  /// companions are those of the whole pointer last stored at its address
  /// if its bytes are that pointer's, and (0, 0) otherwise, the metadata of
  /// a pointer made from an integer (LowerFatPointers.cpp, "Zero roots").
  bool metaIntactBySyntax() const {
    return rootZero && !intWrites && !partialPtrWrites;
  }
  bool restsOnMetaIntact() const { return unchecked && !metaIntactBySyntax(); }
  /// ptr-int-copy-inb (ptr-meta-addr=check): an address check, and bytes
  /// of a pointer that can reach a cell holding another one other than as
  /// a whole pointer: copied as integers (an integer load and an integer
  /// write), or by a pointer store or memmove that may cover part of a
  /// stored pointer. The check compares the loaded bytes with the address
  /// the metadata belongs to; such bytes equal to it pass, while --seam
  /// may give the load the copied pointer's object. The assumption, those
  /// bytes come from pointers in their object or one past their end, with
  /// placement's redzone puts copied whole-pointer bytes in that pointer's
  /// object only, so equal bytes mean the same object ([HYP] for bytes
  /// mixed from two pointers by a partial write). Aligned pointer writes
  /// (alignedPtrWrites) cover whole cells by their trusted align. A cell
  /// no pointer was stored to has a free address companion, so the check
  /// can fail there and needs nothing.
  bool restsOnIntCopyInb() const {
    return checked && ((intLoads && intWrites) || partialPtrWrites);
  }
};
PtrMetaCounts readPtrMetaCounts(mlir::Operation *program);

/// sea-canonicalize: upstream canonicalize inside a BlockOrderScope (the
/// driver's listener), so the no-clobber guard of the load folds answers
/// reachability by a cached topological order (sea/Dialect/Sea/
/// BlockOrder.h); the same rewrites. The VC lowering's canonicalize.
std::unique_ptr<mlir::Pass> createCanonicalizePass();
/// sea-normalize-bool: the i1 normal forms of the sea folders and
/// canonicalization patterns (select x, true, false -> x; icmp of an i1 or
/// its extension with a constant -> 0, 1, x or `icmp ne x, true`; the
/// negation of a comparison with no other use -> the inverse comparison),
/// on the i1 ops only; in the VC lowering after sccp, before its cse
/// (docs/design/FactFolds.md, K8).
std::unique_ptr<mlir::Pass> createNormalizeBoolPass();
/// sea-drop-fresh-memhavoc: memhavoc of an object nothing wrote or read
/// since its allocation is a no-op: removed. A pointer that may be null
/// follows `memhavocNullNoop` (--memhavoc-null): noop drops it and counts
/// it in kMemhavocNullGuardsAttr, error keeps it.
std::unique_ptr<mlir::Pass>
createDropFreshMemHavocPass(bool memhavocNullNoop = true);
/// sea-guard-null-memhavoc: a memhavoc whose pointer may be null runs only
/// when it is not (memhavoc of null is a no-op; GuardNullMemHavoc.cpp).
std::unique_ptr<mlir::Pass> createGuardNullMemHavocPass();

/// sea-ptr-int-idiom: a choice between a pointer and null written through
/// integers (`from_int(select(c, 0, to_int(p)))`, `from_int(sext(b) &
/// to_int(p))`) -> a sea.select of pointers; every other sea.ptr.from_int
/// stays. Rests on the named assumption ptrint-provenance (the round trip
/// keeps p's object; PtrIntIdiom.cpp, docs/design/PtrSort.md). Off by
/// default: sea-vc --ptr-int-idiom, sea-vc-lower{ptr-int-idiom=true}.
std::unique_ptr<mlir::Pass> createPtrIntIdiomPass();
/// On the sea.program after sea-ptr-int-idiom: its counters (i64
/// attributes select, mask, from-int-left).
inline constexpr llvm::StringLiteral kPtrIntIdiomStatsAttr =
    "sea.ptr_int_idiom";

/// sea-lower-box-all: a sea.box.all whose result is only asserted (through
/// i1 sea.and / sea.or) -> its body at one arbitrary index of the box
/// (LowerBoxAll.cpp, docs/design/BoxAll.md); other uses are errors.
std::unique_ptr<mlir::Pass> createLowerBoxAllPass();
/// With expand-max = \p expandMax: a box of constant upper bounds and at
/// most that many indices is expanded (the body at every index).
std::unique_ptr<mlir::Pass> createLowerBoxAllPass(unsigned expandMax);
/// The default of expand-max (sea-vc --box-all-expand); untuned,
/// docs/design/BoxAll.md.
inline constexpr unsigned kBoxAllExpandDefault = 16;
/// The largest expand-max (the indices of one expanded box): a guard
/// against a mistaken K, well above the measured crossover
/// (docs/design/BoxAll.md).
inline constexpr unsigned kMaxBoxAllExpand = 1024;
/// With witness = \p witness too: the one-index form puts the box's bound
/// into the claim, `or(t outside the box, body(t))`, with no assume and no
/// guard block, and marks each index nondet kWitnessAttr: the form
/// sea-merge-witnesses merges (docs/design/WitnessMerge.md).
std::unique_ptr<mlir::Pass> createLowerBoxAllPass(unsigned expandMax,
                                                  bool witness);
/// On the sea.program after sea-lower-box-all: its counters (i64
/// attributes: lowered, guarded, expanded, expand-max, empty, dead,
/// nondets, and witness with witness=true; `vc.box-all`).
inline constexpr llvm::StringLiteral kBoxAllStatsAttr = "sea.box_all";

/// sea-merge-witnesses: witness nondets (every use of their forward cone
/// through pure ops and loads is an assert condition) of one type share one
/// nondet at the entry, no two in one conjunct of an assert; an address
/// `ptr.add(q, w)`, q = `ptr.add(... ptr.add(b, o_1) ..., o_m)`, is
/// re-indexed to `ptr.add(p, c)`, p the deepest pointer of the chain that
/// the class's members over b share (q itself when alone), with w = c minus
/// the offsets above p (MergeWitnesses.cpp, docs/design/WitnessMerge.md).
/// Exact for
/// the safety query. Candidates: the nondets marked kWitnessAttr, every
/// integer nondet with all=true.
std::unique_ptr<mlir::Pass> createMergeWitnessesPass();
/// The unit attribute of a nondet made to be a witness (sea-lower-box-all
/// with witness=true; the shared nondets of sea-merge-witnesses). A hint
/// of which nondets to try: sea-merge-witnesses checks the cone of each.
inline constexpr llvm::StringLiteral kWitnessAttr = "sea.witness";
/// On the sea.program after sea-merge-witnesses: its counters (i64
/// attributes; `vc.merge-witnesses`). Its presence also marks a program
/// whose asserts must stay asserts: sea-split-asserts refuses it
/// (split-asserts.merged-witnesses).
inline constexpr llvm::StringLiteral kMergeWitnessesStatsAttr =
    "sea.merge_witnesses";

/// sea-widen-memory: byte memories whose accesses are all k-aligned whole
/// words get k-byte cells (aligned word layout); per memory, the largest
/// k <= the option's k (a power of two >= 2) that qualifies, or only the
/// option's k with per-class=false.
std::unique_ptr<mlir::Pass> createWidenMemoryPass();
/// On the sea.program after sea-widen-memory: its counters (i64 attributes:
/// k, classes, widened-<k> per word size, bytes, other;
/// `vc.widen-memory`).
inline constexpr llvm::StringLiteral kWidenMemoryStatsAttr = "sea.widen_memory";

/// The passes of the VC lowering that sea-vc --lower-disable can leave
/// out: optimizations, the program stays in the form sea-vc encodes
/// without them. sccp also folds constant conditions (fold=false of the
/// pipeline); cse and canonicalize are each of their runs (--lower-opt=false
/// leaves out all three runs). sea-assume-fold: the uses of i1 values that
/// dominating assumes and asserts or the edges into a block fix (on with
/// the fold of the pipeline).
/// sea-prune-edges: edges on which no execution reaches a check (on with
/// the fold of the pipeline; sea-vc leaves it out under --reach). Not
/// sea-drop-fresh-memhavoc: it also decides
/// that a memhavoc of a fresh object is no modification (tracking), a
/// semantics decision.
enum LowerDisable : unsigned {
  LowerDisableSccp = 1u << 0,
  LowerDisableCse = 1u << 1,
  LowerDisableCanonicalize = 1u << 2,
  LowerDisableAssumeFold = 1u << 3,
  LowerDisablePruneEdges = 1u << 4,
  LowerDisableNormalizeBool = 1u << 5,
};

/// What sea-range-fold does with a value the integer ranges settle
/// (sea/Transforms/RangeFold.h): nothing (Off: the pass does not run),
/// replace it (Fold), or assert that it has the settled value and keep it
/// (Check: the paranoid job; the program's own asserts are dropped).
enum class RangeFoldMode { Off, Fold, Check };

/// Adds the passes that bring a program into the form sea-vc encodes:
/// folding constants (sccp; \p fold false leaves it out, for the oracle
/// that matches values by location), scalarizing structs, placement (if
/// abstract), expanding symbolic memsets, splitting critical edges,
/// splitting wide accesses, expanding intrinsics (except mul overflow if the
/// solver encodes it: \p nativeMulOverflow). \p widenMemory k > 0 runs
/// sea-widen-memory{k} (k the largest word size) after sccp. \p expandMemSet
/// false leaves sea-expand-memset out: the encoding with memory-operation terms
/// (sea-vc --seam, docs/design/SeaM-memops.md) takes symbolic lengths exactly,
/// with no bound. The pipeline depends on the selected memory encoding.
/// \p widenReport: sea-widen-memory remarks, per memory, widened or why not.
/// \p keepByteWide: sea-split-wide-access leaves wide accesses of byte
/// memories whole (width terms, sea-vc --seam --seam-wide).
/// \p checkAlign: the A-ALIGN discharge job (sea-check-align after
/// placement, before widening and splitting). \p checkPtrIndex: the GEP
/// promise job (sea-check-ptr-index, at the same place; 2: its diagnostic
/// assume-asserts form); not with checkAlign (each drops the program's
/// asserts). \p opt: upstream cse after sccp, canonicalize + cse after the
/// lowerings (sea-vc --lower-opt, default on); sea-split-critical-edges
/// runs last either way. \p disable: the optimization passes left out
/// (LowerDisable bits; sea-vc --lower-disable), each one whose absence
/// keeps the output in BMC form, so that a lowering with and without it
/// can be compared (utils/cover-diff.py). \p place: external placement
/// files of sea-place-static (with either file the pass runs on a concrete
/// program too: it has no objects to place, and writes an empty file).
/// \p rangeFold: sea-range-fold (after a cse, right before the final
/// canonicalize; sea-vc --range-fold, default off). sea-assume-fold runs
/// right before the first sea-merge-asserts when \p fold is on and \p
/// disable does not name it; sea-prune-edges right after the final
/// canonicalize + cse (its rounds run sea-assume-fold's rewrite unless
/// disabled, canonicalize and cse as \p opt and \p disable say), on the
/// same conditions.
/// \p expandMemMove: sea-expand-small-memmove{max-bytes=K} after the
/// metadata lowerings, placement and widening (sea-vc --expand-memmove,
/// default 0: not run); \p ptrCompanion: its option ptr-companion (sea-vc
/// --ptr-companion is not off: every memmove kept). \p boxAllExpand:
/// sea-lower-box-all{expand-max=K} (sea-vc --box-all-expand).
/// \p widenPerClass: sea-widen-memory's per-class (false: one word size,
/// k; sea-vc --widen-memory-per-class). \p expandByteFills: false keeps
/// the fills of byte memories (sea-expand-mem-fill{keep-bytes}; sea-vc
/// --seam encodes them as terms). \p ptrMetaAddr: sea-lower-fat-pointers'
/// ptr-meta-addr (sea-vc --ptr-meta-addr). \p checkShadowStart: the
/// shadow-start job (sea-check-shadow-start, abstract programs, before
/// sea-lower-shadow); not with checkAlign or checkPtrIndex.
void buildVCLoweringPipeline(
    mlir::OpPassManager &pm, bool abstract, bool nativeMulOverflow = false,
    bool fold = true, unsigned widenMemory = 0, bool expandMemSet = true,
    bool widenReport = false, bool keepByteWide = false,
    bool checkAlign = false, unsigned checkPtrIndex = 0, bool opt = true,
    bool memhavocNullNoop = true, unsigned disable = 0,
    const PlaceFiles &place = {}, RangeFoldMode rangeFold = RangeFoldMode::Off,
    unsigned expandMemMove = 0, bool ptrCompanion = false,
    unsigned boxAllExpand = kBoxAllExpandDefault, bool widenPerClass = true,
    bool expandByteFills = true, PtrMetaAddr ptrMetaAddr = PtrMetaAddr::Off,
    PtrMetaRoot ptrMetaRoot = PtrMetaRoot::Zero,
    BoxSetKeep keepBoxSet = BoxSetKeep::None, bool mergeWitnesses = false,
    bool checkShadowStart = false);

/// The options of the VC lowering (buildVCLoweringPipeline's parameters,
/// documented there), for its stages one by one.
struct VCLowerConfig {
  bool abstract = false;
  bool nativeMulOverflow = false;
  bool fold = true;
  unsigned widenMemory = 0;
  bool expandMemSet = true;
  bool widenReport = false;
  bool keepByteWide = false;
  bool checkAlign = false;
  unsigned checkPtrIndex = 0;
  bool checkShadowStart = false;
  bool opt = true;
  bool memhavocNullNoop = true;
  unsigned disable = 0;
  PlaceFiles place;
  RangeFoldMode rangeFold = RangeFoldMode::Off;
  unsigned expandMemMove = 0;
  bool ptrCompanion = false;
  unsigned boxAllExpand = kBoxAllExpandDefault;
  /// sea-lower-box-all in witness form and sea-merge-witnesses after it
  /// (sea-vc --merge-witnesses; the safety query only: a job that turns
  /// asserts into assumes or targets runs without, docs/design/WitnessMerge.md)
  bool mergeWitnesses = false;
  bool widenPerClass = true;
  bool expandByteFills = true;
  /// the sea.box.set ops kept: every one (--mem=lambda encodes them
  /// directly), the mgen ones (--seam), none
  BoxSetKeep keepBoxSet = BoxSetKeep::None;
  PtrMetaAddr ptrMetaAddr = PtrMetaAddr::Off;
  PtrMetaRoot ptrMetaRoot = PtrMetaRoot::Zero;
};
/// The stages of the VC lowering, which buildVCLoweringPipeline runs in
/// this order: prefix (sea-apply-tracking, sea-lower-box-all, sccp, cse,
/// sea-scalarize-structs), memory (the metadata lowerings and placement of
/// an abstract program, the check jobs, widening, the memory-operation
/// expansions), assume-fold (sea-assume-fold), then sea-merge-asserts
/// (assertion uniquing), then the tail (sea-split-wide-access,
/// sea-expand-intrinsics, sea-range-fold, canonicalize, cse,
/// sea-prune-edges, sea-merge-asserts again, sea-split-critical-edges).
/// Each adds passes to a sea.program pass manager. A job may combine them
/// differently (sea-vc --check-inb: docs/design/CheckInb.md).
void addVCLowerPrefix(mlir::OpPassManager &prog, const VCLowerConfig &c);
void addVCLowerMemory(mlir::OpPassManager &prog, const VCLowerConfig &c);
void addVCAssumeFold(mlir::OpPassManager &prog, const VCLowerConfig &c);
void addVCLowerTail(mlir::OpPassManager &prog, const VCLowerConfig &c);
/// The optimize stage of a program with many asserts: sccp,
/// sea-normalize-bool, cse, sea-assume-fold, canonicalize, cse (as the
/// options enable them). Exact:
/// a check that dominating checks or assumes imply folds to true (the
/// first failing assert of a path is the one that counts).
void addVCOptimizeChecks(mlir::OpPassManager &prog, const VCLowerConfig &c);

/// Attaches the `lower.pass` log (one level-1 event per pass run: ops
/// before and after, time; lib/Transforms/PassLog.cpp) to \p pm. Costs a
/// check per pass when the tag is off.
void addPassLog(mlir::PassManager &pm);

/// Registers all sea passes with the global registry (for sea-opt).
void registerPasses();

} // namespace sea

#endif // SEA_TRANSFORMS_PASSES_H
