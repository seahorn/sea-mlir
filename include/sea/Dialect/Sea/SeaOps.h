// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- SeaOps.h - sea dialect operations ------------------------*- C++ -*-===//

#ifndef SEA_DIALECT_SEA_SEAOPS_H
#define SEA_DIALECT_SEA_SEAOPS_H

#include "mlir/IR/BuiltinTypes.h"
#include "mlir/IR/Dialect.h"
#include "mlir/IR/OpDefinition.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Interfaces/CallInterfaces.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "mlir/Interfaces/FunctionInterfaces.h"
#include "mlir/Interfaces/InferIntRangeInterface.h"
#include "mlir/Interfaces/InferTypeOpInterface.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/ADT/StringSet.h"
#include <memory>

#include "sea/Dialect/Sea/FloatingPoint.h"
#include "sea/Dialect/Sea/FpOps.h"
#include "sea/Dialect/Sea/SeaDialect.h"
#include "sea/Dialect/Sea/SeaTypes.h"

namespace mlir {
class OpAsmParser;
class OpAsmPrinter;
} // namespace mlir

namespace sea {
/// The context of a nondet site (docs/design/Unroll.md, "Names"): on a copy
/// of a site op made by unrolling, the stack of iteration indices of its
/// enclosing loops, outermost first (`ctx [3, 0]`). Represented as an
/// ArrayAttr of i64 IntegerAttr entries; call-site entries (`@<site>`, with
/// functions) will be a second kind of element. Null is the empty context,
/// which prints nothing, so loop-free programs read and print as before.
/// The verifier of NondetSiteOpInterface: a present context is not empty
/// and its entries are non-negative i64 integers.
mlir::LogicalResult verifySiteContext(mlir::Operation *op, mlir::ArrayAttr ctx);
/// Why \p op may not be in the body of a macro (`sea.func`) or of a
/// `sea.loop` summary region, other than as its terminator; empty: it may
/// (docs/design/PureFunctions.md, section 2). A sea op without regions,
/// successors, terminator role or memory effects, with integer operands and
/// results only and no `nsw` / `nuw`: such an op is total, so the body
/// cannot fail. `sea.call` passes.
std::string macroBodyRefusal(mlir::Operation *op);
/// The summary entry `*` of a context (docs/design/PureLoops.md, D6): the
/// context c·[*] of a summarized loop's one iteration, which no execution
/// produces (iteration indices are non-negative), so its keys are disjoint
/// from every c·[n]. Stored as this i64 value; printed `*` in the IR and
/// in ctxText, `s` in siteKey (`nd.7.s`).
inline constexpr int64_t kSummaryCtxEntry = -1;
/// `custom<SiteContext>($ctx)`: ` ctx [3, 0]`, or nothing.
mlir::ParseResult parseSiteContext(mlir::OpAsmParser &parser,
                                   mlir::ArrayAttr &ctx);
void printSiteContext(mlir::OpAsmPrinter &printer, mlir::Operation *op,
                      mlir::ArrayAttr ctx);
/// The key of a site in a context, the part of every name built from a
/// site: `<site>` for the empty context, else `<site>.<e1>.<e2>...`
/// (`7.3.0`; the summary entry is `s`: `7.s`). Distinct (site, context)
/// pairs give distinct keys. The VC
/// constant of a nondet is `nd.<key>` (sea/VC/Names.h), a placed object
/// `<kind>.<key>` (sea-place-static).
std::string siteKey(uint64_t site, mlir::ArrayAttr ctx);
/// The same for a context given as its entries (the interpreter's run-time
/// context of a site in a loop).
std::string siteKey(uint64_t site, llvm::ArrayRef<int64_t> ctx);
/// The entries of a context attribute (none for null).
llvm::SmallVector<int64_t, 4> ctxEntries(mlir::ArrayAttr ctx);
/// A context in the text of input files and run reports: `[3,0]` (no
/// spaces; `[]` for the empty context; the summary entry is `*`).
std::string ctxText(llvm::ArrayRef<int64_t> ctx);
/// Parses ctxText's form (spaces after commas allowed); fails on anything
/// else, a negative entry included.
mlir::LogicalResult parseCtxText(llvm::StringRef text,
                                 llvm::SmallVectorImpl<int64_t> &ctx);
} // namespace sea

#include "sea/Dialect/Sea/SeaInterfaces.h.inc"

namespace sea {
/// siteKey of a site op (one with a site).
std::string siteKey(NondetSiteOpInterface op);
/// The first op of `program` (a sea.program) whose site has a non-empty
/// context, or null: tools that do not look up nondet values by context yet
/// refuse such programs.
mlir::Operation *findSiteWithContext(mlir::Operation *program);
/// The nondet sites (site, context) of the ops of `NondetSiteOpInterface`
/// in `body` are unique: a sea.program's rule, and a seaimp.proc's in its
/// own namespace (docs/design/Procedures.md). Emits the error on the second
/// op of a pair.
mlir::LogicalResult verifyUniqueSites(mlir::Region &body);
} // namespace sea

namespace sea {
/// True if `use` consumes a memory version (Memory.md, "In place"): operand
/// 0 of an update that returns the next version, an operand of a
/// terminator (a branch passes it to a block argument), a state (`iter`)
/// operand of a sea.loop (not its `ins`). Readers (load, memmove's
/// source, is_modified) are not consumers.
bool isMemConsumer(mlir::OpOperand &use);
/// The blocks that may run after `use`, a consumer of a memory version
/// (isMemConsumer), took it, added to `seen`: for a branch, the blocks
/// reachable from the successor of the edge that forwards this operand (none
/// when no edge forwards it); for any other consumer, the blocks reachable
/// from its own block, that block included. A version passed in a block
/// of `seen` is not the last one on its path: loopWrites' check of
/// forwarded exit memories (LoopWriteExit::source).
void memConsumerReach(mlir::OpOperand &use,
                      llvm::SmallPtrSetImpl<mlir::Block *> &seen);

/// A broken memory rule of a sea.loop body (docs/design/PureLoops.md, the
/// verifier rules on memory): `at` with `message`, and the other op of the
/// pair, if any, with `noteText`.
struct LoopMemoryViolation {
  LoopMemoryViolation(mlir::Operation *at, std::string message,
                      mlir::Operation *note = nullptr,
                      std::string noteText = "")
      : at(at), message(std::move(message)), note(note),
        noteText(std::move(noteText)) {}
  mlir::Operation *at;
  std::string message;
  mlir::Operation *note;
  std::string noteText;
};
/// The first memory rule that the body of the sea.loop `loop` breaks: a
/// consumed input, a version passed twice by loop.next / loop.exit, not the
/// last version (rule L), the in-place rule (rule I). The sea.loop
/// verifier's check, also run by sea-lift-loops on the loops it makes.
std::optional<LoopMemoryViolation> loopMemoryViolation(mlir::Operation *loop);

/// One iteration of a loop body as an acyclic CFG, for the memory rules
/// of the sea.loop verifier and of sea-lift-loops (which states them on
/// the CFG before lifting). `counts(use)`: the consumer use belongs to the
/// iteration's own level (a sea.loop body; in a CFG loop, the blocks of
/// the loop that no inner loop contains, and the exit edges of inner loops
/// into them); `topo` numbers the blocks the iteration may visit so that
/// every followed edge u -> v has topo(u) < topo(v); `follows(u, v)`: the
/// edge stays in the iteration (not a feedback or exit edge); `nested(use)`:
/// for a use that starts a nested loop (a sea.loop's `iter` operand, an
/// edge into an inner CFG loop's head), what the nested loop does with
/// that version (`Nested`); none for any other use. Reachability is a DFS
/// bounded by the target's number, cached; every traversal is iterative.
class MemIteration {
public:
  /// A nested loop seen from the iteration: `inPlace`, its body updates
  /// the version in place (its head argument, or an argument forwarded
  /// from it, has an `inplace` consumer); `passes`, the block arguments of
  /// the iteration its exits may bind to the version unchanged (the head
  /// argument or such an alias passed to a loop.exit, on some path: a
  /// possible alias counts as one).
  struct Nested {
    bool inPlace = false;
    llvm::SmallVector<mlir::BlockArgument, 2> passes;
  };
  MemIteration(
      llvm::function_ref<bool(mlir::OpOperand &)> counts,
      llvm::function_ref<unsigned(mlir::Block *)> topo,
      llvm::function_ref<bool(mlir::Block *, mlir::Block *)> follows,
      llvm::function_ref<std::optional<Nested>(mlir::OpOperand &)> nested)
      : counts(counts), topo(topo), follows(follows), nested(nested) {}

  /// A conflict of the in-place rule (Memory.md, "In place"): `later` and
  /// `earlier` consume one version, or one and an alias of it (a block
  /// argument that an edge of the path bound to it), on one path, and one
  /// of them, or a consumer its version is forwarded to on that path,
  /// updates it `inplace` (a nested loop whose body does counts as one).
  /// Two plain consumers are a persistent fork.
  struct Conflict {
    mlir::Operation *later = nullptr;
    mlir::Operation *earlier = nullptr;
  };
  /// The first conflict over the memory values defined in `blocks` (block
  /// arguments and op results), or none.
  std::optional<Conflict>
  findInPlaceConflict(llvm::ArrayRef<mlir::Block *> blocks);
  /// A consumer of the operand `use` of a loop.next / loop.exit that may
  /// run before it on its path: the version passed is not the last one.
  /// Null when none.
  mlir::Operation *earlierConsumer(mlir::OpOperand &use);
  /// True if `to` is reachable from `from` (inclusive) along followed edges.
  bool reaches(mlir::Block *from, mlir::Block *to);
  /// The `nested` answer of the sea.loop verifier for the `iter` operand
  /// `use` of the sea.loop `loop`: from its head argument, every use
  /// followed (a sea.loop body is isolated: its uses are its own), through
  /// branches, nested loops' `iter` (and what they pass through) and
  /// `loop`'s own loop.exit operands to its exit blocks' arguments.
  static Nested nestedLoop(mlir::Operation *loop, unsigned iterIndex);

private:
  /// Where a consumer use takes the version: an op in its block, or a
  /// branch edge (`succ` >= 0).
  struct Pos {
    mlir::Block *block;
    mlir::Operation *op;
    int succ;
  };
  /// The blocks before (reaching) and after (reached from) a point.
  struct Around {
    llvm::DenseSet<mlir::Block *> before, after;
  };
  Pos posOf(mlir::OpOperand &use);
  /// x may run before y (or they are one point) on some path
  bool le(const Pos &x, const Pos &y);
  bool le(const Pos &x, const Pos &y, const Around &q, bool xIsQ);
  const Around &around(const Pos &q);
  /// the block argument a followed edge binds `use` to, if any
  /// the block arguments `use` binds its version to: a followed edge's
  /// argument, or what a nested loop passes through
  llvm::SmallVector<mlir::BlockArgument, 2> forwardedTo(mlir::OpOperand &use);
  std::optional<Nested> nestedOf(mlir::OpOperand &use);
  bool inPlace(mlir::OpOperand &use);
  bool leads(mlir::OpOperand &use);
  bool leadsValue(mlir::Value v);
  bool conflictAfter(const Pos &q, mlir::Value a);
  llvm::SmallVector<mlir::OpOperand *, 4> consumers(mlir::Value v);

  // function_refs: the callables passed to the constructor must outlive
  // the MemIteration (name them as locals; never pass temporaries)
  llvm::function_ref<bool(mlir::OpOperand &)> counts;
  llvm::function_ref<unsigned(mlir::Block *)> topo;
  llvm::function_ref<bool(mlir::Block *, mlir::Block *)> follows;
  llvm::function_ref<std::optional<Nested>(mlir::OpOperand &)> nested;
  llvm::DenseMap<std::pair<mlir::Block *, mlir::Block *>, bool> reachCache;
  llvm::DenseMap<mlir::Value, bool> leadCache;
  llvm::DenseMap<mlir::OpOperand *, std::optional<Nested>> nestedCache;
  llvm::DenseMap<std::pair<mlir::Operation *, int>, std::unique_ptr<Around>>
      aroundCache;
};
/// The first sea.loop in `root` (docs/design/PureLoops.md), or null.
mlir::Operation *findLoopOp(mlir::Operation *root);
/// Why `op` may not be in a sea.box.set body (empty: it may): a pure
/// integer op, total, no effect, no nsw / nuw (docs/design/BoxSet.md).
std::string boxSetBodyRefusal(mlir::Operation *op);
} // namespace sea

namespace sea {
/// The side effect of print ops (sea.print*): an output stream, so prints
/// are not dead and keep their order; no program state.
struct PrintResource : public mlir::SideEffects::Resource::Base<PrintResource> {
  llvm::StringRef getName() const final { return "<Print>"; }
};
/// True for sea.print, sea.print.mem, sea.print.scope, sea.print.end: ops
/// that never change a program's meaning (docs/design/Print.md).
bool isPrintOp(mlir::Operation *op);
/// The op after `op` in its block, skipping print ops (they never change a
/// program's shape: an assert is "right before" the halt with prints
/// between them).
mlir::Operation *nextNonPrintOp(mlir::Operation *op);
/// Whether a pass may give `v` a strong print without changing what the
/// lowering accepts or the query: false when `v` is a sea.box.all claim or
/// an i1 sea.and / sea.or tree over one. sea-lower-box-all wants every use
/// of a claim, through and / or, in assert polarity (a print is error
/// box-all.use-print), and sea-merge-witnesses refuses a box index whose
/// cone reaches a print (docs/design/Print.md, "Strong prints made by
/// passes").
bool mayPrintStrong(mlir::Value v);
/// The names a weak print may use for `v` (docs/design/Print.md): the name
/// of its NameLoc (a block argument, or the result of a one-result op), and
/// `nd.<site>` for the result of a nondet op (sea.nondet,
/// sea.struct.nondet, sea.ptr.nondet, sea.mem.nondet, sea.memhavoc).
llvm::SmallVector<std::string, 2> printNamesOf(mlir::Value v);
/// The preferred one of them (the NameLoc's), or none.
std::optional<std::string> printNameOf(mlir::Value v);
/// The reach site of a check (an i64 discardable attribute on sea.assume
/// and sea.assert, set before the lowering by sea::tagReachSites,
/// sea/VC/Reach.h): the check's position in the input program. The ops a
/// lowering makes in a check's place keep it: the sea.unreachable of a
/// folded assume of false (the same top of op), and the sea.assume
/// sea-merge-asserts makes of an assert (reached once the assert holds).
inline constexpr llvm::StringLiteral kReachSiteAttr = "sea.reach_site";
/// On a sea.program (a unit attribute; sea-vc --reach-keep-sites): the
/// canonicalizer does not erase a tagged assume or assert of the constant
/// true, it replaces it by a reach-site marker, so that the site stays a
/// reach target. Without it, the lowering is the normal one.
inline constexpr llvm::StringLiteral kKeepReachSitesAttr =
    "sea.keep_reach_sites";
/// On a sea.program (a unit attribute; sea-vc --reach-failures):
/// sea-merge-asserts starts the landing block of a tagged assert with the
/// reach-site marker of its failure (kAssertFailMarker).
inline constexpr llvm::StringLiteral kReachFailuresAttr = "sea.reach_failures";
/// On a reach-site marker that stands for a check of the constant true (a
/// unit attribute; the canonicalizer under kKeepReachSitesAttr): reported
/// as `cond=true`. Markers of a check a job dropped (sea-check-inb, ...)
/// have none.
inline constexpr llvm::StringLiteral kReachCondTrueAttr = "sea.reach_cond_true";
/// A reach-site marker: `sea.print "<op name>"`, a tag line with the
/// reach site (kReachSiteAttr) of the check of true it replaced (its op
/// name: sea.assume or sea.assert). Prints are inert (the VC encodes no
/// term for them); a marker is a reach target (sea/Interp/ReachTargets.h)
/// at the top of the check it stands for.
bool isReachSiteMarker(mlir::Operation *op);
/// The tag of the reach-site marker of an assert's failure: reached iff an
/// execution reaches the assert with its condition false
/// (sea-split-assert-failures, sea-merge-asserts' landing block).
inline constexpr llvm::StringLiteral kAssertFailMarker = "sea.assert.fail";
/// The tag of the reach-site marker of a cover goal (sea.cover): reached
/// iff an execution reaches the cover with its condition 1
/// (sea-split-covers, sea-vc --reach with kind `covers`).
inline constexpr llvm::StringLiteral kCoverMarker = "sea.cover";
/// A reach-site marker for `of` (an op name or kAssertFailMarker) with
/// reach site `site`, at the builder's insertion point.
mlir::Operation *createReachSiteMarker(mlir::OpBuilder &b, mlir::Location loc,
                                       llvm::StringRef of,
                                       mlir::Attribute site);

} // namespace sea

#define GET_OP_CLASSES
#include "sea/Dialect/Sea/SeaOps.h.inc"

namespace sea {
/// The checks of sea.print.mem that do not depend on its operands: a
/// non-empty tag, an element of whole bytes or a pointer / address, a known
/// format for it. Shared with seaimp.print.mem.
mlir::LogicalResult verifyPrintMemShape(mlir::Operation *op,
                                        llvm::StringRef tag, mlir::Type t,
                                        std::optional<llvm::StringRef> fmt);

/// The data of sea.mem.fill on a memory of type `mem`: a 1-D list of at
/// least one cell of the memory's cell type, whose cells fit the index
/// space. Shared with seaimp.mem.fill.
mlir::LogicalResult verifyMemFillData(mlir::Operation *op, MemType mem,
                                      mlir::DenseIntElementsAttr data);

/// True if `program` uses the abstract memory level (!sea.ptr anywhere):
/// it must be placed (sea-place-static) before concrete tools run it.
bool isAbstract(ProgramOp program);

/// Stable block ids (sea-vc --reach; utils/cover-diff.py level 1): an
/// array of strings on a block's terminator, the pieces of input blocks the
/// block holds, in path order. sea::tagBlockIds (sea/VC/Reach.h) gives
/// every block of the input its position ("<n>") before any pass; a pass
/// that changes the CFG keeps them: a merge of a block into its only
/// predecessor concatenates the two lists; a split keeps the list on the
/// head and gives the tail a derived id ("<last>.s<k>",
/// BlockIdNamer::splitTail); a new block gets a derived id
/// ("<last>.<role><k>"); a fold that ends a block early keeps its list;
/// an erased block's ids are gone. A derived id is made in the same way in
/// two lowerings of one input (the passes are deterministic), which is
/// what matches the blocks.
/// A program without them is the normal lowering: nothing is added.
/// sea-vc --smt2 prints the ids of each block guard (`; sea.block-ids`),
/// from which query-diff builds the Skolem hints of --project-blocks.
inline constexpr llvm::StringLiteral kBlockIdsAttr = "sea.block_ids";
/// The stable name of a loop, on the terminator of its head block (the
/// entry block of a sea.loop body; the head of a CFG loop, which
/// sea-lift-loops makes that entry block): a string `[A-Za-z_][A-Za-z0-9_]*`
/// that sea-summarize-loops uses instead of the head's first block id in
/// the names of generated declarations and in its rule options
/// (docs/design/PureLoops.md, "Loop names"). Given by the producer; no pass
/// makes one. The block's folds keep it as they keep its ids (a merge of
/// its only successor into the block, a fold that ends the block early).
inline constexpr llvm::StringLiteral kLoopNameAttr = "sea.loop_name";
/// The ids of `b` (on its terminator), or null.
mlir::ArrayAttr blockIdsOf(mlir::Block *b);
/// Puts the ids of `from`'s block on `to` (a terminator), if it has any,
/// and its loop name (kLoopNameAttr).
void copyBlockIds(mlir::Block *from, mlir::Operation *to);
/// The ids of a merged block: `a` then `b`, without repeats; null if both
/// are null.
mlir::ArrayAttr concatBlockIds(mlir::ArrayAttr a, mlir::ArrayAttr b);
/// The number of blocks a path from the entry reaches that carry no ids, in
/// a program some block of which carries them (0 otherwise); `first`: the
/// terminator of the first such block.
unsigned countBlocksWithoutIds(ProgramOp program,
                               mlir::Operation **first = nullptr);
/// The CFG blocks of `program`: the blocks of its region and of every
/// sea.loop body, nested ones included, in pre-order: a block, then the body
/// blocks of the sea.loop that ends it, then the next block of its region.
/// Not the summary regions (inv, post) or box bodies: no run enters them as
/// blocks. The order of sea-stamp-block-ids and of the fuzzer's block ids;
/// for a program without sea.loop, the order of its region.
llvm::SmallVector<mlir::Block *> cfgBlocks(ProgramOp program);
/// Each block of cfgBlocks(program) -> its position there (the fuzzer's
/// block ids: coverage file, path hash, --fuzz-serve, --fuzz-reachable).
llvm::DenseMap<mlir::Block *, unsigned> cfgBlockIds(ProgramOp program);

/// Fresh derived block ids within one program: `<base>` if no block has it,
/// else `<base>.<k>`, k the least free one.
class BlockIdNamer {
public:
  explicit BlockIdNamer(ProgramOp program);
  /// An id derived from `parent`'s last id (the piece the new block
  /// leaves from) and `role`: `<last>.<role><k>`; null if `parent` has no
  /// ids (the normal lowering).
  mlir::StringAttr derive(mlir::Block *parent, llvm::StringRef role);
  /// An id named `base` (fresh as above), always.
  mlir::StringAttr fresh(llvm::StringRef base);
  /// A split: `tail`, the part of a block after the split point (it holds
  /// the block's terminator), gets the derived id `<last>.s<k>` (one piece
  /// of the block: a path can reach the head and not the tail); returns
  /// the block's ids, for the head (null if it has none).
  mlir::ArrayAttr splitTail(mlir::Block *tail);
  /// Sets `ids` = [id] on terminator `term`, if `id` is not null.
  static void set(mlir::Operation *term, mlir::StringAttr id);

private:
  mlir::MLIRContext *ctx;
  llvm::StringSet<> used;
};

/// The comparison (icmp / addr.cmp) that `xor c, true` negates, if c has
/// no other use (prints aside) and the xor is not the negation sea-prune-edges
/// makes of a pruned merged assert (read back by prunedAssertCond): the
/// canonicalize pattern of xor replaces it by the inverse comparison
/// (docs/design/FactFolds.md, K8). Null otherwise.
mlir::Operation *negatedSingleUseCompare(XorOp op);

/// `loc` without its NameLoc names (source positions and call sites stay):
/// for an op that computes another value than the one the name names (the
/// negation of a named comparison).
mlir::Location withoutNames(mlir::Location loc);

/// The first sea.call in `root`, or in a macro it calls (transitively),
/// whose callee is a declaration (a sea.func without a body; null if
/// none): sea-inline-calls (call.undefined) and the interpreter
/// (interp.call-undefined) refuse such a program. A declaration marked
/// `sea.uf` (an uninterpreted function) counts as defined:
/// sea-inline-calls keeps its calls, the interpreter takes its values
/// from the run's source.
CallOp findUndefinedCall(mlir::Operation *root);

/// `sea.uf`, a unit attribute on a body-less private sea.func: an
/// uninterpreted function (docs/design/UninterpretedFunctions.md, section
/// 7). Trusted: a deterministic, total, stateless function of its
/// argument bits (assume.uf-function). Each sea.call of it stays a call
/// (sea-inline-calls keeps it) and is an application `fn.<symbol>(args)` in
/// the VC; the module does not define it (sea-link refuses a definition,
/// link.uf-defined, unless override-uf), and sea-run takes its values from
/// its inputs. The verifier (SeaDialect::verifyOperationAttribute):
/// on a sea.func declaration only (uf.body), at least one argument and one
/// result (uf.signature; integers or floats, as every sea.func), its
/// symbol not starting with `sea.` (uf.reserved-name: the names of the
/// built-in functions, fn.sea.fp.exp.<type>) and of letters, digits,
/// `_ . $ -` only (uf.name, isUfSymbol).
inline constexpr llvm::StringLiteral kUfAttrName = "sea.uf";
/// Whether \p name may be the symbol of a sea.uf declaration: non-empty,
/// letters, digits, `_`, `.`, `$` and `-` only, so it goes into key=value
/// output, input rows `fn.<name>@<args>=<v>` and SMT-LIB symbols as is.
inline bool isUfSymbol(llvm::StringRef name) {
  return !name.empty() && llvm::all_of(name, [](char c) {
    return llvm::isAlnum(c) || c == '_' || c == '.' || c == '$' || c == '-';
  });
}
/// `sea.uf_overridden`, a unit attribute sea-link puts on a definition
/// that replaced a sea.uf declaration (--link-override-uf): the function the
/// axioms over that declaration are about, now computed by its body. Not an
/// uninterpreted function (ufCallee is null: inlined, no fn.<f> in the VC);
/// an application for the axioms (sea::ufApplication): sea-run checks them
/// on the body, sea-lower-lemmas proves them as theorems
/// (sea::proveOverriddenAxioms; docs/design/UninterpretedFunctions.md,
/// section 9, "Override").
inline constexpr llvm::StringLiteral kUfOverriddenAttrName =
    "sea.uf_overridden";
/// Whether \p fn is a sea.uf declaration.
bool isUfDecl(FuncOp fn);
/// The callee of \p op if it is a sea.call of a definition that replaced a
/// sea.uf declaration (kUfOverriddenAttrName), else null.
FuncOp ufOverriddenCallee(mlir::Operation *op);
/// The callee of \p op if it is a sea.call of a sea.uf declaration, else
/// null.
FuncOp ufCallee(mlir::Operation *op);
/// The name of the uninterpreted function \p op may apply, without the VC
/// prefix `fn.`: fpMathFnName's for a math op the VC may abstract
/// (isFpMathUf: `sea.fp.exp.<type>`, `sea.fp.sqrt.<type>.<mode>.ulp<n>`),
/// the callee's symbol
/// for a sea.call of a sea.uf declaration, empty otherwise. One name per
/// function: the VC's declaration, the replays' tables and the output.
std::string ufNameOf(mlir::Operation *op);
/// Clones the sea.uf declarations of \p from (a module, or the module of
/// an op in one) into \p to, but those \p to has: a module made for a
/// program (a part, a cut query) has the functions its calls name, as
/// copyFpEnv gives it the environment.
void copyUfDecls(mlir::Operation *from, mlir::ModuleOp to);

} // namespace sea

#endif // SEA_DIALECT_SEA_SEAOPS_H
