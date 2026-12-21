// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- Interpreter.h - concrete interpreter for sea programs ----*- C++ -*-===//
//
// Runs one sea.program on concrete values. Its jobs are golden semantics and
// counterexample replay, so it stays small: values come from Semantics.h, and
// nondet values come from a NondetSource (user inputs or a solver model).
//
// Memory is executed in place (docs/design/Memory.md): one buffer per chain
// of versions. Every memory update must carry `inplace` and consume the
// current version of its buffer; anything else stops the run with an error.
// Loads may read earlier versions (they see the buffer as it is now).
//
// Abstract programs (docs/design/Memory-Step2.md) run too: a pointer is an
// (object, offset) pair, objects are created by allocation ops, and every
// access is checked against its object (null, freed, out of bounds are
// errors). Pointers have no address: ptr.to_int, ptr.from_int of a non-zero
// value, and reading a pointer cell as an integer stop the run.
//
// Loops run with contexts (docs/design/Unroll.md): a site in a loop is
// asked for its value by (site, context), the context being the iteration
// indices of its enclosing WTO components, as sea-unroll names its copies.
//
// Front-end promises are warnings, never stops. A sea.ptr.index whose
// no-wrap promise breaks is poison in LLVM, UB only when it is used: the
// interpreter follows LLVM poison (every value op passes its operands'
// marks on; a store marks the cells it writes, a load picks the marks up,
// memmove copies them, memset and memhavoc clear them) and warns
// (interp.ptr-index-promise) only at an executed access whose address
// carries a mark (docs/design/PtrIndex.md section 6).
//
//===----------------------------------------------------------------------===//

#ifndef SEA_INTERP_INTERPRETER_H
#define SEA_INTERP_INTERPRETER_H

#include "sea/Analysis/Wto.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Support/Output.h"

#include "llvm/ADT/APInt.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringMap.h"

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <string>

namespace sea {

/// The context of a site's execution (docs/design/Unroll.md, "Names"): the
/// iteration indices of its enclosing loops, outermost first. A site op of
/// an unrolled copy carries it (`ctx [3, 0]`); a site in a loop of the
/// program the interpreter runs gets it at run time (Interpreter.cpp,
/// "Contexts"). Empty outside loops.
using SiteCtx = llvm::ArrayRef<int64_t>;

/// Supplies the value of each executed sea.nondet. A site has one value per
/// (site, context) (Unroll.md, "Nondet in a loop and replay").
class NondetSource {
public:
  virtual ~NondetSource();
  /// Returns the value for `op` executed in context `ctx` (of the op's
  /// width) and sets `origin` to a short name of where it came from, or
  /// fails with a message in `error`.
  virtual mlir::FailureOr<llvm::APInt>
  get(NondetOp op, SiteCtx ctx, std::string &origin, std::string &error) = 0;
  /// The nondet bit-vector of a sea.struct.nondet (of op.getBitsWidth()
  /// bits). Sources that only see programs without structs (a VC model)
  /// fail.
  virtual mlir::FailureOr<llvm::APInt>
  get(StructNondetOp op, SiteCtx ctx, std::string &origin, std::string &error);

  /// Returns the value of the cell at `addr` in the memory created by
  /// `siteOp` (a sea.mem.nondet, or the havocked range of a sea.memhavoc)
  /// executed in context `ctx`. For an abstract memory, `object` names the
  /// object and `addr` is the offset in it; for a concrete memory `object`
  /// is empty. Asked at most once per cell and version.
  virtual mlir::FailureOr<llvm::APInt>
  getCell(mlir::Operation *siteOp, SiteCtx ctx, const llvm::APInt &addr,
          llvm::StringRef object, unsigned cellWidth, std::string &origin,
          std::string &error) = 0;

  /// The value of a cell as getCell would give it, for a print
  /// (docs/design/Print.md): never fails and never changes the source (no
  /// random draw, nothing recorded). None if the source has no value for it.
  virtual std::optional<llvm::APInt>
  peekCell(mlir::Operation *siteOp, SiteCtx ctx, const llvm::APInt &addr,
           llvm::StringRef object, unsigned cellWidth, std::string &origin);

  /// The value of an op the VC abstracts as an uninterpreted function
  /// (a math op, isFpMathUf, under sea-vc --fp-math=uf; a sea.call of a
  /// sea.uf declaration; docs/design/UninterpretedFunctions.md, sections 6
  /// and 7)
  /// at operand values \p args, keyed by those values (a model's table): a
  /// value (and \p origin) to take instead of computing the op,
  /// std::nullopt to compute it (the default: every source but a replay of
  /// an abstraction). A sea.uf call has nothing to compute: std::nullopt is
  /// the run's error (interp.uf-value); InputSource gives its input row or
  /// the missing-input policy's value. The interpreter asks once per
  /// function and argument tuple in a run (the run's table) and reuses the
  /// value at every later call.
  virtual mlir::FailureOr<std::optional<llvm::APInt>>
  ufValue(mlir::Operation *op, llvm::ArrayRef<llvm::APInt> args,
          std::string &origin, std::string &error);

  /// The input row (its value text) of the function \p fn at the
  /// arguments \p args (ufArgsKey), if the source has one. Asked for a
  /// function a definition replaced (sea.uf_overridden, --link-override-uf):
  /// the run computes it by its body and compares (RunResult::fnRows). The
  /// default: none.
  virtual std::optional<std::string> ufRow(llvm::StringRef fn,
                                           llvm::StringRef args);
};

struct UfRead;

/// Values given per nondet site, with a policy for sites that have none.
/// A value given for a (site, context) wins over one given for the site,
/// which holds in every context (input syntax `7=v`, `7@[3,0]=v`;
/// docs/reference/fuzzing.md, "Inputs").
class InputSource : public NondetSource {
public:
  enum class Missing { Error, Zero, Random };

  InputSource(Missing missing = Missing::Error, uint64_t seed = 0)
      : missing(missing), rng(seed) {}

  /// Sets the text of the value for `site` in every context: decimal
  /// (optionally negative) or 0x-prefixed hex. It is checked against the
  /// width when it is read.
  void set(uint64_t site, std::string text) {
    inputs[{site, ""}] = std::move(text);
  }
  /// The same for `site` in one context only (`ctx`: ctxText).
  void set(uint64_t site, std::string ctx, std::string text) {
    inputs[{site, std::move(ctx)}] = std::move(text);
  }
  /// Sets the text of the value of cell `addr` of the memory created at
  /// `site` (in context `ctx`, ctxText; empty: in every context). `addr` is
  /// the address in unsigned decimal, or, for an abstract memory,
  /// `<object>+<offset>` with the offset in unsigned decimal.
  void setCell(uint64_t site, std::string addr, std::string text,
               std::string ctx = "") {
    cells[{site, std::move(ctx), std::move(addr)}] = std::move(text);
  }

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

  /// The value of the sea.uf function \p name at the arguments \p args
  /// (ufArgsKey: unsigned decimal bits, comma-separated): the input row
  /// `fn.<name>@<args>=<text>` (docs/reference/fuzzing.md, "Inputs"),
  /// \p text checked against the result's width when the call reads it.
  void setUf(std::string name, std::string args, std::string text) {
    ufRows[{std::move(name), std::move(args)}] = std::move(text);
  }
  std::optional<std::string> ufRow(llvm::StringRef fn,
                                   llvm::StringRef args) override;

  /// sea-vc --fp-math=uf or sea.uf calls: take the value of each abstracted
  /// op (isFpMathUf, a sea.uf call) from \p reads (a replay of a model: its
  /// tables), keyed by the function (sea::ufNameOf) and the argument bits,
  /// so a run of another copy of the
  /// program (sea-vc's abstract program) follows the same function; an
  /// argument \p reads do not have gets 0 (the model's default where it
  /// has no row; the abstract run sees run A's arguments up to any
  /// divergence) (docs/design/UninterpretedFunctions.md, section 6).
  void useUfTable(llvm::ArrayRef<UfRead> reads);
  mlir::FailureOr<std::optional<llvm::APInt>>
  ufValue(mlir::Operation *op, llvm::ArrayRef<llvm::APInt> args,
          std::string &origin, std::string &error) override;

private:
  /// \p floatType: the type of a float nondet (its input is the bits).
  mlir::FailureOr<llvm::APInt> bySite(uint64_t site, SiteCtx ctx,
                                      unsigned width, std::string &origin,
                                      std::string &error,
                                      mlir::Type floatType = {});
  mlir::FailureOr<llvm::APInt> missingValue(unsigned width,
                                            const std::string &what,
                                            std::string &origin,
                                            std::string &error);
  /// the text given for the cell, in `ctx` first, else in every context
  const std::string *cellText(uint64_t site, SiteCtx ctx,
                              const std::string &key) const;

  std::map<std::pair<uint64_t, std::string>, std::string> inputs;
  std::map<std::tuple<uint64_t, std::string, std::string>, std::string> cells;
  Missing missing;
  std::mt19937_64 rng;
  bool ufTable = false;
  std::map<std::pair<std::string, std::string>, llvm::APInt> ufValues;
  /// setUf: (function, ufArgsKey) -> the value's text
  std::map<std::pair<std::string, std::string>, std::string> ufRows;
};

/// The key of a sea.uf call's arguments in the input rows and the run's
/// table: each argument's bits in unsigned decimal, comma-separated
/// (`1,2`).
std::string ufArgsKey(llvm::ArrayRef<llvm::APInt> args);

/// A row `\p row` giving value \p y to bounded math op \p op at argument
/// \p x (FpMath.md, 6.2): fails with \p error (the reference and the
/// distance) when the op's declaration does not allow \p y
/// (checkFpBound), the error interp.fp-bound.
mlir::LogicalResult checkFpMathRow(mlir::Operation *op, const llvm::APInt &x,
                                   const llvm::APInt &y, llvm::StringRef row,
                                   std::string &error);

/// Parses `text` as a value of `width` bits: unsigned in [0, 2^w) or negative
/// in [-2^(w-1), 0). Fails if the text is malformed or does not fit.
mlir::FailureOr<llvm::APInt> parseBitVector(llvm::StringRef text,
                                            unsigned width);

enum class RunStatus {
  Halted,        ///< reached sea.halt
  AssertFailed,  ///< a sea.assert saw 0
  AssumeBlocked, ///< a sea.assume saw 0: the execution is infeasible
  StepLimit,     ///< ran out of steps (the program may loop)
  /// RunOptions::deferMemoryErrors: the run made a memory-safety violation
  /// and then reached sea.halt or a failing sea.assert (a finding: the
  /// violation is on a run no assume blocks; RunResult::reachedAt)
  MemoryError,
  /// a sea.apply whose lemma's requires holds and ensures does not on the
  /// run's values: a counterexample to the lemma (docs/design/Lemmas.md)
  LemmaViolated,
  Error, ///< could not continue (missing input, unknown op)
  // the last value: sea::kRunStatusCount (Fuzz.h) counts them
};

llvm::StringRef stringifyRunStatus(RunStatus status);

/// Why a run stopped with RunStatus::Error, or the kind of a memory-safety
/// violation (RunStatus::MemoryError, a deferred one).
enum class RunErrorKind {
  None,
  // memory safety (isMemorySafetyKind): the program's error
  NullAccess,   ///< an access through the null pointer
  OutOfBounds,  ///< an access out of its object's bounds
  UseAfterFree, ///< an access to a freed object
  DoubleFree,   ///< sea.free of a freed object
  BadFree,      ///< sea.free of a pointer that is not a heap object's start
  // not memory safety: never deferred
  Layout, ///< a word-layout memory accessed off a word, or not matching
  Limit,  ///< the interpreter cannot run it: a length limit, ptr.to_int
          ///< before placement, an unsupported op, a missing input, ...
};

/// `null`, `out-of-bounds`, `use-after-free`, `double-free`, `bad-free`,
/// `layout`, `limit` (`none`).
llvm::StringRef stringifyRunErrorKind(RunErrorKind kind);

/// Null, out-of-bounds, use-after-free, double free, bad free.
bool isMemorySafetyKind(RunErrorKind kind);

/// The value a run read for a sea.nondet or a sea.struct.nondet.
struct NondetRead {
  mlir::Operation *op;
  uint64_t site;
  llvm::StringRef callee;
  llvm::APInt value;
  std::string origin;
  /// the context the site executed in (SiteCtx; empty outside loops)
  llvm::SmallVector<int64_t, 4> ctx = {};
};

/// An execution of an op the VC may abstract as an uninterpreted function
/// (isFpMathUf; NondetSource::ufValue): its operand values, its value and
/// where that came from (`real`: computed; else the source's origin).
/// (sea.fp.exp; a sea.call of a sea.uf declaration, whose value always
/// comes from the source)
struct UfRead {
  mlir::Operation *op;
  llvm::SmallVector<llvm::APInt, 1> args;
  llvm::APInt value;
  std::string origin;
};

/// An input row of a function a definition replaced (sea.uf_overridden)
/// compared with the body's value at the row's arguments, at the first call
/// of the run with them (docs/reference/fuzzing.md, "Inputs").
struct FnRowCheck {
  mlir::Operation *op; // the call
  llvm::SmallVector<llvm::APInt, 1> args;
  llvm::APInt row;  // the input row's value
  llvm::APInt body; // the body's
};

/// The site of a sea.mem.nondet or sea.memhavoc.
uint64_t memSiteOf(mlir::Operation *siteOp);

/// A memory cell the run read from a nondet source (an initial memory or a
/// havocked range).
struct CellRead {
  mlir::Operation *siteOp;
  std::string object; // abstract memories: the object; addr is the offset
  llvm::APInt addr;
  llvm::APInt value;
  std::string origin;
  /// the context the memory's site executed in (SiteCtx)
  llvm::SmallVector<int64_t, 4> ctx = {};
};

/// A file position and the call sites it was inlined at, innermost first
/// (positionsOf).
using SourcePositions = llvm::SmallVector<mlir::FileLineColLoc, 2>;

/// An object of a run: allocated (abstract programs) or placed (a
/// sea.segment). Index 0 is the null object of abstract pointers.
struct ObjectInfo {
  std::string name;  // stack.<site>, heap.<site>, global.<name>, ... (#n)
  std::string kind;  // stack, heap, global, func, null, nondet
  std::string label; // the producer's label, if any
  std::optional<mlir::FileLineColLoc> loc; // the allocation site
  /// the call sites the allocation was inlined at (inlinedAtOf)
  llvm::SmallVector<mlir::FileLineColLoc> inlinedAt;
  std::string locName; // its location's name, if any
  llvm::APInt size;
  std::optional<llvm::APInt> base; // placed objects
  uint64_t align = 1;
  bool alive = true;
};

/// One line of counterexample print output (docs/design/Print.md).
struct PrintRecord {
  enum Kind {
    Line,   ///< `print: <path>.<text>`
    Object, ///< `print.object: <text>` (first reference to an object)
    Scope,  ///< a sea.print.scope (tree output only)
    Note,   ///< `print.note: <text>` (unmatched sea.print.end)
  };
  Kind kind;
  unsigned depth = 0; // scope depth
  std::string path;   // dotted scope tags, empty at top level
  std::string text;
  mlir::Operation *op = nullptr;
  /// Structured form (jsonl output, sea/Support/Output.h): `name` the
  /// left side of a Line (`tag`, `tag.leaf`, `tag[3]`), `jkind` the record
  /// kind when not the default of `kind` (`print.mem`, `print.mem.row`),
  /// `fields` the value's fields (type, value, obj, off, ...).
  std::string name;
  std::string jkind;
  out::Fields fields;
};

struct RunResult {
  RunStatus status = RunStatus::Error;
  /// The op that ended the run (halt, the failing assert/assume, ...).
  mlir::Operation *at = nullptr;
  std::string message;
  llvm::SmallVector<NondetRead> reads;
  llvm::SmallVector<CellRead> cellReads;
  /// The executions of the abstracted math ops and sea.uf calls, in order
  /// (UfRead), with
  /// RunOptions::recordUfReads.
  llvm::SmallVector<UfRead> ufReads;
  /// The rows of overridden functions the run reached (FnRowCheck), one
  /// per function and argument tuple, in order of first reach.
  llvm::SmallVector<FnRowCheck> fnRows;
  /// The FP environment the run computed under (FpEnv::text), set when it
  /// executed an op whose value depends on it (FpEnvDependent;
  /// docs/design/FloatingPoint.md, section 6): the `fp.env:` line.
  std::optional<std::string> fpEnv;
  uint64_t steps = 0;
  /// Where the run failed, in source terms (`assert-at`). For a failing
  /// assert whose condition is computed (not a constant, not a block
  /// argument): the location of the op that computed it, or of its first
  /// false conjunct through a chain of sea.and (the original assert's
  /// condition under sea-merge-asserts). Otherwise (SeaHorn merges all
  /// assertions into one `sea.assert false`, so `at` does not say which
  /// failed): the location of the last executed op before `at` that has a
  /// file location (a branch, or the computation of the condition); source
  /// locations win over named locations, which win over bare positions in
  /// the .mlir file (ops the input left unlocated); print ops and the
  /// branches sea-merge-asserts made of an assert do not count.
  std::optional<mlir::Location> failLoc;
  /// File locations of the most recent executed branches (sea.br /
  /// sea.cond_br), distinct, most recent first (at most kBranchPathLength;
  /// source locations only if there are any). Each is positionsOf the
  /// branch's location: its position, then the call sites it was inlined
  /// at.
  llvm::SmallVector<SourcePositions> branchPath;
  /// The location of the assert that failed: the original assert's (its
  /// whole location, a name-only one included), when the run reached `at`
  /// through a branch sea-merge-asserts put in its place
  /// (kMergedAssertLocName), else `at`'s own. Set for AssertFailed.
  std::optional<mlir::Location> assertLoc;
  /// The loop context the failing assert ran in (the interpreter's run
  /// context: CFG loop iterations of the program's WTO and `sea.loop`
  /// iterations, outermost first; empty outside loops); for an unrolled
  /// copy, the context sea-unroll recorded on it (kAssertCtxAttr). Set
  /// with assertLoc.
  llvm::SmallVector<int64_t, 4> assertCtx;
  /// The op that stands for that assert: the branch sea-merge-asserts put
  /// in its place (the one assertLoc comes from), else the failing
  /// sea.assert. It carries the assert's id (kAssertIdAttr), if any. Set
  /// with assertLoc (a MemoryError that reached a failing assert too).
  mlir::Operation *assertOp = nullptr;
  static constexpr unsigned kBranchPathLength = 5;
  /// The sea.cover ops the run reached with their condition 1, in the
  /// order of their first such hit, and how often each (a cover changes
  /// nothing: the run goes on whatever its condition).
  llvm::SmallVector<std::pair<mlir::Operation *, uint64_t>> covers;
  /// The output of the print ops the run executed (RunOptions::prints),
  /// and the number of records dropped past RunOptions::printLimit.
  std::vector<PrintRecord> prints;
  uint64_t printsTruncated = 0;
  /// The objects of the run (index 0: the abstract null object).
  std::vector<ObjectInfo> objects;
  /// The kind of the error (status Error; RunErrorKind::Limit unless the
  /// interpreter named another) or of the violation (status MemoryError).
  RunErrorKind errorKind = RunErrorKind::None;
  /// RunOptions::deferMemoryErrors: the memory-safety violations the run
  /// went past, and the first one (op, kind, message). A run with any
  /// ends as MemoryError if it reaches sea.halt or a failing sea.assert
  /// (at = the violation's op), else keeps its status (assume-blocked:
  /// infeasible, not a finding; step-limit, error: not classified).
  uint64_t deferredCount = 0;
  mlir::Operation *deferredAt = nullptr;
  RunErrorKind deferredKind = RunErrorKind::None;
  std::string deferredMessage;
  /// MemoryError: the op that made the violation reachable (the sea.halt or
  /// the failing sea.assert), and which of the two it was. A failing
  /// assert's location is assertLoc, as for AssertFailed.
  mlir::Operation *reachedAt = nullptr;
  RunStatus reachedStatus = RunStatus::Halted;
  /// The sea.load ops that read an earlier memory version (warning
  /// interp.load-earlier-version), each once, in the order first executed:
  /// the in-place interpreter read the current contents, right only if the
  /// cell was not clobbered since (Mem-SSA's no-clobber claim, Memory.md).
  llvm::SmallVector<mlir::Operation *> earlierVersionLoads;
  /// The same for the sea.memmove ops of nonzero length whose source is an
  /// earlier version (warning interp.memmove-earlier-version): the run
  /// copied the current contents, right only if the source range was not
  /// clobbered since.
  llvm::SmallVector<mlir::Operation *> earlierVersionMemmoves;
  /// The same for the sea.mem.is_modified ops of an earlier version
  /// (warning interp.is-modified-earlier-version): the run read the current
  /// modification set, right only if no tracked update wrote the object
  /// since.
  llvm::SmallVector<mlir::Operation *> earlierVersionIsModified;
  /// Steps that rested on addr0-is-null (RunOptions::addr0IsNull).
  uint64_t addr0IsNullUses = 0;
  /// The memhavocs of null the run executed as no-ops
  /// (RunOptions::memhavocNullNoop).
  uint64_t memhavocNullNoopUses = 0;
  /// The sea.fp ops the run executed with a NaN result, whose bits are the
  /// environment's (`nan = canonical`; the named assumption fp-nan-bits,
  /// docs/design/FloatingPoint.md, 7.3).
  uint64_t fpNanBitsUses = 0;
  /// The sea.fp.to_si / to_ui without `saturating` the run executed on a
  /// NaN or a value out of range, which saturated (`fp_to_int = saturate`;
  /// the named assumption fp-to-int-in-range; warning
  /// interp.fp-to-int-saturated).
  uint64_t fpToIntInRangeUses = 0;
  /// Accesses of pointer-indexed shadow memories (sea.mem.const ... shadow)
  /// with a cell outside its object (null, freed, out of bounds): not
  /// errors (docs/design/ShadowMemories.md), counted (sea-run prints
  /// `interp.shadow-outside: <n>` when it is not 0).
  uint64_t shadowOutside = 0;
  /// The first sea.box.all of the run whose value was 0, and the first index
  /// (one value per dimension, row-major order) where its body yielded 0
  /// (docs/design/BoxAll.md).
  struct BoxAllFalse {
    mlir::Operation *op = nullptr;
    llvm::SmallVector<llvm::APInt, 2> index;
  };
  std::optional<BoxAllFalse> boxAllFalse;
  /// Broken sea.ptr.index promises at the accesses the run executed (each
  /// a warning interp.ptr-index-promise; docs/design/PtrIndex.md section
  /// 6): how many (an access counts each mark its address carries), and of
  /// the first such access: the GEP, which promise it broke, whether the
  /// pointer went through memory, and the access.
  uint64_t ptrIndexBroken = 0;
  mlir::Operation *ptrIndexBrokenAt = nullptr;
  std::string ptrIndexBrokenWhat;
  bool ptrIndexBrokenViaMemory = false;
  mlir::Operation *ptrIndexBrokenAccess = nullptr;
};

/// The file location in `loc` (directly, or inside a name / fused /
/// call-site location), if any; of an inlined op's callsite(<callee> at
/// <caller>), the innermost position (the callee's).
std::optional<mlir::FileLineColLoc> fileLocOf(mlir::Location loc);

/// The file positions of `loc`: fileLocOf, then the call sites it was
/// inlined at (a CallSiteLoc's callers, innermost first, outermost last;
/// nested either way: callsite(a at callsite(b at c)) and
/// callsite(callsite(a at b) at c) both give a, b, c). Looks through names
/// and fused locations (their first located element; a fused location's
/// metadata, such as the exporter's `llvm @f %bb #i` link, is never a
/// position). Empty without a file location.
SourcePositions positionsOf(mlir::Location loc);

/// The call sites of `loc` (positionsOf without its first element).
llvm::SmallVector<mlir::FileLineColLoc> inlinedAtOf(mlir::Location loc);

/// The location of the op that ended `result`'s run, as the `at:` line
/// shows it: for a failing assert the original assert's
/// (RunResult::assertLoc), else `at`'s own; none without `at`.
std::optional<mlir::Location> stopLocOf(const RunResult &result);

/// MemoryError: the location of the op that made the violation reachable
/// (a failing assert: RunResult::assertLoc), else none.
std::optional<mlir::Location> reachedLocOf(const RunResult &result);

/// The condition P of a merged assert whose cond_br sea-prune-edges made
/// `sea.assume (xor P, 1); sea.br ^land` (its continuation was dead), from
/// that marked br: the op right before it, prints aside, is that assume.
/// Only this shape (PruneEdges.cpp); else null.
mlir::Value prunedAssertCond(mlir::Operation &br);

/// The name of a NameLoc at the top of `loc` (directly, or one of a fused
/// location's; the marker sea-merge-asserts puts on branches is looked
/// through): `claim.x` of loc("claim.x"), also of loc("claim.x"("a.py":3:1)).
std::optional<std::string> locNameOf(mlir::Location loc);

/// A location as report lines show it: `<file>:<line>:<col>` (fileLocOf;
/// `-` when there is none), then ` inlined-at=<file:line:col>[,...]` when
/// it was inlined (inlinedAtOf, outermost last), then ` <nameKey>=<name>`
/// when it has a name (locNameOf). Empty when it has neither.
std::string formatLoc(mlir::Location loc, llvm::StringRef nameKey = "name");

/// The jsonl form of formatLoc: field `key` the position, `<key>_inlined`
/// the call sites (an array of strings), `<key>_name` the name, each only
/// if present.
void addLocFields(out::Record &rec, llvm::StringRef key, mlir::Location loc);

/// Prints `<file>:<line>:<col>`.
void printFileLoc(llvm::raw_ostream &os, mlir::FileLineColLoc loc);

/// `<file>:<line>:<col>`.
std::string fileLocText(mlir::FileLineColLoc loc);

/// Prints ` inlined-at=<file:line:col>[,<file:line:col>...]`; nothing for
/// no call sites.
void printInlinedAt(llvm::raw_ostream &os,
                    llvm::ArrayRef<mlir::FileLineColLoc> callSites);

/// Prints a non-empty positionsOf: the position, then printInlinedAt of
/// the rest.
void printPositions(llvm::raw_ostream &os,
                    llvm::ArrayRef<mlir::FileLineColLoc> positions);

/// The jsonl array of call sites (`<key>_inlined`): their fileLocText.
std::string jsonCallSites(llvm::ArrayRef<mlir::FileLineColLoc> callSites);

/// The jsonl fields of RunResult::branchPath (none when empty): `path`,
/// the positions (strings); `path_inlined`, only when some entry was
/// inlined, parallel to `path`: each entry's call sites (an array, empty
/// for one not inlined).
void addPathFields(out::Record &rec,
                   llvm::ArrayRef<SourcePositions> branchPath);

/// Prints the assert-failed location lines of `result` (a run that ended
/// at a failing sea.assert), each `<prefix><key>: <value>`:
///   <prefix>assert-op: <file>:<line>:<col> [inlined-at=..] [name=<name>]
///                                               (RunResult::assertLoc)
///   <prefix>assert-ctx: [i,j]                    (RunResult::assertCtx;
///                                   only when not empty)
///   <prefix>assert-path: <loc> <- <loc> ...      (recent branches; each
///                                   <file:line:col>[ inlined-at=..])
/// Nothing for a missing location.
/// The index of RunResult::boxAllFalse as text, `(k1[, k2])` (empty: none).
std::string boxAllFalseText(const RunResult &result);

void printAssertContext(llvm::raw_ostream &os, llvm::StringRef prefix,
                        const RunResult &result);

/// Facts of a program each run needs before it starts (one walk of the
/// program). A caller that runs one program many times (sea-run --fuzz)
/// computes them once and passes them in RunOptions::facts.
class FuzzTrace;

struct ProgramFacts {
  bool hasSegments = false;   ///< a placed program: track provenance
  bool hasWeakPrints = false; ///< print ops that name values
  /// The WTO of the program's CFG when it has a loop and is reducible
  /// (null otherwise: an irreducible program is run without contexts): a
  /// run tracks the context of each site in a loop by it (Interpreter.cpp,
  /// "Contexts").
  std::shared_ptr<const Wto> wto;
};
ProgramFacts programFactsOf(ProgramOp program);

struct RunOptions {
  uint64_t maxSteps = 1'000'000;
  /// programFactsOf(the program), if the caller has it (else each run
  /// walks the program).
  std::optional<ProgramFacts> facts;
  /// Largest memset / memmove length (in cells) the interpreter executes.
  uint64_t maxMemOpCells = 1 << 20;
  /// Most distinct sets of broken ptr.index promises a run builds (marks
  /// on values and memory cells, at most 65535: 16-bit ids); past it the
  /// run stops with a Limit error.
  uint64_t maxPoisonSets = 65535;
  /// Called with each value the run computes: op results and block arguments
  /// (bound on entry to their block). Memory versions are not reported.
  std::function<void(mlir::Value, const llvm::APInt &)> onValue;
  /// Called with each op the run is about to execute (after its operands,
  /// before its effect; a branch before its block arguments are bound),
  /// with the run's current value of an integer / address SSA value (none
  /// if it has none). Monitors of the replay (the A-PTRINT check of
  /// sea-vc --ptr-companion=check) observe the run through it.
  std::function<void(
      mlir::Operation &,
      llvm::function_ref<std::optional<llvm::APInt>(mlir::Value)>)>
      onOp;
  /// Execute print ops (else they are skipped).
  bool prints = true;
  /// Warn interp.load-earlier-version at each load of an earlier memory
  /// version (a Mem-SSA no-clobber claim), interp.memmove-earlier-version
  /// at each memmove whose source is one, interp.is-modified-earlier-version
  /// at each is_modified of one. Off when replay validation checks every
  /// value (sea-vc): a broken claim is then a mismatch (replay:
  /// no-clobber-violated), and the ops are counted instead (RunResult).
  bool warnEarlierVersion = true;
  /// At most this many print / object / note records (0: no limit).
  uint64_t printLimit = 1000;
  /// Called with each pointer (!sea.ptr) and address (!sea.addr) value the
  /// run computes, once its provenance is known: `bits` is the address
  /// (null for an abstract pointer), `token` its rendering (`&heap.3[8]`).
  std::function<void(mlir::Value, const llvm::APInt *bits,
                     const std::string &token)>
      onPointer;
  /// Coverage feedback (sea-run --fuzz): called on entry to each block,
  /// with the block the run came from (null for the entry block). Unset,
  /// it costs one test per block entered.
  std::function<void(mlir::Block *from, mlir::Block *to)> onBlock;
  /// Called after each sea.assume whose condition held (unset: one test
  /// per assume).
  std::function<void(AssumeOp)> onAssume;
  /// Called with each sea.icmp and sea.addr.cmp the run evaluates, its
  /// predicate and operand values, before its result is defined (sea-run
  /// --fuzz-cmp: comparison coverage). Unset, it costs one test per pure
  /// op.
  std::function<void(mlir::Operation &, ICmpPredicate, const llvm::APInt &,
                     const llvm::APInt &)>
      onCmp;
  /// Fuzz guidance (sea-run --fuzz, --fuzz-serve; docs/design/
  /// FuzzGuidance.md, section 4): the run records its block entries,
  /// passed assumes and comparisons into this trace, with the ids of the
  /// FuzzMap it was allocated for (FuzzTrace::map, of this program). The
  /// caller resets it before the run. Unset, it costs one test per block
  /// entered, per assume passed and per pure op.
  FuzzTrace *fuzzTrace = nullptr;
  /// Defer memory-safety violations (sea-run --defer-memory-errors): record
  /// the first (and count them) and go on, so a later assume can show the
  /// run infeasible. A load past a violation reads 0 (a pointer: null); a
  /// store, memset, memmove, memhavoc or free with a violation does nothing.
  /// Classification: RunResult::deferredCount. Layout errors and limits
  /// still stop the run.
  bool deferMemoryErrors = false;
  /// The named assumption addr0-is-null (on by default; sea-run / sea-vc
  /// --addr0-is-null=false: off): address 0 is the null pointer. Almost
  /// always true; false in some embedded and kernel environments. Under it
  /// an abstract program recovers null where only bytes or an address are
  /// known: all-zero integer bytes loaded as a pointer are null, a null
  /// pointer's bytes loaded as an integer are 0, ptr.to_int of null is 0.
  /// Each such step counts (RunResult::addr0IsNullUses). Off: they stop
  /// the run, as without it.
  bool addr0IsNull = true;
  /// sea.memhavoc of the null pointer (offset 0) in an abstract program:
  /// a no-op (default; sea-run / sea-vc --memhavoc-null=noop) or a
  /// memory-safety error, as any access through null (=error). An open
  /// semantics decision, kept visible: each such memhavoc counts
  /// (RunResult::memhavocNullNoopUses) and warns interp.memhavoc-null-noop
  /// once. null + k (k != 0) and a non-null range outside its object stay
  /// errors; a placed program havocs address 0 as the VC does.
  bool memhavocNullNoop = true;
  /// Record each execution of a math op the VC abstracts (isFpMathUf) and
  /// of a sea.uf call in RunResult::ufReads (sea-vc --fp-math=uf or sea.uf
  /// calls, the replay with the model's tables). Off: nothing kept.
  bool recordUfReads = false;
};

//===- Counterexample printing (docs/design/Print.md) ---------------------===//

/// Renders an integer in a print format (auto, u, s, x, b, c, bits), with
/// its MLIR type suffix: `5 : ui32`, `-1 : si32`, `0xff : i8`.
std::string formatPrintInt(const llvm::APInt &v, llvm::StringRef fmt);

/// Renders the bits of a float of type `t` (f64, f32, f16, bf16): its value
/// and its bits, `1.5 : f32 (0x3fc00000)`, `nan : f32 (0x7fc00001)`
/// (docs/design/FloatingPoint.md, 5.1).
std::string formatPrintFloat(mlir::Type t, const llvm::APInt &bits);
/// Its jsonl fields: type, fmt (auto), value (the rendering, a string),
/// bits (hex).
out::Fields printFloatFields(mlir::Type t, const llvm::APInt &bits);

/// The pointer token of offset `off` in `o`: `&heap.3[8]`, `&stack.5[16]
/// end`, `&stack.5[-4] oob`, `null`, `&null[8]`, `&func.foo`, `... freed`.
std::string pointerToken(const ObjectInfo &o, const llvm::APInt &off);

/// An address without provenance: `0x1000`, plus `~heap.3[8]` when it
/// falls inside a placed object (a hint, not provenance); 0 is `null`.
std::string addressToken(llvm::ArrayRef<ObjectInfo> objects,
                         const llvm::APInt &addr);

/// The object a byte address lies in, as `&heap.3[8]` (empty if none):
/// placed objects only. For memory locations (a cell's address), not
/// pointer values.
std::string locateAddress(llvm::ArrayRef<ObjectInfo> objects,
                          const llvm::APInt &addr);
/// The jsonl fields of locateAddress: obj (the object id) and off (the
/// byte offset); empty if none.
out::Fields locateAddressFields(llvm::ArrayRef<ObjectInfo> objects,
                                const llvm::APInt &addr);

/// The `print.object:` text of an object.
std::string formatObject(const ObjectInfo &o);
/// The structured fields of an object (jsonl `print.object` record).
out::Fields objectFields(const ObjectInfo &o);
/// The fields of an integer printed in format `fmt`: type, fmt, value.
out::Fields printIntFields(const llvm::APInt &v, llvm::StringRef fmt);
/// The fields of pointer token pointerToken(o, off): obj, off, state.
out::Fields pointerFields(const ObjectInfo &o, const llvm::APInt &off);

/// One byte of a hex dump: its value, or none (unreadable: `??`);
/// `dflt`: the model leaves it unconstrained (`..`).
struct DumpByte {
  std::optional<uint8_t> value;
  bool dflt = false;
};

/// SeaHorn's HexDump layout (lib/seahorn/Smt/HexDump.cc, LLVM
/// format_bytes_with_ascii), on concrete bytes: rows of 16 bytes
/// `+<off>: xx xx .. |ascii|`, a lone `*` for a run of rows equal to the
/// one before (hexdump(1) squeeze; the last row is always shown).
llvm::SmallVector<std::string> hexDumpRows(llvm::ArrayRef<DumpByte> bytes);

enum class PrintMode { Lines, Tree, Off };

/// Prints the records of a run, one `key: value` line each: `print:`,
/// `print.object:`, `print.note:`, then `print.truncated: <n>` if any were
/// dropped. Tree: the same lines, indented by scope, with a line per scope.
/// `locs`: append `at=<file>:<line>:<col>` of the print op. jsonl: one
/// record per line (kinds print, print.scope, print.mem, print.mem.row,
/// print.object, print.note, print.truncated).
void printPrintRecords(out::Emitter &out, const RunResult &result,
                       PrintMode mode, bool locs);

/// `<fn>(<a>,...)=<v>` for the application \p u read, with \p value as its
/// result; a float argument or result shows as a float (as a print does),
/// an integer as unsigned decimal. \p hasFloat (optional) is set when any
/// of them is a float.
std::string ufCallText(const UfRead &u, llvm::StringRef fn,
                       const llvm::APInt &value, bool *hasFloat = nullptr);
/// \p value as a result of \p u's op: a float as a float, else unsigned
/// decimal.
std::string ufValueText(const UfRead &u, const llvm::APInt &value);

/// The values of sea.uf functions in \p reads (RunResult::ufReads; the
/// reads of other ops are skipped), one record per function and argument
/// tuple in the order of first use: `fnval: fn=<name> arg=<a>[,<b>...]
/// value=<v> origin=<o> [floats=<f>(<x>,...)=<y>]` (bits in unsigned
/// decimal; `floats` when an argument or the result is a float: the same
/// with the float components as values, as a print shows them). An input
/// file takes the lines back (`fn.<name>@<arg>=<value>`), so a run
/// replays. \p names (optional): the functions, comma-separated, in the
/// order of first use. \p calls: the sea.uf calls; \p math: the bounded
/// math ops whose value is not the reference (FpMath.md, 6.2; a row of
/// the op's function, `fn=sea.fp.<op>.<type>.<mode>.ulp<n>`).
std::vector<out::Record> fnvalRecords(llvm::ArrayRef<UfRead> reads,
                                      std::string *names = nullptr,
                                      bool calls = true, bool math = false);

RunResult interpret(ProgramOp program, NondetSource &nondets,
                    const RunOptions &options = {});

/// Did the run stop at a memory-safety error (status Error, or a deferred
/// violation that was reached: MemoryError): an access out of its object's
/// bounds, through the null pointer, or to a freed object, a double free, a
/// free of a pointer that is not a heap object's start (abstract programs
/// only: a placed program has no objects to check against)?
bool isMemorySafetyError(const RunResult &result);

/// Did the run stop (status Error) at an access outside every object: null,
/// out of bounds, or to a freed object (the accesses A-INB rules out; not a
/// bad free)?
bool isOutOfObjectAccess(const RunResult &result);

} // namespace sea

#endif // SEA_INTERP_INTERPRETER_H
