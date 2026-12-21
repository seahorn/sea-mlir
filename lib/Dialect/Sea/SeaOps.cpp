// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- SeaOps.cpp - sea dialect operations ----------------------*- C++ -*-===//

#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Dialect/Sea/BlockOrder.h"
#include "sea/Dialect/Sea/FpOps.h"
#include "sea/Dialect/Sea/Semantics.h"
#include "sea/Dialect/Sea/Uf.h"
#include "sea/Support/Diag.h"
#include "sea/Support/Log.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/Matchers.h"
#include "mlir/IR/OpImplementation.h"
#include "mlir/IR/PatternMatch.h"
#include "mlir/Interfaces/FunctionImplementation.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallPtrSet.h"

using namespace mlir;
using namespace sea;

#include "sea/Dialect/Sea/SeaEnums.cpp.inc"

#include "sea/Dialect/Sea/SeaInterfaces.cpp.inc"

// custom<LoopSummary> of sea.loop (defined with the loop ops below)
static ParseResult
parseLoopSummary(OpAsmParser &parser, Region &inv,
                 SmallVectorImpl<std::unique_ptr<Region>> &posts,
                 ArrayRef<Block *> exits);
static void printLoopSummary(OpAsmPrinter &p, Operation *op, Region &inv,
                             MutableArrayRef<Region> posts,
                             SuccessorRange exits);

// custom<LemmaRegions> of sea.lemma: `[requires {..}] [when {..}] [body
// {..}] ensures {..}` (docs/design/Lemmas.md). An absent requires is the
// constant true: the parser builds that region (its block takes ensures'
// arguments), and the printer leaves out a requires that is exactly it, so
// the op always has a requires region. An absent `when` is the empty guard
// region (true), never written empty.
static ParseResult parseLemmaRegions(OpAsmParser &parser, Region &pre,
                                     Region &guard, Region &body, Region &post);
static void printLemmaRegions(OpAsmPrinter &p, Operation *op, Region &pre,
                              Region &guard, Region &body, Region &post);

#define GET_OP_CLASSES
#include "sea/Dialect/Sea/SeaOps.cpp.inc"

static ParseResult parseLemmaRegions(OpAsmParser &parser, Region &pre,
                                     Region &guard, Region &body,
                                     Region &post) {
  const bool hasPre = succeeded(parser.parseOptionalKeyword("requires"));
  if (hasPre && parser.parseRegion(pre))
    return failure();
  if (succeeded(parser.parseOptionalKeyword("when"))) {
    SMLoc at = parser.getCurrentLocation();
    if (parser.parseRegion(guard))
      return failure();
    if (guard.empty())
      return parser.emitError(at, "an empty `when` region: write the guard's "
                                  "block, or leave `when` out (lemma.region)");
  }
  if (succeeded(parser.parseOptionalKeyword("body")) &&
      parser.parseRegion(body))
    return failure();
  SMLoc at = parser.getCurrentLocation();
  if (parser.parseKeyword("ensures") || parser.parseRegion(post))
    return failure();
  if (hasPre)
    return success();
  if (post.empty())
    return parser.emitError(at, "an empty `ensures` region: a lemma's "
                                "arguments are its regions' block arguments "
                                "(lemma.region)");
  // requires left out: the constant true over the lemma's arguments
  Block &e = post.front();
  Location loc = parser.getEncodedSourceLoc(at);
  OpBuilder b(parser.getContext());
  SmallVector<Location> locs;
  for (BlockArgument a : e.getArguments())
    locs.push_back(a.getLoc());
  b.createBlock(&pre, {}, e.getArgumentTypes(), locs);
  Type i1 = b.getI1Type();
  Value one = ConstOp::create(b, loc, i1, IntegerAttr::get(i1, 1));
  YieldOp::create(b, loc, one);
  return success();
}

/// \p r is one block `%c = sea.const 1 : i1; sea.yield %c` (what the
/// parser builds for a requires left out).
static bool isTrueFormula(Region &r) {
  if (!r.hasOneBlock() || !llvm::hasNItems(r.front(), 2))
    return false;
  auto c = dyn_cast<ConstOp>(r.front().front());
  auto y = dyn_cast<YieldOp>(r.front().getTerminator());
  return c && y && y.getValue() == c.getResult() &&
         matchPattern(c.getResult(), m_One()) &&
         c->getDiscardableAttrDictionary().empty();
}

static void printLemmaRegions(OpAsmPrinter &p, Operation *, Region &pre,
                              Region &guard, Region &body, Region &post) {
  // the format prints a space before the directive
  StringRef sep = "";
  auto region = [&](StringRef kw, Region &r) {
    p << sep << kw << ' ';
    p.printRegion(r, /*printEntryBlockArgs=*/true);
    sep = " ";
  };
  if (!isTrueFormula(pre))
    region("requires", pre);
  if (!guard.empty())
    region("when", guard);
  if (!body.empty())
    region("body", body);
  region("ensures", post);
}

//===----------------------------------------------------------------------===//
// Site contexts (docs/design/Unroll.md, "Names")
//===----------------------------------------------------------------------===//

LogicalResult sea::verifySiteContext(Operation *op, ArrayAttr ctx) {
  if (!ctx)
    return success();
  if (ctx.empty())
    return op->emitOpError("context must not be empty (the empty context is "
                           "written by leaving out `ctx`)");
  for (Attribute e : ctx) {
    auto i = dyn_cast<IntegerAttr>(e);
    if (!i || !i.getType().isSignlessInteger(64) ||
        (i.getInt() < 0 && i.getInt() != kSummaryCtxEntry))
      return op->emitOpError("context entries must be non-negative i64 "
                             "iteration indices or the summary entry `*`, "
                             "got ")
             << e;
  }
  return success();
}

ParseResult sea::parseSiteContext(OpAsmParser &parser, ArrayAttr &ctx) {
  if (failed(parser.parseOptionalKeyword("ctx")))
    return success();
  SmallVector<Attribute> entries;
  Builder b(parser.getContext());
  if (parser.parseCommaSeparatedList(
          OpAsmParser::Delimiter::Square, [&]() -> ParseResult {
            if (succeeded(parser.parseOptionalStar())) {
              entries.push_back(b.getI64IntegerAttr(kSummaryCtxEntry));
              return success();
            }
            int64_t v;
            SMLoc at = parser.getCurrentLocation();
            if (parser.parseInteger(v))
              return failure();
            if (v < 0)
              return parser.emitError(at, "context entries must be "
                                          "non-negative iteration indices "
                                          "or `*`");
            entries.push_back(b.getI64IntegerAttr(v));
            return success();
          }))
    return failure();
  ctx = b.getArrayAttr(entries);
  return success();
}

void sea::printSiteContext(OpAsmPrinter &printer, Operation *, ArrayAttr ctx) {
  if (!ctx || ctx.empty())
    return;
  printer << " ctx [";
  llvm::interleaveComma(ctx, printer, [&](Attribute e) {
    int64_t v = cast<IntegerAttr>(e).getInt();
    if (v == kSummaryCtxEntry)
      printer << "*";
    else
      printer << v;
  });
  printer << "]";
}

std::string sea::siteKey(uint64_t site, ArrayAttr ctx) {
  return siteKey(site, ArrayRef<int64_t>(ctxEntries(ctx)));
}

std::string sea::siteKey(uint64_t site, ArrayRef<int64_t> ctx) {
  std::string key = std::to_string(site);
  for (int64_t e : ctx)
    key += e == kSummaryCtxEntry ? std::string(".s") : "." + std::to_string(e);
  return key;
}

SmallVector<int64_t, 4> sea::ctxEntries(ArrayAttr ctx) {
  SmallVector<int64_t, 4> es;
  if (ctx)
    for (Attribute e : ctx)
      es.push_back(cast<IntegerAttr>(e).getInt());
  return es;
}

std::string sea::ctxText(ArrayRef<int64_t> ctx) {
  std::string s = "[";
  for (auto [i, e] : llvm::enumerate(ctx))
    s += (i ? "," : "") +
         (e == kSummaryCtxEntry ? std::string("*") : std::to_string(e));
  return s + "]";
}

LogicalResult sea::parseCtxText(StringRef text, SmallVectorImpl<int64_t> &ctx) {
  ctx.clear();
  if (!text.consume_front("[") || !text.consume_back("]"))
    return failure();
  if (text.trim().empty())
    return success();
  SmallVector<StringRef> parts;
  text.split(parts, ',');
  for (StringRef p : parts) {
    int64_t v;
    if (p.trim() == "*") {
      ctx.push_back(kSummaryCtxEntry);
      continue;
    }
    if (p.trim().getAsInteger(10, v) || v < 0)
      return failure();
    ctx.push_back(v);
  }
  return success();
}

std::string sea::siteKey(NondetSiteOpInterface op) {
  std::optional<uint64_t> s = op.getSite();
  assert(s && "siteKey of an op without a site");
  return siteKey(*s, op.getCtxAttr());
}

Operation *sea::findSiteWithContext(Operation *program) {
  Operation *found = nullptr;
  program->walk([&](NondetSiteOpInterface op) {
    if (!op.getCtxAttr())
      return WalkResult::advance();
    found = op;
    return WalkResult::interrupt();
  });
  return found;
}

//===----------------------------------------------------------------------===//
// ProgramOp
//===----------------------------------------------------------------------===//

LogicalResult ProgramOp::verifyRegions() {
  Region &body = getBody();
  if (body.empty())
    return emitOpError("must have at least one block");
  if (body.front().getNumArguments() != 0)
    return emitOpError("entry block must have no arguments");

  // Nondet sites name the program's inputs (scalars, initial memories,
  // havocked ranges, objects; the variables of dialects lowered to sea);
  // (site, context) must be unique (unrolled copies share a site).
  if (failed(verifyUniqueSites(body)))
    return failure();

  // All uses of a global denote one object: size and alignment must agree
  // (sea.global and the global forms of dialects lowered to sea).
  llvm::DenseMap<StringAttr, GlobalObjectOpInterface> globals;
  WalkResult res = body.walk([&](GlobalObjectOpInterface g) {
    auto [it, inserted] = globals.try_emplace(g.getNameAttr().getAttr(), g);
    if (inserted || (it->second.getSize() == g.getSize() &&
                     it->second.getAlign() == g.getAlign()))
      return WalkResult::advance();
    InFlightDiagnostic diag =
        g->emitOpError("size or alignment differs from another use of ")
        << g.getNameAttr();
    diag.attachNote(it->second->getLoc()) << "other use here";
    return WalkResult::interrupt();
  });
  return failure(res.wasInterrupted());
}

LogicalResult sea::verifyUniqueSites(Region &body) {
  llvm::DenseMap<std::pair<uint64_t, Attribute>, Operation *> sites;
  WalkResult res = body.walk([&](NondetSiteOpInterface op) {
    std::optional<uint64_t> s = op.getSite();
    if (!s)
      return WalkResult::advance();
    uint64_t site = *s;
    ArrayAttr ctx = op.getCtxAttr();
    auto [it, inserted] = sites.try_emplace({site, ctx}, op);
    if (inserted)
      return WalkResult::advance();
    InFlightDiagnostic diag = op->emitOpError("duplicate nondet site ") << site;
    if (ctx) {
      diag << " ctx [";
      llvm::interleaveComma(ctxEntries(ctx), diag, [&](int64_t e) {
        if (e == kSummaryCtxEntry)
          diag << "*";
        else
          diag << e;
      });
      diag << "]";
    }
    diag.attachNote(it->second->getLoc()) << "previous use here";
    return WalkResult::interrupt();
  });
  return failure(res.wasInterrupted());
}

//===----------------------------------------------------------------------===//
// Branches
//===----------------------------------------------------------------------===//

SuccessorOperands BrOp::getSuccessorOperands(unsigned index) {
  assert(index == 0 && "invalid successor index");
  return SuccessorOperands(getDestOperandsMutable());
}

SuccessorOperands CondBrOp::getSuccessorOperands(unsigned index) {
  assert(index < getNumSuccessors() && "invalid successor index");
  return SuccessorOperands(index == 0 ? getTrueDestOperandsMutable()
                                      : getFalseDestOperandsMutable());
}

Block *CondBrOp::getSuccessorForOperands(ArrayRef<Attribute> operands) {
  if (auto condition = dyn_cast_or_null<IntegerAttr>(operands.front()))
    return condition.getValue().isOne() ? getTrueDest() : getFalseDest();
  return nullptr;
}

static void noteFold(StringRef kind, Location loc);
static bool inDeadBlock(Operation *op);
static uint64_t accessUnits(MemType mt, Type t);
static bool mayBeClobberedBefore(Value mem, Operation *read, Value addr,
                                 uint64_t units);

namespace {
// The constant and identical-successor cases of upstream cf.cond_br.
struct SimplifyCondBr : OpRewritePattern<CondBrOp> {
  using OpRewritePattern::OpRewritePattern;

  LogicalResult matchAndRewrite(CondBrOp op,
                                PatternRewriter &rewriter) const override {
    // the block stays: its ids (kBlockIdsAttr) and the branch's other
    // marks (the assert id of a merged assert's branch, which a replay
    // reports) go to the new branch
    auto n = dyn_cast<NameLoc>(op.getLoc());
    const bool merged = n && n.getName().getValue() == "sea.assert";
    // the br is not that assert (kAssertIdAttr, "sea.assert_id",
    // kPremiseAttr, "sea.premise", and kAssertCtxAttr, "sea.assert_ctx",
    // Passes.h)
    const bool dropAssertId =
        merged && matchPattern(op.getCondition(), m_One());
    auto toBr = [&](ValueRange args, Block *dest,
                    std::optional<Location> loc = std::nullopt) {
      NamedAttrList marks(op->getDiscardableAttrDictionary());
      if (dropAssertId) {
        marks.erase("sea.assert_id");
        marks.erase("sea.premise");
        marks.erase("sea.assert_ctx");
      }
      DictionaryAttr kept = marks.getDictionary(op->getContext());
      auto br = rewriter.replaceOpWithNewOp<BrOp>(op, args, dest);
      br->setDiscardableAttrs(kept);
      if (loc)
        br->setLoc(*loc);
      return success();
    };
    // A merged assert's branch (sea-merge-asserts, kMergedAssertLocName)
    // whose condition became constant only after the merge (a later
    // lowering): held (1), it is no failure site any more, so the new
    // branch drops the marker (a replay would otherwise name it as the
    // failing assert, MergeAsserts.cpp); failed (0), the branch to the
    // landing block keeps it and the fold is reported, as for a sea.assert
    // of constant false.
    if (matchPattern(op.getCondition(), m_One()))
      return toBr(op.getTrueDestOperands(), op.getTrueDest(),
                  merged ? std::optional<Location>(rewriter.getUnknownLoc())
                         : std::nullopt);
    if (matchPattern(op.getCondition(), m_Zero())) {
      if (merged && !inDeadBlock(op)) {
        sea::diag::warn("fold.assert-false",
                        "assert of constant false: the check fails whenever "
                        "it is reached",
                        n.getChildLoc());
        noteFold("assert-false", n.getChildLoc());
      }
      return toBr(op.getFalseDestOperands(), op.getFalseDest());
    }
    if (op.getTrueDest() == op.getFalseDest() &&
        op.getTrueDestOperands() == op.getFalseDestOperands())
      return toBr(op.getTrueDestOperands(), op.getTrueDest());
    return failure();
  }
};
} // namespace

void CondBrOp::getCanonicalizationPatterns(RewritePatternSet &patterns,
                                           MLIRContext *context) {
  patterns.add<SimplifyCondBr>(context);
}

//===----------------------------------------------------------------------===//
// CFG folding: sea.br, sea.assume, sea.assert, sea.load (canonicalize)
//===----------------------------------------------------------------------===//
//
// Each fold that fires is a `canon.fold` event (--log=canon.fold:2: kind and
// location). A fold of a constant-false assume
// or assert is also a warning (fold.assume-false / fold.assert-false): it
// decides what the rest of the block means, so it is never silent.

static sea::log::Tag logFold("canon.fold", 2,
                             "each fold of the sea canonicalizers (block "
                             "merge, constant assume / assert, load of a "
                             "stored value, load of a constant memory)");

static void noteFold(StringRef kind, Location loc) {
  SEA_LOG(logFold, sea::log::Object).msg(kind).at(loc);
}

/// True if `op` is in a block no execution enters (not the entry, no
/// predecessor): region simplification erases the block, so it is not
/// folded (and not reported).
static bool inDeadBlock(Operation *op) {
  Block *b = op->getBlock();
  return !b->isEntryBlock() && b->hasNoPredecessors();
}

/// True if a branch at `loc` must stay: `loc` holds a source position (a
/// file other than a .mlir one), so the branch is the reach site of a check
/// for a replay (assert-at, assert-path: the last located op before
/// SeaHorn's one `assert false`), or it is the marker of sea-merge-asserts
/// (kMergedAssertLocName).
static bool keepsBranch(Location loc) {
  // the branches sea-merge-asserts makes of an assert name it in a replay
  if (auto n = dyn_cast<NameLoc>(loc);
      n && n.getName().getValue() == "sea.assert")
    return true;
  bool found = false;
  loc->walk([&](Location l) {
    if (auto f = dyn_cast<FileLineColLoc>(l);
        f && !f.getFilename().getValue().ends_with(".mlir"))
      found = true;
    return found ? WalkResult::interrupt() : WalkResult::advance();
  });
  return found;
}

namespace {
/// The block-merge case of upstream cf.br
/// (mlir/lib/Dialect/ControlFlow/IR/ControlFlowOps.cpp at llvm-project
/// 93f05d753ad3: simplifyBrToBlockWithSinglePred). Not its pass-through
/// case (simplifyPassThroughBr): a print op left in a block whose values
/// folded away keeps the block from being a pass-through one, so the
/// rewrites and with them the predecessor order of joins (the VC's ite
/// order) would depend on prints, and the query with them
/// (docs/design/Print.md: byte-identical; test/VC/print/vc-identical.test).
/// Nor its uniform-block-argument case. A branch with a source position
/// or a merged assert's is never erased (keepsBranch).
struct SimplifyBr : OpRewritePattern<BrOp> {
  using OpRewritePattern::OpRewritePattern;

  /// `br ^succ` where ^succ has this block as its only predecessor: merge
  /// ^succ into this block, its arguments replaced by the operands.
  static LogicalResult mergeSinglePred(BrOp op, PatternRewriter &rewriter) {
    Block *succ = op.getDest();
    Block *parent = op->getBlock();
    if (succ == parent || !llvm::hasSingleElement(succ->getPredecessors()) ||
        keepsBranch(op.getLoc()))
      return failure();
    // an operand that is an argument of ^succ itself would be replaced by
    // itself and dangle once ^succ is gone
    for (Value v : op.getOperands())
      if (auto ba = dyn_cast<BlockArgument>(v); ba && ba.getOwner() == succ)
        return failure();
    Location loc = op.getLoc();
    SmallVector<Value> operands(op.getOperands());
    // the merged block holds both: the ids (kBlockIdsAttr) of this block,
    // then those of ^succ, on ^succ's terminator
    ArrayAttr ids = concatBlockIds(op->getAttrOfType<ArrayAttr>(kBlockIdsAttr),
                                   blockIdsOf(succ));
    // and this block's loop name (kLoopNameAttr: ^succ, with one
    // predecessor, heads no loop)
    Attribute loopName = op->getAttr(kLoopNameAttr);
    rewriter.eraseOp(op);
    rewriter.mergeBlocks(succ, parent, operands);
    if (ids || loopName)
      rewriter.modifyOpInPlace(parent->getTerminator(), [&] {
        if (ids)
          parent->getTerminator()->setAttr(kBlockIdsAttr, ids);
        if (loopName)
          parent->getTerminator()->setAttr(kLoopNameAttr, loopName);
      });
    noteFold("br-merge", loc);
    return success();
  }

  LogicalResult matchAndRewrite(BrOp op,
                                PatternRewriter &rewriter) const override {
    if (inDeadBlock(op))
      return failure();
    return mergeSinglePred(op, rewriter);
  }
};

/// A check of true with a reach site, under kKeepReachSitesAttr: replaced
/// by a reach-site marker (isReachSiteMarker) with its site, not erased.
static bool keepReachSite(Operation *op, PatternRewriter &rewriter) {
  Attribute site = op->getAttr(kReachSiteAttr);
  auto prog = op->getParentOfType<ProgramOp>();
  if (!site || !prog || !prog->hasAttr(kKeepReachSitesAttr))
    return false;
  rewriter.setInsertionPoint(op);
  Operation *marker = createReachSiteMarker(rewriter, op->getLoc(),
                                            op->getName().getStringRef(), site);
  marker->setAttr(kReachCondTrueAttr, rewriter.getUnitAttr());
  rewriter.eraseOp(op);
  return true;
}

/// assume(1): erased (a reach-site marker under kKeepReachSitesAttr).
/// assume(0): the rest of the block cannot execute; the
/// block ends there in sea.unreachable (the same meaning: the interpreter
/// blocks, the VC forbids the block) and the rest becomes a block without
/// predecessors, which region simplification erases with whatever only it
/// reached.
struct FoldConstAssume : OpRewritePattern<AssumeOp> {
  using OpRewritePattern::OpRewritePattern;

  LogicalResult matchAndRewrite(AssumeOp op,
                                PatternRewriter &rewriter) const override {
    if (matchPattern(op.getCond(), m_One())) {
      noteFold("assume-true", op.getLoc());
      if (!keepReachSite(op, rewriter))
        rewriter.eraseOp(op);
      return success();
    }
    if (!matchPattern(op.getCond(), m_Zero()) || inDeadBlock(op))
      return failure();
    // [HYP] after N34 the two cases can be told apart
    sea::diag::warn("fold.assume-false",
                    "assume of constant false: the rest of the block cannot "
                    "execute (folded to sea.unreachable); either a proved "
                    "assertion (a guard assume(!c) of a check c that holds) or "
                    "vacuity (an unsatisfiable precondition): not told apart",
                    op.getLoc());
    noteFold("assume-false", op.getLoc());
    Location loc = op.getLoc();
    Attribute site = op->getAttr(kReachSiteAttr);
    Block *b = op->getBlock();
    Block *rest = rewriter.splitBlock(b, op->getIterator());
    rewriter.setInsertionPointToEnd(b);
    auto u = UnreachableOp::create(rewriter, loc);
    // the block stays (its rest goes): its ids (kBlockIdsAttr)
    copyBlockIds(rest, u);
    // the same top of op: the assume's reach site (kReachSiteAttr)
    if (site)
      u->setAttr(kReachSiteAttr, site);
    return success();
  }
};

/// assert(1): erased. assert(0): every execution that reaches it fails and
/// stops there, so the rest of the block is dead: the assert stays and the
/// block ends in sea.halt right after it (the BMC-form exit shape; not
/// sea.unreachable, which would forbid the block and so the failure).
struct FoldConstAssert : OpRewritePattern<AssertOp> {
  using OpRewritePattern::OpRewritePattern;

  LogicalResult matchAndRewrite(AssertOp op,
                                PatternRewriter &rewriter) const override {
    if (matchPattern(op.getCond(), m_One())) {
      noteFold("assert-true", op.getLoc());
      if (!keepReachSite(op, rewriter))
        rewriter.eraseOp(op);
      return success();
    }
    if (!matchPattern(op.getCond(), m_Zero()) || inDeadBlock(op))
      return failure();
    // already the end of its block (prints before the halt stay)
    Operation *next = nextNonPrintOp(op);
    if (next && isa<HaltOp>(next))
      return failure();
    sea::diag::warn(
        "fold.assert-false",
        "assert of constant false: the check fails whenever it is "
        "reached; the rest of the block is dead (folded to sea.halt)",
        op.getLoc());
    noteFold("assert-false", op.getLoc());
    Block *b = op->getBlock();
    Block *rest = rewriter.splitBlock(b, std::next(op->getIterator()));
    rewriter.setInsertionPointToEnd(b);
    auto h = HaltOp::create(rewriter, op.getLoc());
    // the block stays (its rest goes): its ids (kBlockIdsAttr)
    copyBlockIds(rest, h);
    return success();
  }
};

/// load(store(m, a, v), a) -> v: the memory operand is the store's result,
/// the address the same SSA value, the load's type the stored value's (the
/// memory type, so the layout and cell, is the same by construction). Any
/// layout: the load reads back exactly the cells the store wrote (exact,
/// aligned and unaligned words, keyed cells, shadow memories alike) -- if
/// the access spans at most 2^w index units (w the index width; a cell is
/// one unit in exact and keyed layouts, k in k-byte words; a keyed access
/// is one cell, so it always fits). A wider
/// one wraps around the address space and the store overwrites its own
/// first cells, so the load reads the later parts (an i32 at a 1-bit
/// address): not forwarded.
/// `tracked` changes the set of modified objects, not the contents. Only
/// integers: a pointer or address read from memory is a value of the VC's
/// pointer model (PtrSort: from the stored bits, with its companions), not
/// forwarded without a proof that it is the same. Not a load that an
/// in-place consumer of the store's result may precede and that may write
/// the cells read (mayBeClobberedBefore): the in-place interpreter reads
/// what that consumer wrote, a broken Mem-SSA no-clobber claim the replay
/// reports, and forwarding would hide it.
struct ForwardStoredValue : OpRewritePattern<LoadOp> {
  using OpRewritePattern::OpRewritePattern;

  LogicalResult matchAndRewrite(LoadOp op,
                                PatternRewriter &rewriter) const override {
    auto st = op.getMem().getDefiningOp<StoreOp>();
    if (!st || st.getAddr() != op.getAddr() ||
        st.getValue().getType() != op.getType() ||
        !isa<IntegerType>(op.getType()))
      return failure();
    auto mt = cast<MemType>(op.getMem().getType());
    const uint64_t units = accessUnits(mt, op.getType());
    const unsigned w = mt.getIndexWidth();
    if (w < 64 && units > (uint64_t(1) << w))
      return failure();
    if (mayBeClobberedBefore(op.getMem(), op, op.getAddr(), units))
      return failure();
    noteFold("load-stored", op.getLoc());
    rewriter.replaceOp(op, st.getValue());
    return success();
  }
};
} // namespace

void BrOp::getCanonicalizationPatterns(RewritePatternSet &patterns,
                                       MLIRContext *context) {
  patterns.add<SimplifyBr>(context);
}

void AssumeOp::getCanonicalizationPatterns(RewritePatternSet &patterns,
                                           MLIRContext *context) {
  patterns.add<FoldConstAssume>(context);
}

void AssertOp::getCanonicalizationPatterns(RewritePatternSet &patterns,
                                           MLIRContext *context) {
  patterns.add<FoldConstAssert>(context);
}

void LoadOp::getCanonicalizationPatterns(RewritePatternSet &patterns,
                                         MLIRContext *context) {
  patterns.add<ForwardStoredValue>(context);
}

/// True if a flagged `sea.ptr.index` (inbounds / nusw / nuw) is on the
/// address chain of \p v that sea-check-ptr-index follows to assert the
/// promises at an access (CheckPtrIndex.cpp): a GEP and its base, the base of
/// a ptr.add / addr.add, both arms of a select. Any other def ends the chain
/// there as it does in the job.
static bool mayCarryGepPromise(Value v) {
  SmallVector<Value> work{v};
  llvm::SmallPtrSet<Operation *, 16> seen;
  while (!work.empty()) {
    Operation *def = work.pop_back_val().getDefiningOp();
    if (!def || !seen.insert(def).second)
      continue;
    if (auto g = dyn_cast<PtrIndexOp>(def)) {
      if (g.getInbounds() || g.getNusw() || g.getNuw())
        return true;
      work.push_back(g.getBase());
    } else if (isa<PtrAddOp, AddrAddOp>(def)) {
      work.push_back(def->getOperand(0));
    } else if (auto s = dyn_cast<SelectOp>(def)) {
      work.push_back(s.getTrueValue());
      work.push_back(s.getFalseValue());
    }
  }
  return false;
}

/// Index units an access of a value of type \p t covers: cells times units
/// per cell (a keyed access is one cell).
static uint64_t accessUnits(MemType mt, Type t) {
  return uint64_t(bitWidthOf(t) / mt.getCell().getWidth()) * mt.getCellUnits();
}

namespace {
/// An index as root + off (mod 2^w): the root a value, or null for a
/// constant address (off is then the address).
struct IndexParts {
  Value root;
  APInt off;
};
} // namespace

/// \p v split into a root and a constant offset: addr.add / ptr.add of a
/// constant, ptr.index with constant indices (its value, by ptrIndexOffset
/// as evalPureOp; the flags never change it), peeled; a sea.segment (its
/// base) or addr.from_int of a constant ends in a constant address. Values
/// only, no object: two roots are compared as SSA values.
static IndexParts splitIndex(Value v) {
  APInt off(bitWidthOf(v.getType()), 0);
  while (Operation *def = v.getDefiningOp()) {
    APInt k;
    if (auto s = dyn_cast<SegmentOp>(def))
      return {Value(), off + s.getBase()};
    if (auto f = dyn_cast<AddrFromIntOp>(def)) {
      if (!matchPattern(f.getValue(), m_ConstantInt(&k)))
        break;
      return {Value(), off + k};
    }
    if (isa<AddrAddOp, PtrAddOp>(def)) {
      if (!matchPattern(def->getOperand(1), m_ConstantInt(&k)))
        break;
      off += k;
      v = def->getOperand(0);
      continue;
    }
    auto p = dyn_cast<PtrIndexOp>(def);
    if (!p)
      break;
    SmallVector<APInt> idx;
    for (Value i : p.getIndices()) {
      if (!matchPattern(i, m_ConstantInt(&k)))
        return {v, off};
      idx.push_back(k);
    }
    off += ptrIndexOffset(p, idx);
    v = p.getBase();
  }
  return {v, off};
}

/// True if the memory update \p u provably writes no index unit of [addr,
/// addr + units): a store, memset, memmove (as destination), memhavoc or
/// mem.fill with a constant extent whose start has the root of \p addr (the
/// same SSA value, or both constant addresses) and a range disjoint from it
/// mod 2^w. With d = (b - a) mod 2^w, the ranges [a, a + L) and [b, b + M)
/// of the address circle are disjoint iff L <= d and d + M <= 2^w (z3, all
/// w, for L >= 1, M >= 1; M > 2^w wraps over every unit); an empty write
/// (M = 0) is disjoint from anything. A common root that is not a constant
/// counts only if \p rootFixed (rootFixedOver): with loops, a consumer may
/// run in an earlier iteration, where the root had another value. Any other
/// user: false.
static bool writesOutside(Operation *u, Value addr, uint64_t units,
                          bool rootFixed) {
  if (!isa<StoreOp, MemFillOp, MemSetOp, MemMoveOp, MemHavocOp>(u))
    return false;
  // operand 0 of each is the memory it consumes, operand 1 its address
  auto mt = cast<MemType>(u->getOperand(0).getType());
  const unsigned w = mt.getIndexWidth();
  const unsigned bw = std::max(w, 64u) + 2;
  Value at = u->getOperand(1);
  APInt m;
  if (auto st = dyn_cast<StoreOp>(u)) {
    m = APInt(bw, accessUnits(mt, st.getValue().getType()));
  } else if (auto f = dyn_cast<MemFillOp>(u)) {
    m = APInt(bw, f.getNumCells()) * APInt(bw, mt.getCellUnits());
  } else {
    // memset, memmove (the destination), memhavoc: the length
    Value l = isa<MemSetOp>(u)    ? cast<MemSetOp>(u).getLen()
              : isa<MemMoveOp>(u) ? cast<MemMoveOp>(u).getLen()
                                  : cast<MemHavocOp>(u).getLen();
    APInt len;
    if (!matchPattern(l, m_ConstantInt(&len)))
      return false;
    m = len.zext(bw);
  }
  if (m.isZero())
    return true;
  IndexParts r = splitIndex(addr), x = splitIndex(at);
  if (r.root != x.root || (r.root && !rootFixed))
    return false;
  APInt d = (x.off - r.off).zext(bw);
  return d.uge(APInt(bw, units)) && (d + m).ule(APInt::getOneBitSet(bw, w));
}

/// True if \p root has one value over every run of the consumers of \p mem
/// that can precede a read of \p mem: its definition properly dominates
/// \p mem's (each path from \p mem's definition to the read that passes the
/// root's definition again passes \p mem's again too, since \p mem's
/// dominates the read). Cheap sufficient tests only, otherwise false: the
/// op defining \p mem has an index operand with that root (the operand's
/// definitions dominate the op: always so for ForwardStoredValue, whose
/// store has the load's address); both in one block, the root first (a
/// block argument before any op, two arguments at once); the root in the
/// entry block of a region that holds \p mem's definition.
static bool rootFixedOver(Value root, Value mem) {
  Operation *def = mem.getDefiningOp();
  if (def)
    for (Value o : def->getOperands())
      if (isa<AddrType, PtrType>(o.getType()) && splitIndex(o).root == root)
        return true;
  Block *rb = root.getParentBlock(), *mb = mem.getParentBlock();
  if (rb == mb) {
    if (isa<BlockArgument>(root))
      return true;
    return def && root.getDefiningOp()->isBeforeInBlock(def);
  }
  return rb->isEntryBlock() && rb->getParent()->isAncestor(mb->getParent());
}

/// True if an in-place consumer of the memory version \p mem may execute
/// before \p read and may write a unit of [addr, addr + units), the cells
/// \p read reads. A consumer is any user but a reader: a load,
/// is_modified, print.mem, or memmove reading the version as its source
/// only. Every memory update runs `inplace`. A consumer may execute before
/// \p read if it precedes \p read in its block or its block reaches \p
/// read's block (a CFG path from it to \p read). One that provably writes
/// outside the range (writesOutside) does not block, but the consumers of
/// its result are checked the same way (one buffer: what they write is what
/// \p read sees); so are those of the block argument a branch passes a
/// version to (a branch writes nothing; any other user blocks). The
/// consumers of a consumer that may not execute before \p read are not
/// checked: on a path from them to \p read the buffer came through that
/// consumer (each path that reaches a block argument enters by an edge
/// whose branch passes it a version; one that is derived from \p mem is
/// followed from its own branch). Cost: the reachability is ReachesBlock's
/// (BlockOrder.h): inside a BlockOrderScope (sea-canonicalize, the VC
/// lowering's canonicalize) and in a loop-free region, a comparison of
/// topological positions for a consumer at or below \p read's block and a
/// backward walk over the blocks between a consumer and \p read's block
/// otherwise; elsewhere (a region with a cycle, upstream canonicalize,
/// sccp) one backward walk over all blocks that reach \p read's (on first
/// need), so a fold of each of n loads in a chain of n blocks costs O(n^2).
/// Both answer the same question exactly. The in-place interpreter reads the
/// current buffer, so a read of \p mem after a consumer that wrote its cells
/// sees what the consumer wrote: the program breaks its Mem-SSA no-clobber
/// claim, which the replay reports (no-clobber-violated). A fold of such a read
/// would hide it.
static bool mayBeClobberedBefore(Value mem, Operation *read, Value addr,
                                 uint64_t units) {
  Block *rb = read->getBlock();
  // the blocks with a path of at least one edge to rb, on demand
  ReachesBlock reachesRead(rb);
  // the root of the read's address has one value over the consumers checked
  const bool rootFixed = [&] {
    Value root = splitIndex(addr).root;
    return !root || rootFixedOver(root, mem);
  }();
  SmallVector<Value> versions{mem};
  llvm::SmallPtrSet<void *, 16> seen{mem.getAsOpaquePointer()};
  auto follow = [&](Value next) {
    if (seen.insert(next.getAsOpaquePointer()).second)
      versions.push_back(next);
  };
  while (!versions.empty()) {
    Value v = versions.pop_back_val();
    for (OpOperand &use : v.getUses()) {
      Operation *u = use.getOwner();
      if (u == read || isa<LoadOp, IsModifiedOp, PrintMemOp>(u))
        continue;
      if (auto mv = dyn_cast<MemMoveOp>(u))
        if (mv.getMem() != v)
          continue;
      // a consumer in another region: no order to tell, refuse
      if (u->getParentRegion() != read->getParentRegion())
        return true;
      Block *ub = u->getBlock();
      if (!(ub == rb && u->isBeforeInBlock(read)) && !reachesRead(ub))
        continue;
      // a branch writes nothing: the buffer goes on as the block argument
      if (auto br = dyn_cast<BranchOpInterface>(u)) {
        std::optional<BlockArgument> arg =
            br.getSuccessorBlockArgument(use.getOperandNumber());
        if (!arg)
          return true;
        follow(*arg);
        continue;
      }
      if (!writesOutside(u, addr, units, rootFixed))
        return true;
      follow(u->getResult(0));
    }
  }
  return false;
}

/// load(mem.const v, a) -> v ++ ... ++ v: every cell of a `sea.mem.const`
/// holds v (the interpreter's fill, read for any cell of a data or a shadow
/// memory), and a load is its cells, little-endian (loadCells, the
/// interpreter's assembly). Integers only, as ForwardStoredValue. Only an
/// address-indexed memory of exact or keyed layout: there the interpreter's
/// load always reads its cells; an abstract load checks memory safety (null,
/// freed, out of bounds) and a word-layout load its alignment / match, and
/// a fold would erase the error. A wide load that wraps around the address
/// space reads the same v from every cell. A constant v: the constant. A
/// non-constant v is not folded, one cell too: it may carry a pointer's bits
/// (sea.addr.to_bits), and the fold would pass them to a sea.addr.from_bits
/// of the load (the VC path refuses that: seam::constArrayCell).
/// The load is an access whose front-end promises the paranoid jobs assert
/// (sea-check-align: `align`; sea-check-ptr-index: the GEPs on its address
/// chain); sccp folds before those jobs run, so a load with such a promise
/// is not folded: `align` above 1, or a flagged ptr.index on the chain
/// (mayCarryGepPromise). Nor a load an in-place consumer of the root may
/// precede and may write the cells of (mayBeClobberedBefore, the rule of
/// ForwardStoredValue): the fold would hide the broken no-clobber claim the
/// replay reports.
OpFoldResult LoadOp::fold(FoldAdaptor) {
  auto mc = getMem().getDefiningOp<MemConstOp>();
  auto type = dyn_cast<IntegerType>(getType());
  if (!mc || !type || getAlign().value_or(1) > 1 ||
      mayCarryGepPromise(getAddr()))
    return {};
  auto mt = cast<MemType>(getMem().getType());
  if (isa<PtrType>(mt.getIndex()) || mt.isWordLayout())
    return {};
  if (mayBeClobberedBefore(getMem(), getOperation(), getAddr(),
                           accessUnits(mt, type)))
    return {};
  const unsigned cw = mt.getCell().getWidth();
  const unsigned n = type.getWidth() / cw;
  APInt v;
  if (matchPattern(mc.getValue(), m_ConstantInt(&v))) {
    noteFold("load-const-mem", getLoc());
    return IntegerAttr::get(type, loadCells(SmallVector<APInt>(n, v)));
  }
  return {};
}

//===----------------------------------------------------------------------===//
// ConstOp
//===----------------------------------------------------------------------===//

LogicalResult ConstOp::verify() {
  if (isSeaFloat(getType())) {
    if (!llvm::isa<FloatAttr>(getValue()))
      return emitOpError("value of a float type must be a float attribute");
    return success();
  }
  if (!llvm::isa<IntegerAttr>(getValue()))
    return emitOpError("value must be an integer attribute");
  return success();
}

//===----------------------------------------------------------------------===//
// BitcastOp (docs/design/FloatingPoint.md, 5.1)
//===----------------------------------------------------------------------===//

LogicalResult BitcastOp::verify() {
  Type in = getInput().getType(), out = getResult().getType();
  if (isSeaFloat(in) == isSeaFloat(out))
    return emitOpError("casts between a float type and an integer type (a "
                       "reinterpretation between f16 and bf16 goes through "
                       "i16)");
  if (in.getIntOrFloatBitWidth() != out.getIntOrFloatBitWidth())
    return emitOpError("input and result must have the same width");
  return success();
}

//===----------------------------------------------------------------------===//
// Casts
//===----------------------------------------------------------------------===//

static unsigned widthOf(Value v) { return v.getType().getIntOrFloatBitWidth(); }

LogicalResult ZExtOp::verify() {
  if (widthOf(getResult()) <= widthOf(getInput()))
    return emitOpError("result must be wider than the input");
  return success();
}

LogicalResult SExtOp::verify() {
  if (widthOf(getResult()) <= widthOf(getInput()))
    return emitOpError("result must be wider than the input");
  return success();
}

LogicalResult ConcatOp::verify() {
  if (widthOf(getResult()) != widthOf(getHi()) + widthOf(getLo()))
    return emitOpError("result width must be the sum of the operand widths");
  return success();
}

static unsigned leafBits(Type t) {
  if (auto s = dyn_cast<StructType>(t)) {
    unsigned n = 0;
    for (Type f : s.getFields())
      n += leafBits(f);
    return n;
  }
  return isa<PtrType>(t) ? 0 : bitWidthOf(t);
}

unsigned StructNondetOp::getBitsWidth() { return leafBits(getType()); }

LogicalResult StructCreateOp::verify() {
  ArrayRef<Type> fields = getResult().getType().getFields();
  if (fields != ArrayRef<Type>(llvm::to_vector(getFields().getTypes())))
    return emitOpError("operand types must be the struct's field types");
  return success();
}

/// The type of field `index` of `s`, or null if out of range.
static Type fieldType(StructType s, uint64_t index) {
  return index < s.getFields().size() ? s.getFields()[index] : Type();
}

LogicalResult StructExtractOp::verify() {
  Type f = fieldType(getInput().getType(), getIndex());
  if (!f)
    return emitOpError("field index out of range");
  if (f != getResult().getType())
    return emitOpError("result type must be the field's type");
  return success();
}

LogicalResult StructInsertOp::verify() {
  Type f = fieldType(getInput().getType(), getIndex());
  if (!f)
    return emitOpError("field index out of range");
  if (f != getValue().getType())
    return emitOpError("value type must be the field's type");
  return success();
}

LogicalResult BSwapOp::verify() {
  if (widthOf(getResult()) % 16 != 0)
    return emitOpError("width must be a multiple of 16");
  return success();
}

// abs has one promise, nsw (is_int_min_poison); a stray nuw would reach
// the passes that read promises by name (sea-wrap-flags)
LogicalResult AbsOp::verify() {
  if ((*this)->hasAttr("nuw"))
    return emitOpError("has no nuw promise (only nsw: is_int_min_poison)");
  return success();
}

LogicalResult ExtractOp::verify() {
  if (getLow() + widthOf(getResult()) > widthOf(getInput()))
    return emitOpError("extracted bits exceed the input");
  return success();
}

LogicalResult TruncOp::verify() {
  if (widthOf(getResult()) >= widthOf(getInput()))
    return emitOpError("result must be narrower than the input");
  return success();
}

//===----------------------------------------------------------------------===//
// Addresses
//===----------------------------------------------------------------------===//

LogicalResult AddrAddOp::verify() {
  if (bitWidthOf(getOffset().getType()) != getAddr().getType().getWidth())
    return emitOpError("offset must have the address width");
  return success();
}

LogicalResult AddrDiffOp::verify() {
  if (bitWidthOf(getResult().getType()) !=
      cast<AddrType>(getLhs().getType()).getWidth())
    return emitOpError("result must have the address width");
  return success();
}

LogicalResult AddrToIntOp::verify() {
  if (bitWidthOf(getResult().getType()) != getAddr().getType().getWidth())
    return emitOpError("result must have the address width");
  return success();
}

LogicalResult AddrFromIntOp::verify() {
  if (bitWidthOf(getValue().getType()) != getResult().getType().getWidth())
    return emitOpError("value must have the address width");
  return success();
}

LogicalResult AddrToBitsOp::verify() {
  if (bitWidthOf(getResult().getType()) != getAddr().getType().getWidth())
    return emitOpError("result must have the address width");
  return success();
}

LogicalResult AddrFromBitsOp::verify() {
  if (bitWidthOf(getValue().getType()) != getResult().getType().getWidth())
    return emitOpError("value must have the address width");
  return success();
}

LogicalResult SegmentOp::verify() {
  unsigned w = getResult().getType().getWidth();
  if (getBase().getBitWidth() != w || getSize().getBitWidth() != w)
    return emitOpError("base and size must have the address width");
  // The object must not wrap the address space: base + size <= 2^w. Object
  // disjointness (BaseRegistry::overlapping) compares linear intervals, which
  // agrees with the circular address semantics only for such objects; a
  // wrapping object aliases low addresses and made SeaM's cross-object skip
  // unsound. The regression is covered by test/VC/seam/segments-wrap.mlir.
  APInt end = getBase().zext(w + 1) + getSize().zext(w + 1);
  if (end.ugt(APInt::getOneBitSet(w + 1, w)))
    return emitOpError("the object wraps the address space (base + size > "
                       "2^")
           << w << ")";
  return success();
}

//===----------------------------------------------------------------------===//
// Memory
//===----------------------------------------------------------------------===//

/// Checks that `addr` indexes `mem` and that `len` (if any) has the address
/// width.
static LogicalResult verifyAccess(Operation *op, MemType mem, Value addr,
                                  Value len = nullptr) {
  if (addr.getType() != mem.getIndex())
    return op->emitOpError("index type ")
           << addr.getType() << " does not index " << mem;
  if (len && bitWidthOf(len.getType()) != mem.getIndexWidth())
    return op->emitOpError("length must have the index width");
  return success();
}

/// A value loaded or stored: an integer, address or pointer whose width is a
/// positive multiple of the cell width (it spans that many consecutive
/// cells, little-endian). On a keyed memory it is exactly one cell: keyed
/// cells are independent, a cell does not cover the bytes after its address.
static LogicalResult verifyCellValue(Operation *op, MemType mem, Type t,
                                     StringRef what) {
  unsigned cell = mem.getCell().getWidth();
  bool scalar = isa<IntegerType, AddrType, PtrType>(t);
  if (scalar && mem.isKeyed() && bitWidthOf(t) != cell)
    return op->emitOpError()
           << what << " type " << t << " is not one cell " << mem.getCell()
           << ": an access of a keyed memory is one whole cell";
  if (!scalar || bitWidthOf(t) % cell != 0)
    return op->emitOpError()
           << what << " type " << t << " does not fit cells " << mem.getCell();
  return success();
}

/// `align` (bytes, as LLVM's) is a power of two.
static LogicalResult verifyAlign(Operation *op, std::optional<uint64_t> align,
                                 StringRef name = "align") {
  if (align && !llvm::isPowerOf2_64(*align))
    return op->emitOpError()
           << name << " must be a power of two, got " << *align;
  return success();
}

LogicalResult LoadOp::verify() {
  if (failed(verifyAlign(*this, getAlign())) ||
      failed(verifyAccess(*this, getMem().getType(), getAddr())))
    return failure();
  return verifyCellValue(*this, getMem().getType(), getResult().getType(),
                         "result");
}

LogicalResult StoreOp::verify() {
  if (failed(verifyAlign(*this, getAlign())) ||
      failed(verifyAccess(*this, getMem().getType(), getAddr())))
    return failure();
  return verifyCellValue(*this, getMem().getType(), getValue().getType(),
                         "value");
}

LogicalResult MemSetOp::verify() {
  if (failed(verifyAlign(*this, getAlign())) ||
      failed(verifyAccess(*this, getMem().getType(), getAddr(), getLen())))
    return failure();
  if (getValue().getType() != getMem().getType().getUnitType())
    return emitOpError("value must be one index unit");
  return success();
}

LogicalResult MemMoveOp::verify() {
  if (getSrc().getType() != getMem().getType())
    return emitOpError("source and destination memories must have the same "
                       "type");
  if (failed(verifyAlign(*this, getAlign())) ||
      failed(verifyAlign(*this, getSrcAlign(), "src_align")) ||
      failed(verifyAccess(*this, getMem().getType(), getAddr(), getLen())))
    return failure();
  return verifyAccess(*this, getSrc().getType(), getSrcAddr());
}

LogicalResult MemHavocOp::verify() {
  return verifyAccess(*this, getMem().getType(), getAddr(), getLen());
}

LogicalResult sea::verifyMemFillData(Operation *op, MemType mem,
                                     DenseIntElementsAttr data) {
  auto t = cast<ShapedType>(data.getType());
  if (t.getRank() != 1)
    return op->emitOpError("data must be a 1-D list of cells, got ") << t;
  if (t.getElementType() != mem.getCell())
    return op->emitOpError("data cells ")
           << t.getElementType() << " are not the memory's cells "
           << mem.getCell();
  uint64_t n = data.getNumElements();
  if (n == 0)
    return op->emitOpError("data must have at least one cell");
  // the cells written, in index units, fit the index space (no wrap onto
  // the fill's own cells)
  unsigned w = mem.getIndexWidth();
  APInt units = APInt(128, n) * APInt(128, mem.getCellUnits());
  if (w < 128 && units.getActiveBits() > w)
    return op->emitOpError("data of ")
           << n << " cells does not fit the " << w << "-bit index space";
  return success();
}

LogicalResult MemFillOp::verify() {
  if (failed(verifyAccess(*this, getMem().getType(), getAddr())))
    return failure();
  return verifyMemFillData(*this, getMem().getType(), getData());
}

//===----------------------------------------------------------------------===//
// Abstract pointers and allocation
//===----------------------------------------------------------------------===//

template <typename AllocT>
static LogicalResult verifyAlloc(AllocT op) {
  if (bitWidthOf(op.getSize().getType()) != op.getType().getWidth())
    return op.emitOpError("size must have the pointer width");
  if (!llvm::isPowerOf2_64(op.getAlign()))
    return op.emitOpError("alignment must be a power of 2");
  return success();
}

LogicalResult AllocaOp::verify() { return verifyAlloc(*this); }
LogicalResult MallocOp::verify() { return verifyAlloc(*this); }

LogicalResult PtrAddOp::verify() {
  if (bitWidthOf(getOffset().getType()) != getPtr().getType().getWidth())
    return emitOpError("offset must have the pointer width");
  return success();
}

LogicalResult PtrIndexOp::verify() {
  unsigned n = bitWidthOf(getBase().getType());
  if (getStrides().size() != getIndices().size())
    return emitOpError("needs one stride per index");
  // an n-bit two's complement value, spelled as its 64-bit sign extension
  auto canonical = [&](int64_t v) { return n >= 64 || llvm::isIntN(n, v); };
  for (auto [k, s] : llvm::enumerate(getStrides())) {
    if (s == 0)
      return emitOpError("stride ") << k << " is 0 (drop the index)";
    if (!canonical(s))
      return emitOpError("stride ")
             << k << " does not fit " << n << " signed bits";
  }
  if (!canonical(getOffset()))
    return emitOpError("offset does not fit ") << n << " signed bits";
  for (Value i : getIndices())
    if (bitWidthOf(i.getType()) > n)
      return emitOpError("an index is wider than the pointer (truncate it "
                         "first)");
  return success();
}

LogicalResult PtrDiffOp::verify() {
  if (bitWidthOf(getResult().getType()) != bitWidthOf(getLhs().getType()))
    return emitOpError("result must have the pointer width");
  return success();
}

LogicalResult ShadowKeyOp::verify() {
  unsigned w = bitWidthOf(getBase().getType());
  if (getResult().getType().getWidth() != w)
    return emitOpError("the key's width must be the base's width");
  if (bitWidthOf(getOffset().getType()) != w + 1)
    return emitOpError("the offset must have the base's width + 1 bits");
  return success();
}

LogicalResult PtrDereferenceableOp::verify() {
  if (bitWidthOf(getLen().getType()) != getPtr().getType().getWidth())
    return emitOpError("length must have the pointer width");
  return success();
}

LogicalResult PtrToIntOp::verify() {
  if (bitWidthOf(getResult().getType()) != getPtr().getType().getWidth())
    return emitOpError("result must have the pointer width");
  return success();
}

LogicalResult PtrFromIntOp::verify() {
  if (bitWidthOf(getValue().getType()) != getResult().getType().getWidth())
    return emitOpError("value must have the pointer width");
  return success();
}

bool sea::isAbstract(ProgramOp program) {
  std::function<bool(Type)> abstract = [&](Type t) {
    if (auto m = dyn_cast<MemType>(t))
      t = m.getIndex();
    if (auto s = dyn_cast<StructType>(t))
      return llvm::any_of(s.getFields(), abstract);
    return isa<PtrType>(t);
  };
  WalkResult res = program.walk([&](Operation *op) {
    for (Type t : op->getResultTypes())
      if (abstract(t))
        return WalkResult::interrupt();
    for (Region &r : op->getRegions())
      for (Block &b : r)
        for (Type t : b.getArgumentTypes())
          if (abstract(t))
            return WalkResult::interrupt();
    return WalkResult::advance();
  });
  return res.wasInterrupted();
}

//===----------------------------------------------------------------------===//
// Folders. Values come from evalPureOp (the golden semantics); a folder only
// decides whether to fold. None updates its op in place.
//===----------------------------------------------------------------------===//

/// The value of `op` by evalPureOp if every operand is an integer or float
/// constant (a float constant is its bits; a float result is the
/// FloatAttr of the bits, docs/design/FloatingPoint.md, 7.2).
static OpFoldResult foldByEval(Operation *op, ArrayRef<Attribute> operands) {
  SmallVector<APInt> vals;
  for (Attribute a : operands) {
    if (auto i = dyn_cast_if_present<IntegerAttr>(a))
      vals.push_back(i.getValue());
    else if (auto f = dyn_cast_if_present<FloatAttr>(a))
      vals.push_back(f.getValue().bitcastToAPInt());
    else
      return {};
  }
  Type type = op->getResult(0).getType();
  std::optional<APInt> r = evalPureOp(op, vals);
  if (!r)
    return {};
  if (auto i = dyn_cast<IntegerType>(type))
    return IntegerAttr::get(i, *r);
  if (auto f = dyn_cast<FloatType>(type); f && isSeaFloat(f))
    return FloatAttr::get(f, APFloat(f.getFloatSemantics(), *r));
  return {};
}

OpFoldResult ConstOp::fold(FoldAdaptor) { return getValue(); }

OpFoldResult BitcastOp::fold(FoldAdaptor a) {
  return foldByEval(*this, a.getOperands());
}

/// The folders of the sea.fp ops (docs/design/FloatingPoint.md, 7.2):
/// foldByEval on constant operands, but not on an op without an
/// environment (detached: fpEnvOf gives none) and never to a NaN result
/// (the op stays, so a later `nan` value and the VC's count of
/// assume.fp-nan-bits still see it). A float-to-int conversion that
/// saturates (a NaN or a value out of range) folds only when the op is
/// `saturating`: otherwise the op stays, so sea-run still warns
/// interp.fp-to-int-saturated and counts assume.fp-to-int-in-range, as a
/// fold that would break an nsw promise is refused. No identity folders
/// (O12).
static OpFoldResult foldFpByEval(Operation *op, ArrayRef<Attribute> operands) {
  // a declared bound: the value is a table's, not the reference
  // (docs/design/FpMath.md, M9)
  if (!fpEnvOf(op) || fpUlpOf(op))
    return {};
  SmallVector<APInt> vals;
  for (Attribute a : operands) {
    if (auto f = dyn_cast_if_present<FloatAttr>(a))
      vals.push_back(f.getValue().bitcastToAPInt());
    else if (auto i = dyn_cast_if_present<IntegerAttr>(a)) // from_si / from_ui
      vals.push_back(i.getValue());
    else
      return {};
  }
  std::optional<FpResult> r = evalFpOp(op, vals);
  if (!r || r->nan || (r->saturated && !isSaturatingFpToInt(op)))
    return {};
  return foldByEval(op, operands);
}

OpFoldResult FpAddOp::fold(FoldAdaptor a) {
  return foldFpByEval(*this, a.getOperands());
}
OpFoldResult FpSubOp::fold(FoldAdaptor a) {
  return foldFpByEval(*this, a.getOperands());
}
OpFoldResult FpMulOp::fold(FoldAdaptor a) {
  return foldFpByEval(*this, a.getOperands());
}
OpFoldResult FpExpOp::fold(FoldAdaptor a) {
  return foldFpByEval(*this, a.getOperands());
}
OpFoldResult FpSqrtOp::fold(FoldAdaptor a) {
  return foldFpByEval(*this, a.getOperands());
}
OpFoldResult FpLogOp::fold(FoldAdaptor a) {
  return foldFpByEval(*this, a.getOperands());
}
OpFoldResult FpRsqrtOp::fold(FoldAdaptor a) {
  return foldFpByEval(*this, a.getOperands());
}
OpFoldResult FpReciprocalOp::fold(FoldAdaptor a) {
  return foldFpByEval(*this, a.getOperands());
}
OpFoldResult FpDivOp::fold(FoldAdaptor a) {
  return foldFpByEval(*this, a.getOperands());
}
OpFoldResult FpMaximumOp::fold(FoldAdaptor a) {
  return foldFpByEval(*this, a.getOperands());
}
OpFoldResult FpMinimumOp::fold(FoldAdaptor a) {
  return foldFpByEval(*this, a.getOperands());
}
OpFoldResult FpMaximumNumOp::fold(FoldAdaptor a) {
  return foldFpByEval(*this, a.getOperands());
}
OpFoldResult FpMinimumNumOp::fold(FoldAdaptor a) {
  return foldFpByEval(*this, a.getOperands());
}
OpFoldResult FpFmaOp::fold(FoldAdaptor a) {
  return foldFpByEval(*this, a.getOperands());
}
OpFoldResult FpConvertOp::fold(FoldAdaptor a) {
  return foldFpByEval(*this, a.getOperands());
}
OpFoldResult FpFromSIOp::fold(FoldAdaptor a) {
  return foldFpByEval(*this, a.getOperands());
}
OpFoldResult FpFromUIOp::fold(FoldAdaptor a) {
  return foldFpByEval(*this, a.getOperands());
}
OpFoldResult FpToSIOp::fold(FoldAdaptor a) {
  return foldFpByEval(*this, a.getOperands());
}
OpFoldResult FpToUIOp::fold(FoldAdaptor a) {
  return foldFpByEval(*this, a.getOperands());
}
OpFoldResult FpCmpOp::fold(FoldAdaptor a) {
  return foldFpByEval(*this, a.getOperands());
}
OpFoldResult FpClassOp::fold(FoldAdaptor a) {
  return foldFpByEval(*this, a.getOperands());
}

//===----------------------------------------------------------------------===//
// Identity folders. A folder with a non-constant operand folds only by an
// identity of sea's total bit-vector semantics (each derived with z3 at
// widths 1..64 and checked by utils/check-semantics.py --fold): either the
// result is an operand (`x & -1` is x), or it does not depend on the free
// operand (`x & 0`, `icmp ult x, 0`, `x ^ x`), and then its value is
// evalPureOp's with the free operand set to any value (0 here: the value is
// still computed only by evalPureOp).
//===----------------------------------------------------------------------===//

static std::optional<APInt> constOf(Attribute a) {
  if (auto i = dyn_cast_if_present<IntegerAttr>(a))
    return i.getValue();
  return std::nullopt;
}

/// evalPureOp's value of `op` on `vals` as a fold result.
static OpFoldResult evalAt(Operation *op, ArrayRef<APInt> vals) {
  auto type = dyn_cast<IntegerType>(op->getResult(0).getType());
  std::optional<APInt> r = evalPureOp(op, vals);
  if (!type || !r)
    return {};
  return IntegerAttr::get(type, *r);
}

/// A two-operand op whose result does not depend on its operands' values
/// here: evaluated with both operands 0 of the operand width.
static OpFoldResult evalFree(Operation *op) {
  unsigned w = bitWidthOf(op->getOperand(0).getType());
  return evalAt(op, {APInt(w, 0), APInt(w, 0)});
}

/// The constant operand of a binary op and the other operand, if one of
/// the two is a constant (the right one first).
static std::optional<std::pair<APInt, Value>>
constAndOther(Operation *op, ArrayRef<Attribute> operands) {
  if (auto k = constOf(operands[1]))
    return std::make_pair(*k, op->getOperand(0));
  if (auto k = constOf(operands[0]))
    return std::make_pair(*k, op->getOperand(1));
  return std::nullopt;
}

/// and / or / xor: `x op x`, a 0 or all-ones operand, `(x ^ k) ^ k`.
static OpFoldResult foldBitIdentity(Operation *op,
                                    ArrayRef<Attribute> operands) {
  Value lhs = op->getOperand(0), rhs = op->getOperand(1);
  if (lhs == rhs)
    return isa<XorOp>(op) ? evalFree(op) : OpFoldResult(lhs);
  auto ko = constAndOther(op, operands);
  if (!ko)
    return {};
  auto [k, x] = *ko;
  if (k.isZero())
    return isa<AndOp>(op) ? evalFree(op) : OpFoldResult(x);
  if (k.isAllOnes() && isa<AndOp>(op))
    return x;
  if (k.isAllOnes() && isa<OrOp>(op))
    return evalAt(op, {k, k});
  // (y ^ k) ^ k = y
  if (auto inner = x.getDefiningOp<XorOp>(); inner && isa<XorOp>(op)) {
    APInt k2;
    if (matchPattern(inner.getRhs(), m_ConstantInt(&k2)) && k2 == k)
      return inner.getLhs();
    if (matchPattern(inner.getLhs(), m_ConstantInt(&k2)) && k2 == k)
      return inner.getRhs();
  }
  return {};
}

// nsw / nuw are promises the interpreter checks and sea-wrap-flags turns
// into an assume / assert. A flagged op folds only where its promise holds
// in every execution: constant operands that keep it (brokenWrapPromise),
// so the folded program loses an assume / assert of 1; or an identity that
// never wraps (x + 0, x - 0, x - x, x * 0, x << 0; x * 1 above width 1:
// at i1 the constant 1 is -1 signed and `x * 1 nsw` wraps for x = 1).
static OpFoldResult foldWrap(Operation *op, ArrayRef<Attribute> operands) {
  bool flagged = op->hasAttr("nsw") || op->hasAttr("nuw");
  SmallVector<APInt> vals;
  for (Attribute a : operands)
    if (auto k = constOf(a))
      vals.push_back(*k);
  if (vals.size() == operands.size())
    return flagged && brokenWrapPromise(op, vals) ? OpFoldResult()
                                                  : foldByEval(op, operands);
  Value lhs = op->getOperand(0), rhs = op->getOperand(1);
  if (lhs == rhs && isa<SubOp>(op))
    return evalFree(op);
  std::optional<APInt> kr = constOf(operands[1]), kl = constOf(operands[0]);
  if (isa<AddOp>(op)) {
    if (kr && kr->isZero())
      return lhs;
    if (kl && kl->isZero())
      return rhs;
  }
  if (isa<SubOp, ShlOp>(op) && kr && kr->isZero())
    return lhs;
  if (isa<MulOp>(op)) {
    if ((kr && kr->isZero()) || (kl && kl->isZero()))
      return evalFree(op);
    bool wide = bitWidthOf(lhs.getType()) > 1;
    if (kr && kr->isOne() && (wide || !flagged))
      return lhs;
    if (kl && kl->isOne() && (wide || !flagged))
      return rhs;
  }
  return {};
}

#define SEA_WRAP_FOLDER(Op)                                                    \
  OpFoldResult Op::fold(FoldAdaptor a) {                                       \
    return foldWrap(*this, a.getOperands());                                   \
  }
SEA_WRAP_FOLDER(AddOp)
SEA_WRAP_FOLDER(SubOp)
SEA_WRAP_FOLDER(MulOp)
SEA_WRAP_FOLDER(ShlOp)
#undef SEA_WRAP_FOLDER

// abs: its nsw (is_int_min_poison) is a promise like the others
OpFoldResult AbsOp::fold(FoldAdaptor a) {
  auto k = constOf(a.getOperands()[0]);
  if (getNsw() && (!k || brokenWrapPromise(*this, {*k})))
    return {};
  return foldByEval(*this, a.getOperands());
}

#define SEA_BIT_FOLDER(Op)                                                     \
  OpFoldResult Op::fold(FoldAdaptor a) {                                       \
    if (OpFoldResult r = foldByEval(*this, a.getOperands()))                   \
      return r;                                                                \
    return foldBitIdentity(*this, a.getOperands());                            \
  }
SEA_BIT_FOLDER(AndOp)
SEA_BIT_FOLDER(OrOp)
SEA_BIT_FOLDER(XorOp)
#undef SEA_BIT_FOLDER

/// icmp / addr.cmp of one value with itself: the predicate's reflexive
/// value.
static bool isUnsignedBound(ICmpPredicate p, bool zeroOnRight) {
  // x <u 0 is 0, x >=u 0 is 1; 0 >u x is 0, 0 <=u x is 1
  return zeroOnRight ? (p == ICmpPredicate::ult || p == ICmpPredicate::uge)
                     : (p == ICmpPredicate::ugt || p == ICmpPredicate::ule);
}

//===----------------------------------------------------------------------===//
// i1 normal forms (docs/design/FactFolds.md, K8). An i1 op whose value is a
// function of one i1 value x is one of 0, 1, x, !x; which one is read off
// evalPureOp at x = 0 and x = 1 (exact: x has no other value). 0, 1 and x
// are folds; !x is a pattern, to `icmp ne x, true`. `xor c, true` of a
// comparison c that has no other use is the inverse comparison. Two
// negation forms of one comparison can remain, by the form it was written
// in (`icmp ne c, true` from a compare of c, the inverse from the xor);
// `xor x, true` of any other x stays (FactFolds.md, "Open choice").
//===----------------------------------------------------------------------===//

namespace {
/// An i1 op as a function of the i1 value `x`: its values at x = 0, 1.
struct BoolFunction {
  Value x;
  bool at0, at1;
};
} // namespace

static bool isI1(Value v) { return v.getType().isInteger(1); }

/// `icmp P v, K` or `icmp P K, v` with `K` a constant (\p kl / \p kr, the
/// constant operands) and `v` an i1 or the zext / sext of one: the
/// comparison as a function of that i1. Both values by evalPureOp (of the
/// extension, then of the icmp).
static std::optional<BoolFunction>
icmpOfBool(ICmpOp op, std::optional<APInt> kl, std::optional<APInt> kr) {
  if (kl.has_value() == kr.has_value())
    return std::nullopt;
  const bool constRight = kr.has_value();
  Value v = constRight ? op.getLhs() : op.getRhs();
  const APInt &k = constRight ? *kr : *kl;
  Value x = v;
  Operation *ext = nullptr;
  if (!isI1(v)) {
    ext = v.getDefiningOp();
    if (!isa_and_present<ZExtOp, SExtOp>(ext) || !isI1(ext->getOperand(0)))
      return std::nullopt;
    x = ext->getOperand(0);
  }
  bool at[2];
  for (unsigned bit : {0u, 1u}) {
    APInt xv(1, bit), vv = xv;
    if (ext) {
      std::optional<APInt> e = evalPureOp(ext, {xv});
      if (!e)
        return std::nullopt;
      vv = *e;
    }
    SmallVector<APInt, 2> ops = constRight ? SmallVector<APInt, 2>{vv, k}
                                           : SmallVector<APInt, 2>{k, vv};
    std::optional<APInt> r = evalPureOp(op, ops);
    if (!r)
      return std::nullopt;
    at[bit] = r->isOne();
  }
  return BoolFunction{x, at[0], at[1]};
}

OpFoldResult ICmpOp::fold(FoldAdaptor a) {
  if (OpFoldResult r = foldByEval(*this, a.getOperands()))
    return r;
  if (getLhs() == getRhs())
    return evalFree(*this);
  std::optional<APInt> kr = constOf(a.getRhs()), kl = constOf(a.getLhs());
  if ((kr && kr->isZero() && isUnsignedBound(getPredicate(), true)) ||
      (kl && kl->isZero() && isUnsignedBound(getPredicate(), false)))
    return evalFree(*this);
  // a comparison of an i1 (or its extension) with a constant: a constant,
  // or the i1 itself
  if (std::optional<BoolFunction> f = icmpOfBool(*this, kl, kr)) {
    if (f->at0 == f->at1)
      return IntegerAttr::get(getType(), APInt(1, f->at0));
    if (f->at1)
      return f->x;
  }
  return {};
}

/// A location without its NameLoc names (the source positions stay): a
/// name is the name of one value, and the op that gets the location
/// computes another.
Location sea::withoutNames(Location loc) {
  if (auto n = dyn_cast<NameLoc>(loc))
    return withoutNames(n.getChildLoc());
  if (auto c = dyn_cast<CallSiteLoc>(loc))
    return CallSiteLoc::get(withoutNames(c.getCallee()),
                            withoutNames(c.getCaller()));
  if (auto f = dyn_cast<FusedLoc>(loc)) {
    SmallVector<Location> parts;
    for (Location l : f.getLocations())
      parts.push_back(withoutNames(l));
    return FusedLoc::get(loc.getContext(), parts, f.getMetadata());
  }
  return loc;
}

namespace {
/// `icmp P v, K` that is the negation of an i1 x (icmpOfBool: 1 at x = 0,
/// 0 at x = 1) -> `icmp ne x, true`, unless it is that already: one form
/// for every compare of x that negates it, so cse merges them. Not every
/// negation of x: `xor x, true` stays, or becomes the inverse comparison
/// when x is a single-use comparison (NegateCompare). `ne x, true` and not
/// `eq x, false`: the VC's term of it is `(not (= x #b1))`, over the atom
/// `(= x #b1)` that every use of x as a condition already has
/// (SeaOpSem::toBool); `(= x #b0)` would be a second atom of x.
struct BoolNegationForm : OpRewritePattern<ICmpOp> {
  using OpRewritePattern::OpRewritePattern;

  LogicalResult matchAndRewrite(ICmpOp op,
                                PatternRewriter &rewriter) const override {
    APInt k;
    std::optional<APInt> kl, kr;
    if (matchPattern(op.getLhs(), m_ConstantInt(&k)))
      kl = k;
    if (matchPattern(op.getRhs(), m_ConstantInt(&k)))
      kr = k;
    std::optional<BoolFunction> f = icmpOfBool(op, kl, kr);
    if (!f || !f->at0 || f->at1)
      return failure();
    if (op.getPredicate() == ICmpPredicate::ne && op.getLhs() == f->x && kr &&
        kr->isOne())
      return failure();
    Type i1 = op.getType();
    Value one = ConstOp::create(rewriter, op.getLoc(), i1,
                                IntegerAttr::get(i1, APInt(1, 1)));
    rewriter.replaceOpWithNewOp<ICmpOp>(op, ICmpPredicate::ne, f->x, one);
    return success();
  }
};

/// The predicate with the opposite truth value: !(a P b) = a P' b, for
/// every pair of bit-vectors (and of addresses, which compare as their
/// bits; addr.cmp ne is the negation of addr.cmp eq in the VC too).
ICmpPredicate inversePredicate(ICmpPredicate p) {
  switch (p) {
  case ICmpPredicate::eq:
    return ICmpPredicate::ne;
  case ICmpPredicate::ne:
    return ICmpPredicate::eq;
  case ICmpPredicate::slt:
    return ICmpPredicate::sge;
  case ICmpPredicate::sge:
    return ICmpPredicate::slt;
  case ICmpPredicate::sle:
    return ICmpPredicate::sgt;
  case ICmpPredicate::sgt:
    return ICmpPredicate::sle;
  case ICmpPredicate::ult:
    return ICmpPredicate::uge;
  case ICmpPredicate::uge:
    return ICmpPredicate::ult;
  case ICmpPredicate::ule:
    return ICmpPredicate::ugt;
  case ICmpPredicate::ugt:
    return ICmpPredicate::ule;
  }
  llvm_unreachable("unknown icmp predicate");
}

/// The location of the inverse comparison that replaces `xor c, true`:
/// the xor's when it has a source position (the exporter gives the negation
/// the position of the check it guards), else the comparison's source
/// position without its name. Never the comparison's name: that names c,
/// and a weak print or replay line naming c must not show the negation.
Location inverseCompareLoc(XorOp op, Operation *cmp) {
  if (op.getLoc()->findInstanceOf<FileLineColLoc>())
    return op.getLoc();
  return withoutNames(cmp->getLoc());
}

/// `xor c, true` with c an icmp / addr.cmp that has no other use -> the
/// inverse comparison, at the xor (location: inverseCompareLoc). One op
/// instead of two; a comparison with other uses stays (the inverse would
/// be a second comparison of the same operands).
struct NegateCompare : OpRewritePattern<XorOp> {
  using OpRewritePattern::OpRewritePattern;

  LogicalResult matchAndRewrite(XorOp op,
                                PatternRewriter &rewriter) const override {
    Operation *c = negatedSingleUseCompare(op);
    if (!c)
      return failure();
    if (auto cmp = dyn_cast<ICmpOp>(c)) {
      Value inv = ICmpOp::create(rewriter, inverseCompareLoc(op, cmp),
                                 inversePredicate(cmp.getPredicate()),
                                 cmp.getLhs(), cmp.getRhs());
      rewriter.replaceOp(op, inv);
      return success();
    }
    if (auto cmp = dyn_cast<AddrCmpOp>(c)) {
      Value inv = AddrCmpOp::create(rewriter, inverseCompareLoc(op, cmp),
                                    inversePredicate(cmp.getPredicate()),
                                    cmp.getLhs(), cmp.getRhs());
      rewriter.replaceOp(op, inv);
      return success();
    }
    return failure();
  }
};
} // namespace

void ICmpOp::getCanonicalizationPatterns(RewritePatternSet &patterns,
                                         MLIRContext *context) {
  patterns.add<BoolNegationForm>(context);
}

void XorOp::getCanonicalizationPatterns(RewritePatternSet &patterns,
                                        MLIRContext *context) {
  patterns.add<NegateCompare>(context);
}

/// The address `v` has in every execution: sea.segment (its base),
/// addr.add of a constant offset, addr.from_int of a constant, ptr.index
/// with constant indices whose promise holds; by evalPureOp. Reads the
/// defining ops (address ops have no folders: provenance), changes none.
static std::optional<APInt> constAddress(Value v, unsigned depth = 0) {
  Operation *def = v.getDefiningOp();
  if (!def || depth > 16 || def->getNumResults() != 1 ||
      !isa<SegmentOp, AddrAddOp, AddrFromIntOp, PtrIndexOp>(def))
    return std::nullopt;
  SmallVector<APInt> vals;
  for (Value o : def->getOperands()) {
    APInt k;
    if (isa<AddrType>(o.getType())) {
      std::optional<APInt> base = constAddress(o, depth + 1);
      if (!base)
        return std::nullopt;
      vals.push_back(*base);
    } else if (matchPattern(o, m_ConstantInt(&k))) {
      vals.push_back(k);
    } else {
      return std::nullopt;
    }
  }
  if (isa<PtrIndexOp>(def) &&
      brokenPtrIndexPromise(def, vals.front(), ArrayRef(vals).drop_front()))
    return std::nullopt;
  return evalPureOp(def, vals);
}

// The value is i1: no address is folded. Pointer equality is address
// equality (PtrSort.md D6) and ordered compares compare addresses; a
// segment's address is its base in the VC too (ADDR(obj) = base).
OpFoldResult AddrCmpOp::fold(FoldAdaptor) {
  if (getLhs() == getRhs())
    return evalFree(*this);
  std::optional<APInt> l = constAddress(getLhs()), r = constAddress(getRhs());
  if (!l || !r)
    return {};
  return evalAt(*this, {*l, *r});
}

#define SEA_EVAL_FOLDER(Op)                                                    \
  OpFoldResult Op::fold(FoldAdaptor a) {                                       \
    return foldByEval(*this, a.getOperands());                                 \
  }
SEA_EVAL_FOLDER(UDivOp)
SEA_EVAL_FOLDER(SDivOp)
SEA_EVAL_FOLDER(URemOp)
SEA_EVAL_FOLDER(SRemOp)
SEA_EVAL_FOLDER(LShrOp)
SEA_EVAL_FOLDER(AShrOp)
SEA_EVAL_FOLDER(ZExtOp)
SEA_EVAL_FOLDER(SExtOp)
SEA_EVAL_FOLDER(TruncOp)
SEA_EVAL_FOLDER(ConcatOp)
SEA_EVAL_FOLDER(ExtractOp)
SEA_EVAL_FOLDER(UMinOp)
SEA_EVAL_FOLDER(UMaxOp)
SEA_EVAL_FOLDER(SMinOp)
SEA_EVAL_FOLDER(SMaxOp)
SEA_EVAL_FOLDER(BSwapOp)
SEA_EVAL_FOLDER(CtPopOp)
SEA_EVAL_FOLDER(FShlOp)
SEA_EVAL_FOLDER(FShrOp)
SEA_EVAL_FOLDER(UAddOOp)
SEA_EVAL_FOLDER(SAddOOp)
SEA_EVAL_FOLDER(USubOOp)
SEA_EVAL_FOLDER(SSubOOp)
SEA_EVAL_FOLDER(UMulOOp)
SEA_EVAL_FOLDER(SMulOOp)
SEA_EVAL_FOLDER(SDivOOp)
SEA_EVAL_FOLDER(NegOOp)
#undef SEA_EVAL_FOLDER

OpFoldResult SelectOp::fold(FoldAdaptor a) {
  if (getTrueValue() == getFalseValue())
    return getTrueValue();
  // A constant condition selects an arm of any type (pointers, structs):
  // which one is evalPureOp's choice between the markers 1 and 0.
  auto c = dyn_cast_if_present<IntegerAttr>(a.getCondition());
  if (!c) {
    // `select x, t, f` of an i1 with constant arms is a function of x
    // (K8): its condition when it is 0 at x = 0 and 1 at x = 1
    auto t = dyn_cast_if_present<IntegerAttr>(a.getTrueValue());
    auto f = dyn_cast_if_present<IntegerAttr>(a.getFalseValue());
    if (!t || !f || !isI1(getResult()))
      return {};
    std::optional<APInt> at0 =
        evalPureOp(*this, {APInt(1, 0), t.getValue(), f.getValue()});
    std::optional<APInt> at1 =
        evalPureOp(*this, {APInt(1, 1), t.getValue(), f.getValue()});
    if (at0 && at1 && at0->isZero() && at1->isOne())
      return getCondition();
    return {};
  }
  std::optional<APInt> pick =
      evalPureOp(*this, {c.getValue(), APInt(1, 1), APInt(1, 0)});
  if (!pick)
    return {};
  return pick->isOne() ? getTrueValue() : getFalseValue();
}

Operation *SeaDialect::materializeConstant(OpBuilder &b, Attribute value,
                                           Type type, Location loc) {
  // a float constant (docs/design/FloatingPoint.md, 7.1 item 1)
  if (auto f = dyn_cast<FloatAttr>(value)) {
    if (!isSeaFloat(type) || f.getType() != type)
      return nullptr;
    return ConstOp::create(b, loc, type, f);
  }
  auto i = dyn_cast<IntegerAttr>(value);
  auto t = dyn_cast<IntegerType>(type);
  if (!i || !t || !t.isSignless() || i.getType() != t)
    return nullptr;
  return ConstOp::create(b, loc, t, i);
}

//===----------------------------------------------------------------------===//
// BoxAllOp (docs/design/BoxAll.md)
//===----------------------------------------------------------------------===//

// (%i, %j) = (0, 0) to (%n, %m) [step (1, 2)] [attributes {...}] { body }
ParseResult BoxAllOp::parse(OpAsmParser &parser, OperationState &result) {
  Builder &b = parser.getBuilder();
  Type i64 = b.getI64Type();
  SmallVector<OpAsmParser::Argument> ivs;
  if (parser.parseArgumentList(ivs, OpAsmParser::Delimiter::Paren) ||
      parser.parseEqual())
    return failure();
  auto parseInts = [&](SmallVectorImpl<int64_t> &out) {
    return parser.parseCommaSeparatedList(OpAsmParser::Delimiter::Paren,
                                          [&]() -> ParseResult {
                                            int64_t v;
                                            if (parser.parseInteger(v))
                                              return failure();
                                            out.push_back(v);
                                            return success();
                                          });
  };
  SmallVector<int64_t> lower, steps;
  SmallVector<OpAsmParser::UnresolvedOperand> upper;
  if (parseInts(lower) || parser.parseKeyword("to") ||
      parser.parseOperandList(upper, OpAsmParser::Delimiter::Paren) ||
      parser.resolveOperands(upper, i64, result.operands))
    return failure();
  if (succeeded(parser.parseOptionalKeyword("step"))) {
    if (parseInts(steps))
      return failure();
  } else {
    steps.assign(lower.size(), 1);
  }
  result.addAttribute(getLowerBoundsAttrName(result.name),
                      b.getDenseI64ArrayAttr(lower));
  result.addAttribute(getStepsAttrName(result.name),
                      b.getDenseI64ArrayAttr(steps));
  if (parser.parseOptionalAttrDictWithKeyword(result.attributes))
    return failure();
  for (OpAsmParser::Argument &a : ivs)
    a.type = i64;
  Region *body = result.addRegion();
  if (parser.parseRegion(*body, ivs))
    return failure();
  result.addTypes(b.getI1Type());
  return success();
}

void BoxAllOp::print(OpAsmPrinter &p) {
  p << " (";
  llvm::interleaveComma(getBodyBlock().getArguments(), p,
                        [&](BlockArgument a) { p.printOperand(a); });
  p << ") = (";
  llvm::interleaveComma(getLowerBounds(), p);
  p << ") to (" << getUpperBounds() << ")";
  if (llvm::any_of(getSteps(), [](int64_t s) { return s != 1; })) {
    p << " step (";
    llvm::interleaveComma(getSteps(), p);
    p << ")";
  }
  p.printOptionalAttrDictWithKeyword(
      (*this)->getAttrs(), {getLowerBoundsAttrName(), getStepsAttrName()});
  p << " ";
  p.printRegion(getBody(), /*printEntryBlockArgs=*/false);
}

Value BoxAllOp::getYielded() {
  return cast<YieldOp>(getBodyBlock().getTerminator()).getValue();
}

// Why `op` may not be in the body of `box` (empty: it may).
static std::string boxBodyRefusal(Operation *op, BoxAllOp box) {
  if (isa<YieldOp>(op))
    return op == &box.getBodyBlock().back() ? "" : "a sea.yield before the end";
  if (op->getNumRegions())
    return "a nested region";
  if (op->getNumSuccessors() || op->hasTrait<OpTrait::IsTerminator>())
    return "control flow";
  // a read of a region of a dialect lowered to sea (seaimp.load): its
  // lowering reads the memory before the box
  if (isa<BoxBodyReadOpInterface>(op))
    return "";
  if (!isa_and_nonnull<SeaDialect>(op->getDialect()))
    return "an op of another dialect";
  if (isa<SegmentOp, GlobalOp, FuncAddrOp>(op))
    return "an op that names an object (define it outside the box)";
  if (llvm::any_of(op->getResultTypes(), llvm::IsaPred<MemType>))
    return "a memory result (no stores, havocs or memories in a box)";
  if (!isMemoryEffectFree(op))
    return "an op with effects (store, nondet, assume, assert, allocation, "
           "print)";
  // a guard: no op of the body has a memory result (refused above), so a
  // memory operand is defined outside today; this keeps the load rule
  // explicit if that changes
  for (Value v : op->getOperands())
    if (isa<MemType>(v.getType()) &&
        box->isAncestor(v.getParentRegion()->getParentOp()))
      return "a load of memory defined in the box";
  return "";
}

LogicalResult BoxAllOp::verifyRegions() {
  unsigned n = getNumDims();
  if (n < 1 || n > kMaxDims)
    return emitOpError("needs 1 to ") << kMaxDims << " dimensions, got " << n;
  if (getLowerBounds().size() != n || getSteps().size() != n)
    return emitOpError("needs one lower bound, step and upper bound per "
                       "dimension");
  for (unsigned d = 0; d < n; ++d) {
    if (getLowerBounds()[d] < 0)
      return emitOpError("lower bound of dimension ")
             << d << " must be in [0, 2^63), got " << getLowerBounds()[d];
    if (getSteps()[d] < 1)
      return emitOpError("step of dimension ")
             << d << " must be in [1, 2^63), got " << getSteps()[d];
  }
  Block &body = getBodyBlock();
  if (body.getNumArguments() != n ||
      !llvm::all_of(body.getArgumentTypes(),
                    [](Type t) { return t.isInteger(64); }))
    return emitOpError("body needs one i64 argument per dimension");
  if (body.empty() || !isa<YieldOp>(body.back()))
    return emitOpError("body must end with sea.yield");
  if (!getYielded().getType().isInteger(1))
    return emitOpError("body must yield an i1");
  for (Operation &op : body)
    if (std::string why = boxBodyRefusal(&op, *this); !why.empty())
      return op.emitOpError("not allowed in a sea.box.all body: ") << why;
  return success();
}

//===----------------------------------------------------------------------===//
// BoxSetOp (docs/design/BoxSet.md)
//===----------------------------------------------------------------------===//

// %m0[%p] (%t) = 0 to %n [stride s] { body } [inplace] [tracked]
// [attributes {...}] : !mem
ParseResult BoxSetOp::parse(OpAsmParser &parser, OperationState &result) {
  Builder &b = parser.getBuilder();
  OpAsmParser::UnresolvedOperand mem, addr, count;
  OpAsmParser::Argument t;
  int64_t lo;
  SMLoc loAt;
  if (parser.parseOperand(mem) || parser.parseLSquare() ||
      parser.parseOperand(addr) || parser.parseRSquare() ||
      parser.parseLParen() || parser.parseArgument(t) || parser.parseRParen() ||
      parser.parseEqual() ||
      (loAt = parser.getCurrentLocation(), parser.parseInteger(lo)))
    return failure();
  if (lo != 0)
    return parser.emitError(loAt, "a sea.box.set index starts at 0");
  if (parser.parseKeyword("to") || parser.parseOperand(count))
    return failure();
  if (succeeded(parser.parseOptionalKeyword("stride"))) {
    int64_t s;
    if (parser.parseInteger(s))
      return failure();
    result.addAttribute(getStrideAttrName(result.name), b.getI64IntegerAttr(s));
  }
  t.type = b.getI64Type();
  Region *body = result.addRegion();
  if (parser.parseRegion(*body, {t}))
    return failure();
  if (succeeded(parser.parseOptionalKeyword("inplace")))
    result.addAttribute(getInplaceAttrName(result.name), b.getUnitAttr());
  if (succeeded(parser.parseOptionalKeyword("tracked")))
    result.addAttribute(getTrackedAttrName(result.name), b.getUnitAttr());
  Type memTy;
  if (parser.parseOptionalAttrDictWithKeyword(result.attributes) ||
      parser.parseColonType(memTy))
    return failure();
  auto mt = dyn_cast<MemType>(memTy);
  if (!mt)
    return parser.emitError(parser.getCurrentLocation(),
                            "sea.box.set needs a memory type");
  if (parser.resolveOperand(mem, mt, result.operands) ||
      parser.resolveOperand(addr, mt.getIndex(), result.operands) ||
      parser.resolveOperand(count, b.getI64Type(), result.operands))
    return failure();
  result.addTypes(mt);
  return success();
}

void BoxSetOp::print(OpAsmPrinter &p) {
  p << " " << getMem() << "[" << getAddr() << "] (";
  p.printOperand(getIndexArg());
  p << ") = 0 to " << getCount();
  if (getStride() != 1)
    p << " stride " << getStride();
  p << " ";
  p.printRegion(getBody(), /*printEntryBlockArgs=*/false);
  if (getInplace())
    p << " inplace";
  if (getTracked())
    p << " tracked";
  p.printOptionalAttrDictWithKeyword(
      (*this)->getAttrs(),
      {getStrideAttrName(), getInplaceAttrName(), getTrackedAttrName()});
  p << " : " << getMem().getType();
}

// sea.yield %v [attr-dict] [: type], the type printed unless i1
ParseResult YieldOp::parse(OpAsmParser &parser, OperationState &result) {
  OpAsmParser::UnresolvedOperand v;
  Type t = parser.getBuilder().getI1Type();
  if (parser.parseOperand(v) ||
      parser.parseOptionalAttrDict(result.attributes) ||
      (succeeded(parser.parseOptionalColon()) && parser.parseType(t)) ||
      parser.resolveOperand(v, t, result.operands))
    return failure();
  return success();
}

void YieldOp::print(OpAsmPrinter &p) {
  p << " " << getValue();
  p.printOptionalAttrDict((*this)->getAttrs());
  if (!getValue().getType().isInteger(1))
    p << " : " << getValue().getType();
}

Value BoxSetOp::getYielded() {
  return cast<YieldOp>(getBodyBlock().getTerminator()).getValue();
}

namespace sea {
std::string boxSetBodyRefusal(Operation *op) {
  if (isa<YieldOp>(op))
    return op == &op->getBlock()->back() ? "" : "a sea.yield before the end";
  if (!isa_and_nonnull<SeaDialect>(op->getDialect()))
    return "an op of another dialect";
  if (op->getNumRegions() || op->getNumSuccessors() ||
      op->hasTrait<OpTrait::IsTerminator>())
    return "control flow or a nested region";
  if (!isMemoryEffectFree(op))
    return "an op with effects (nondet, assume, assert, store, print)";
  if (op->getNumResults() != 1)
    return "an op without one result";
  // floats are bits (docs/design/FloatingPoint.md, 5.1)
  auto isValue = [](Type t) { return isa<IntegerType>(t) || isSeaFloat(t); };
  if (!llvm::all_of(op->getOperandTypes(), isValue) ||
      !llvm::all_of(op->getResultTypes(), isValue))
    return "a non-integer, non-float operand or result (a load, a pointer, "
           "address, key or struct op)";
  if (op->hasAttr("nsw") || op->hasAttr("nuw"))
    return "a no-wrap promise (nsw / nuw)";
  return "";
}
} // namespace sea

LogicalResult BoxSetOp::verifyRegions() {
  MemType mt = getMem().getType();
  if (mt.isWordLayout())
    return emitOpError("needs a memory of the exact or keyed layout, not a "
                       "word layout (box-set.layout)");
  uint64_t s = getStride();
  if (!llvm::isPowerOf2_64(s))
    return emitOpError("stride must be a power of two, got ")
           << s << " (box-set.stride)";
  if (llvm::Log2_64(s) > mt.getIndexWidth())
    return emitOpError("stride ") << s << " exceeds 2^" << mt.getIndexWidth()
                                  << ", the index space (box-set.stride)";
  Block &body = getBodyBlock();
  if (body.getNumArguments() != 1 ||
      !body.getArgument(0).getType().isInteger(64))
    return emitOpError("body needs one i64 argument");
  if (body.empty() || !isa<YieldOp>(body.back()))
    return emitOpError("body must end with sea.yield");
  if (getYielded().getType() != mt.getCell())
    return emitOpError("body must yield the memory's cell type ")
           << mt.getCell() << ", got " << getYielded().getType()
           << " (box-set.value-type)";
  for (Operation &op : body)
    if (std::string why = boxSetBodyRefusal(&op); !why.empty())
      return op.emitOpError("not allowed in a sea.box.set body: ")
             << why << " (box-set.body)";
  return success();
}

//===----------------------------------------------------------------------===//
// Pure loops (docs/design/PureLoops.md)
//===----------------------------------------------------------------------===//

namespace sea {
bool isMemConsumer(OpOperand &use) {
  Operation *owner = use.getOwner();
  if (!isa<MemType>(use.get().getType()))
    return false;
  // a nested loop consumes its state operands; its inputs are only read
  if (auto loop = dyn_cast<LoopOp>(owner))
    return use.getOperandNumber() < loop.getIterInit().size();
  if (owner->hasTrait<OpTrait::IsTerminator>())
    return true;
  // an update (store, memset, memmove's destination, memhavoc, mem.fill,
  // reset_modified) consumes its operand 0 and returns the next version
  return use.getOperandNumber() == 0 && owner->getNumResults() == 1 &&
         isa<MemType>(owner->getResult(0).getType());
}

Operation *findLoopOp(Operation *root) {
  Operation *found = nullptr;
  root->walk([&](LoopOp l) {
    found = l;
    return WalkResult::interrupt();
  });
  return found;
}
} // namespace sea

/// The blocks of `body` reachable from `from` (inclusive) along the
/// successors of the terminators (a nested loop's exits included).
static void reachableFrom(Block *from, llvm::SmallPtrSetImpl<Block *> &seen) {
  SmallVector<Block *> work{from};
  while (!work.empty()) {
    Block *b = work.pop_back_val();
    if (!seen.insert(b).second)
      continue;
    for (Block *s : b->getSuccessors())
      work.push_back(s);
  }
}

void sea::memConsumerReach(OpOperand &use,
                           llvm::SmallPtrSetImpl<Block *> &seen) {
  // a branch consumes the version on the edge that carries it only: reach
  // from that successor; an update or a nested loop's iter consumes it in
  // its own block
  Operation *c = use.getOwner();
  if (auto br = dyn_cast<BranchOpInterface>(c)) {
    if (std::optional<BlockArgument> a =
            br.getSuccessorBlockArgument(use.getOperandNumber()))
      reachableFrom(a->getOwner(), seen);
    return;
  }
  reachableFrom(c->getBlock(), seen);
}

bool sea::MemIteration::reaches(Block *from, Block *to) {
  if (from == to)
    return true;
  unsigned limit = topo(to);
  if (limit < topo(from))
    return false;
  if (auto it = reachCache.find({from, to}); it != reachCache.end())
    return it->second;
  // a DFS that never passes the target's number: an edge only goes up
  llvm::SmallPtrSet<Block *, 16> seen;
  SmallVector<Block *> work{from};
  bool found = false;
  while (!work.empty() && !found) {
    Block *x = work.pop_back_val();
    if (!seen.insert(x).second)
      continue;
    for (Block *s : x->getSuccessors()) {
      if (!follows(x, s) || topo(s) > limit)
        continue;
      if (s == to) {
        found = true;
        break;
      }
      work.push_back(s);
    }
  }
  reachCache[{from, to}] = found;
  return found;
}

std::optional<sea::MemIteration::Nested>
sea::MemIteration::nestedOf(OpOperand &use) {
  if (auto it = nestedCache.find(&use); it != nestedCache.end())
    return it->second;
  std::optional<Nested> n = nested(use);
  nestedCache[&use] = n;
  return n;
}

SmallVector<BlockArgument, 2> sea::MemIteration::forwardedTo(OpOperand &use) {
  if (std::optional<Nested> n = nestedOf(use))
    return n->passes;
  auto br = dyn_cast<BranchOpInterface>(use.getOwner());
  if (!br)
    return {};
  std::optional<BlockArgument> a =
      br.getSuccessorBlockArgument(use.getOperandNumber());
  if (!a || !follows(use.getOwner()->getBlock(), a->getOwner()))
    return {};
  return {*a};
}

sea::MemIteration::Pos sea::MemIteration::posOf(OpOperand &use) {
  Operation *o = use.getOwner();
  if (auto br = dyn_cast<BranchOpInterface>(o)) {
    unsigned n = use.getOperandNumber();
    for (unsigned i = 0, e = o->getNumSuccessors(); i < e; ++i) {
      OperandRange fw = br.getSuccessorOperands(i).getForwardedOperands();
      if (!fw.empty() && n >= fw.getBeginOperandIndex() &&
          n < fw.getBeginOperandIndex() + fw.size())
        return {o->getBlock(), o, int(i)};
    }
  }
  return {o->getBlock(), o, -1};
}

bool sea::MemIteration::le(const Pos &x, const Pos &y) {
  if (x.succ >= 0) {
    if (x.op == y.op && x.succ == y.succ)
      return true;
    Block *s = x.op->getSuccessor(x.succ);
    return follows(x.block, s) && reaches(s, y.block);
  }
  if (x.block == y.block)
    return y.succ >= 0 || x.op == y.op || x.op->isBeforeInBlock(y.op);
  return reaches(x.block, y.block);
}

// le against a fixed point q with its sets: `xIsQ` says which side q is
bool sea::MemIteration::le(const Pos &x, const Pos &y, const Around &q,
                           bool xIsQ) {
  if (x.op == y.op && x.succ == y.succ)
    return true;
  if (xIsQ) { // q <= y
    if (x.succ < 0 && x.block == y.block)
      return y.succ >= 0 || x.op->isBeforeInBlock(y.op);
    return q.after.contains(y.block);
  }
  // x <= q
  if (x.succ >= 0) {
    Block *s = x.op->getSuccessor(x.succ);
    return follows(x.block, s) && q.before.contains(s);
  }
  if (x.block == y.block)
    return y.succ >= 0 || x.op->isBeforeInBlock(y.op);
  return q.before.contains(x.block);
}

const sea::MemIteration::Around &sea::MemIteration::around(const Pos &q) {
  std::unique_ptr<Around> &slot = aroundCache[{q.op, q.succ}];
  if (slot)
    return *slot;
  slot = std::make_unique<Around>();
  // after: from the edge's successor, or from q's block
  SmallVector<Block *> work;
  if (q.succ >= 0) {
    Block *s = q.op->getSuccessor(q.succ);
    if (follows(q.block, s))
      work.push_back(s);
  } else {
    work.push_back(q.block);
  }
  while (!work.empty()) {
    Block *x = work.pop_back_val();
    if (!slot->after.insert(x).second)
      continue;
    for (Block *s : x->getSuccessors())
      if (follows(x, s))
        work.push_back(s);
  }
  // before: the blocks that reach q's block (q's block included)
  work.push_back(q.block);
  while (!work.empty()) {
    Block *x = work.pop_back_val();
    if (!slot->before.insert(x).second)
      continue;
    for (Block *p : x->getPredecessors())
      if (follows(p, x))
        work.push_back(p);
  }
  return *slot;
}

bool sea::MemIteration::inPlace(OpOperand &use) {
  Operation *o = use.getOwner();
  if (std::optional<Nested> n = nestedOf(use))
    return n->inPlace;
  return !o->hasTrait<OpTrait::IsTerminator>() && o->hasAttr("inplace");
}

SmallVector<OpOperand *, 4> sea::MemIteration::consumers(Value v) {
  SmallVector<OpOperand *, 4> out;
  for (OpOperand &use : v.getUses())
    if (isMemConsumer(use) && counts(use))
      out.push_back(&use);
  return out;
}

// `use` is an in-place update (a nested loop that updates in place
// included), or binds its version to a block argument one of whose
// consumers leads (on from the edge or the nested loop, every path
// continues)
bool sea::MemIteration::leads(OpOperand &use) {
  if (inPlace(use))
    return true;
  return llvm::any_of(forwardedTo(use),
                      [&](BlockArgument a) { return leadsValue(a); });
}

bool sea::MemIteration::leadsValue(Value v) {
  if (auto it = leadCache.find(v); it != leadCache.end())
    return it->second;
  // iterative post-order over the forwarding DAG (acyclic body); a value
  // is marked false while in progress (no cycle reaches it again)
  struct Frame {
    Value v;
    SmallVector<Value, 4> kids;
    unsigned i = 0;
    bool r = false;
  };
  auto frameOf = [&](Value x) {
    Frame f{x, {}, 0, false};
    for (OpOperand *c : consumers(x)) {
      if (inPlace(*c)) {
        f.r = true;
        break;
      }
      for (BlockArgument a : forwardedTo(*c))
        f.kids.push_back(a);
    }
    return f;
  };
  SmallVector<Frame> stack;
  leadCache[v] = false;
  stack.push_back(frameOf(v));
  while (!stack.empty()) {
    Frame &f = stack.back();
    if (f.r || f.i == f.kids.size()) {
      bool r = f.r;
      leadCache[f.v] = r;
      stack.pop_back();
      if (!stack.empty())
        stack.back().r |= r;
      continue;
    }
    Value k = f.kids[f.i++];
    if (auto it = leadCache.find(k); it != leadCache.end()) {
      f.r |= it->second;
      continue;
    }
    leadCache[k] = false;
    stack.push_back(frameOf(k));
  }
  return leadCache.lookup(v);
}

sea::MemIteration::Nested sea::MemIteration::nestedLoop(Operation *loop,
                                                        unsigned iterIndex) {
  Nested out;
  auto l = cast<LoopOp>(loop);
  if (l.getBody().empty() || iterIndex >= l.getIterInit().size())
    return out;
  llvm::DenseSet<Value> seen;
  llvm::SmallPtrSet<Value, 4> passed;
  SmallVector<Value> work{l.getHead().getArgument(iterIndex)};
  while (!work.empty()) {
    Value v = work.pop_back_val();
    if (!seen.insert(v).second)
      continue;
    for (OpOperand &use : v.getUses()) {
      if (!isMemConsumer(use))
        continue;
      Operation *o = use.getOwner();
      if (auto nx = dyn_cast<LoopNextOp>(o)) {
        // carried to the next iteration: the head argument at that index
        if (nx->getParentOp() == loop)
          work.push_back(l.getHead().getArgument(
              use.getOperandNumber() - nx.getValues().getBeginOperandIndex()));
        continue;
      }
      if (auto x = dyn_cast<LoopExitOp>(o)) {
        if (x->getParentOp() != loop)
          continue;
        unsigned k =
            use.getOperandNumber() - x.getValues().getBeginOperandIndex();
        BlockArgument a = l.getExits()[x.getExit()]->getArgument(k);
        if (passed.insert(a).second)
          out.passes.push_back(a);
        continue;
      }
      if (auto inner = dyn_cast<LoopOp>(o)) {
        // a deeper loop's iter operand: what it does, what it passes
        unsigned i =
            use.getOperandNumber() - inner.getIterInit().getBeginOperandIndex();
        Nested n = nestedLoop(inner, i);
        out.inPlace |= n.inPlace;
        for (BlockArgument a : n.passes)
          work.push_back(a);
        continue;
      }
      if (auto br = dyn_cast<BranchOpInterface>(o)) {
        if (std::optional<BlockArgument> a =
                br.getSuccessorBlockArgument(use.getOperandNumber()))
          work.push_back(*a);
        continue;
      }
      if (!o->hasTrait<OpTrait::IsTerminator>() && o->hasAttr("inplace"))
        out.inPlace = true;
    }
  }
  return out;
}

// a consumer at `q` of the version that an edge before `q` bound to `a`:
// a conflict if a consumer d of `a` (or of an argument it is forwarded to
// before q) on a path through `q` leads (d after q) or is in place (d
// before q). Each argument is visited once: the answer for (q, a) does
// not depend on the path that reached a
bool sea::MemIteration::conflictAfter(const Pos &q, Value a) {
  const Around &ar = around(q);
  llvm::DenseSet<Value> seen;
  SmallVector<Value> work{a};
  while (!work.empty()) {
    Value x = work.pop_back_val();
    if (!seen.insert(x).second)
      continue;
    for (OpOperand *d : consumers(x)) {
      Pos pd = posOf(*d);
      if (le(q, pd, ar, true) && leads(*d))
        return true;
      if (le(pd, q, ar, false)) {
        if (inPlace(*d))
          return true;
        for (BlockArgument f : forwardedTo(*d))
          work.push_back(f);
      }
    }
  }
  return false;
}

std::optional<sea::MemIteration::Conflict>
sea::MemIteration::findInPlaceConflict(ArrayRef<Block *> blocks) {
  auto check = [&](Value v) -> std::optional<Conflict> {
    if (!isa<MemType>(v.getType()))
      return std::nullopt;
    SmallVector<OpOperand *, 4> cs = consumers(v);
    if (cs.size() < 2)
      return std::nullopt;
    // a conflict needs a consumer c2 that leads (in place, or a version it
    // binds leads), ordered with another consumer: every case below asks
    // both, and conflictAfter finds a conflict only in a closure that
    // leads. Cheapest first: a consumer some other one may be ordered
    // with by the topological numbers alone (no walk), then the lead
    // (cached; plain-only versions, persistent forks of any size, stop
    // here), then the order: for many consumers through the leading one's
    // before / after sets (one walk), else one cached query per pair
    SmallVector<Pos, 4> ps;
    for (OpOperand *c : cs)
      ps.push_back(posOf(*c));
    // false: x surely runs after y on no path (y's block is numbered
    // below where x leads, or y is earlier in x's block)
    auto mayLe = [&](const Pos &x, const Pos &y) {
      if (x.op == y.op && x.succ == y.succ)
        return true;
      if (x.succ < 0 && x.block == y.block)
        return y.succ >= 0 || x.op->isBeforeInBlock(y.op);
      Block *from = x.succ >= 0 ? x.op->getSuccessor(x.succ) : x.block;
      return topo(y.block) >= topo(from);
    };
    bool bulk = cs.size() > 8;
    for (unsigned j = 0; j < cs.size(); ++j) {
      bool ordered = false;
      for (unsigned i = 0; i < cs.size() && !ordered; ++i)
        ordered = i != j && (mayLe(ps[i], ps[j]) || mayLe(ps[j], ps[i]));
      if (!ordered || !leads(*cs[j]))
        continue;
      const Around *ar = bulk ? &around(ps[j]) : nullptr;
      bool inPl = inPlace(*cs[j]);
      SmallVector<BlockArgument, 2> fw = forwardedTo(*cs[j]);
      for (unsigned i = 0; i < cs.size(); ++i) {
        if (i == j)
          continue;
        // c1 = cs[i] at q, c2 = cs[j] (leads): c1 before c2; or c2 before
        // c1 and c2 in place, or c2's forwarded version conflicts with c1
        const Pos &q = ps[i];
        if (!mayLe(q, ps[j]) && !mayLe(ps[j], q))
          continue;
        bool qBefore = ar ? le(q, ps[j], *ar, false) : le(q, ps[j]);
        if (qBefore)
          return Conflict{cs[j]->getOwner(), cs[i]->getOwner()};
        bool qAfter = ar ? le(ps[j], q, *ar, true) : le(ps[j], q);
        if (!qAfter)
          continue;
        bool bad = inPl;
        for (BlockArgument f : fw)
          bad = bad || conflictAfter(q, f);
        if (bad)
          return Conflict{cs[i]->getOwner(), cs[j]->getOwner()};
      }
    }
    return std::nullopt;
  };
  for (Block *b : blocks) {
    for (BlockArgument a : b->getArguments())
      if (std::optional<Conflict> c = check(a))
        return c;
    for (Operation &op : *b)
      for (Value r : op.getResults())
        if (std::optional<Conflict> c = check(r))
          return c;
  }
  return std::nullopt;
}

Operation *sea::MemIteration::earlierConsumer(OpOperand &use) {
  Pos p = posOf(use);
  for (OpOperand *c : consumers(use.get()))
    if (c->getOwner() != use.getOwner() && le(posOf(*c), p))
      return c->getOwner();
  return nullptr;
}

// Why `op` may not be in a summary region (inv, post) of a sea.loop
// (empty: it may). The rule makes Inv and Post_j pure and unable to fail
// (docs/design/PureLoops.md, "Formal semantics and summaries"): integer
// ops are total, and a load (a memory operand), a pointer op or a broken
// no-wrap promise could fail or block.
static std::string summaryOpRefusal(Operation *op) {
  if (isa<YieldOp>(op))
    return op == &op->getBlock()->back() ? "" : "a sea.yield before the end";
  return macroBodyRefusal(op);
}

static LogicalResult verifySummaryRegion(LoopOp loop, Region &r,
                                         ArrayRef<Type> want, StringRef what) {
  Block &b = r.front();
  if (b.getArgumentTypes() != want)
    return loop.emitOpError()
           << what << " region arguments must be "
           << (what == "inv" ? "the iter types followed by the ins "
                               "types"
                             : "the ins types, the iter types (the "
                               "initial state) and the exit's "
                               "argument types");
  if (b.empty() || !isa<YieldOp>(b.back()))
    return loop.emitOpError() << what << " region must end with sea.yield";
  if (!cast<YieldOp>(b.back()).getValue().getType().isInteger(1))
    return loop.emitOpError() << what << " region must yield an i1";
  for (Operation &op : b)
    if (std::string why = summaryOpRefusal(&op); !why.empty())
      return op.emitOpError("not allowed in a sea.loop summary (")
             << what << "): " << why;
  return success();
}

static ParseResult
parseLoopSummary(OpAsmParser &parser, Region &inv,
                 SmallVectorImpl<std::unique_ptr<Region>> &posts,
                 ArrayRef<Block *> exits) {
  if (failed(parser.parseOptionalKeyword("inv"))) {
    if (succeeded(parser.parseOptionalKeyword("post")))
      return parser.emitError(parser.getCurrentLocation(),
                              "a sea.loop `post` region needs an `inv`");
    return success();
  }
  if (parser.parseRegion(inv))
    return failure();
  for (size_t j = 0; j < exits.size(); ++j)
    posts.push_back(std::make_unique<Region>());
  int64_t last = -1;
  while (succeeded(parser.parseOptionalKeyword("post"))) {
    SMLoc at = parser.getCurrentLocation();
    int64_t j;
    if (parser.parseInteger(j))
      return failure();
    if (j < 0 || j >= int64_t(exits.size()))
      return parser.emitError(at, "post ")
             << j << ": the sea.loop has " << exits.size() << " exits";
    if (j <= last)
      return parser.emitError(at, "post regions must be in increasing exit "
                                  "order, one per exit");
    last = j;
    if (parser.parseRegion(*posts[j]))
      return failure();
  }
  return success();
}

static void printLoopSummary(OpAsmPrinter &p, Operation *, Region &inv,
                             MutableArrayRef<Region> posts, SuccessorRange) {
  if (inv.empty())
    return;
  p << "inv ";
  p.printRegion(inv, /*printEntryBlockArgs=*/true);
  for (auto [j, r] : llvm::enumerate(posts)) {
    if (r.empty())
      continue;
    p << " post " << j << " ";
    p.printRegion(r, /*printEntryBlockArgs=*/true);
  }
}

std::optional<sea::LoopMemoryViolation>
sea::loopMemoryViolation(Operation *loopOp) {
  auto loop = cast<LoopOp>(loopOp);
  // an input is only read
  for (BlockArgument a : loop.getInArgs())
    for (OpOperand &use : a.getUses())
      if (isMemConsumer(use))
        return LoopMemoryViolation{
            use.getOwner(),
            "consumes a memory input (`ins`) of its sea.loop; a memory the "
            "body updates must be state (`iter`)"};
  // numbers in topological order (the body is acyclic: the verifier checks
  // it before; on a cycle the answers are wrong, never endless)
  Region *body = &loop.getBody();
  llvm::DenseMap<Block *, unsigned> topoNum;
  {
    SmallVector<Block *> post;
    llvm::SmallPtrSet<Block *, 32> seen;
    for (Block &root : *body) {
      if (!seen.insert(&root).second)
        continue;
      SmallVector<std::pair<Block *, unsigned>> stack{{&root, 0}};
      while (!stack.empty()) {
        auto &[b, i] = stack.back();
        if (i == b->getNumSuccessors()) {
          post.push_back(b);
          stack.pop_back();
          continue;
        }
        Block *s = b->getSuccessor(i++);
        if (seen.insert(s).second)
          stack.push_back({s, 0});
      }
    }
    for (auto [i, b] : llvm::enumerate(llvm::reverse(post)))
      topoNum[b] = i;
  }
  // MemIteration keeps function_refs: the callables must outlive `it`
  auto counts = [&](OpOperand &use) {
    return use.getOwner()->getBlock()->getParent() == body;
  };
  auto topo = [&](Block *b) { return topoNum.lookup(b); };
  auto follows = [](Block *, Block *) { return true; };
  auto nested = [](OpOperand &use) -> std::optional<MemIteration::Nested> {
    auto l = dyn_cast<LoopOp>(use.getOwner());
    if (!l)
      return std::nullopt;
    return MemIteration::nestedLoop(
        l, use.getOperandNumber() - l.getIterInit().getBeginOperandIndex());
  };
  MemIteration it(counts, topo, follows, nested);

  // next / exit pass the last version: no consumer of the operand may run
  // before them on their path (plain consumers included)
  for (Block &b : *body) {
    Operation *t = b.getTerminator();
    if (!isa<LoopNextOp, LoopExitOp>(t))
      continue;
    llvm::SmallPtrSet<Value, 4> seenMem;
    for (OpOperand &use : t->getOpOperands()) {
      Value v = use.get();
      if (!isa<MemType>(v.getType()))
        continue;
      if (!seenMem.insert(v).second)
        return LoopMemoryViolation{t, "passes one memory version twice"};
      if (Operation *c = it.earlierConsumer(use))
        return LoopMemoryViolation{
            t,
            "passes a memory version that an earlier op consumed (not the "
            "last version on its path)",
            c, "consumed here"};
    }
  }
  // in place (Memory.md): a version an `inplace` update consumes has no
  // other consumer on its path, through block arguments that branches
  // and nested loops bind to it included
  SmallVector<Block *> blocks;
  for (Block &b : *body)
    blocks.push_back(&b);
  if (std::optional<MemIteration::Conflict> c =
          it.findInPlaceConflict(blocks)) {
    Operation *l = c->later;
    const char *what =
        l == c->earlier ? "passes one memory version twice, and a block "
                          "argument it binds is updated in place"
        : l->hasTrait<OpTrait::IsTerminator>()
            ? "passes a memory version that another consumer on its path "
              "also takes, and one of them updates it in place (Memory.md, "
              "\"In place\")"
            : "consumes a memory version that another consumer on its path "
              "also takes, and one of them updates it in place (Memory.md, "
              "\"In place\")";
    if (l == c->earlier)
      return LoopMemoryViolation{l, what};
    return LoopMemoryViolation{l, what, c->earlier, "also consumed here"};
  }
  return std::nullopt;
}

LogicalResult LoopOp::verifyRegions() {
  Block &head = getHead();
  SmallVector<Type> want(getIterInit().getTypes());
  llvm::append_range(want, getIns().getTypes());
  if (head.getArgumentTypes() != ArrayRef<Type>(want))
    return emitOpError("head arguments must be the iter types followed by "
                       "the ins types");

  // the summary (docs/design/PureLoops.md, "Formal semantics and
  // summaries"): Inv over (state, ins), Post_j over (ins, s0, v_j)
  if (!hasSummary()) {
    if (!getPosts().empty())
      return emitOpError("has post regions but no inv region");
  } else {
    if (getPosts().size() != getExits().size())
      return emitOpError("with a summary needs one post region (possibly "
                         "empty) per exit");
    if (failed(verifySummaryRegion(*this, getInv(), want, "inv")))
      return failure();
    for (unsigned j = 0, e = getExits().size(); j < e; ++j) {
      Region *post = getPost(j);
      if (!post)
        continue;
      SmallVector<Type> pw(getIns().getTypes());
      llvm::append_range(pw, getIterInit().getTypes());
      llvm::append_range(pw, getExits()[j]->getArgumentTypes());
      if (failed(verifySummaryRegion(*this, *post, pw,
                                     ("post " + Twine(j)).str())))
        return failure();
    }
  }
  for (Block &b : getBody())
    if (isa<YieldOp>(b.getTerminator()))
      return b.getTerminator()->emitOpError(
          "in a sea.loop body (the body ends with sea.loop.next or "
          "sea.loop.exit; sea.yield ends a summary region)");

  // object creation, sites with a context (nested loops included). A
  // global or segment names its object, made on first execution: also
  // refused, so the object table is the same before and after the loop
  WalkResult res = getBody().walk([&](Operation *op) {
    if (isa<AllocaOp, MallocOp, PtrNondetOp, GlobalOp, SegmentOp>(op)) {
      op->emitOpError("creates an object in a sea.loop body (not allowed "
                      "in the first slice: docs/design/PureLoops.md)");
      return WalkResult::interrupt();
    }
    if (auto site = dyn_cast<NondetSiteOpInterface>(op))
      if (site.getCtxAttr()) {
        op->emitOpError("site in a sea.loop body must not carry a ctx (its "
                        "context is computed when it runs)");
        return WalkResult::interrupt();
      }
    return WalkResult::advance();
  });
  if (res.wasInterrupted())
    return failure();

  // no CFG cycle in the body: the only way back to the head is
  // sea.loop.next (the head has no predecessors, an MLIR rule)
  {
    enum : char { White = 0, Grey, Black };
    llvm::DenseMap<Block *, char> color;
    for (Block &root : getBody()) {
      if (color.lookup(&root) != White)
        continue;
      SmallVector<std::pair<Block *, unsigned>> stack{{&root, 0}};
      color[&root] = Grey;
      while (!stack.empty()) {
        auto &[b, i] = stack.back();
        if (i == b->getNumSuccessors()) {
          color[b] = Black;
          stack.pop_back();
          continue;
        }
        Block *s = b->getSuccessor(i++);
        char c = color.lookup(s);
        if (c == Grey)
          return emitOpError("body has a CFG cycle (an inner loop must be a "
                             "nested sea.loop)");
        if (c == White) {
          color[s] = Grey;
          stack.push_back({s, 0});
        }
      }
    }
  }

  // memory (sea::loopMemoryViolation)
  if (std::optional<LoopMemoryViolation> v = loopMemoryViolation(*this)) {
    InFlightDiagnostic d = v->at->emitOpError(v->message);
    if (v->note)
      d.attachNote(v->note->getLoc()) << v->noteText;
    return d;
  }
  return success();
}

LogicalResult LoopOp::verify() {
  // float state, inputs and results are moves (docs/design/FloatingPoint.md,
  // "As implemented (numerics)", "As implemented (passes)"): the
  // interpreter and the passes over sea.loop carry them as any value
  // one memory version is not both state and input (in place, the input
  // would see the state's updates)
  llvm::SmallPtrSet<Value, 4> state;
  for (Value v : getIterInit())
    if (isa<MemType>(v.getType()) && !state.insert(v).second)
      return emitOpError("passes one memory version twice as state");
  llvm::SmallPtrSet<Value, 4> inputs;
  for (Value v : getIns()) {
    if (state.contains(v))
      return emitOpError("passes one memory version as state and as input");
    if (isa<MemType>(v.getType()) && !inputs.insert(v).second)
      return emitOpError("passes one memory version twice as input");
  }
  return success();
}

LogicalResult LoopNextOp::verify() {
  auto loop = cast<LoopOp>((*this)->getParentOp());
  if ((*this)->getParentRegion() != &loop.getBody())
    return emitOpError("only in the body of its sea.loop (not in a summary "
                       "region)");
  if (getValues().getTypes() != loop.getIterInit().getTypes())
    return emitOpError("operand types must be the sea.loop's iter types");
  return success();
}

LogicalResult LoopExitOp::verify() {
  auto loop = cast<LoopOp>((*this)->getParentOp());
  if ((*this)->getParentRegion() != &loop.getBody())
    return emitOpError("only in the body of its sea.loop (not in a summary "
                       "region)");
  uint64_t j = getExit();
  if (j >= loop.getExits().size())
    return emitOpError("exit ") << j << " out of range: the sea.loop has "
                                << loop.getExits().size() << " exits";
  Block *dest = loop.getExits()[j];
  if (getValues().getTypes() != dest->getArgumentTypes())
    return emitOpError("operand types must be the argument types of exit ")
           << j;
  return success();
}

//===----------------------------------------------------------------------===//
// Print ops (docs/design/Print.md)
//===----------------------------------------------------------------------===//

namespace sea {

bool isReachSiteMarker(Operation *op) {
  auto p = dyn_cast<PrintOp>(op);
  return p && p.getArgs().empty() && !p.getRef() && p->hasAttr(kReachSiteAttr);
}

Operation *createReachSiteMarker(OpBuilder &b, Location loc, StringRef of,
                                 Attribute site) {
  auto m = PrintOp::create(b, loc, ValueRange{}, b.getStringAttr(of),
                           StringAttr(), TypeAttr(), StringAttr(), ArrayAttr());
  m->setAttr(kReachSiteAttr, site);
  return m;
}

//===----------------------------------------------------------------------===//
// Stable block ids (kBlockIdsAttr)
//===----------------------------------------------------------------------===//

ArrayAttr blockIdsOf(Block *b) {
  if (!b || b->empty() || !b->back().hasTrait<OpTrait::IsTerminator>())
    return {};
  return b->getTerminator()->getAttrOfType<ArrayAttr>(kBlockIdsAttr);
}

void copyBlockIds(Block *from, Operation *to) {
  if (ArrayAttr ids = blockIdsOf(from))
    to->setAttr(kBlockIdsAttr, ids);
  if (!from || from->empty() || !from->back().hasTrait<OpTrait::IsTerminator>())
    return;
  if (Attribute name = from->getTerminator()->getAttr(kLoopNameAttr))
    to->setAttr(kLoopNameAttr, name);
}

ArrayAttr concatBlockIds(ArrayAttr a, ArrayAttr b) {
  if (!a)
    return b;
  if (!b)
    return a;
  SmallVector<Attribute> out(a.begin(), a.end());
  for (Attribute x : b)
    if (!llvm::is_contained(out, x))
      out.push_back(x);
  return ArrayAttr::get(a.getContext(), out);
}

unsigned countBlocksWithoutIds(ProgramOp program, Operation **first) {
  Region &body = program.getBody();
  if (body.empty())
    return 0;
  bool any = llvm::any_of(body, [](Block &b) { return bool(blockIdsOf(&b)); });
  if (!any)
    return 0;
  unsigned n = 0;
  llvm::SmallPtrSet<Block *, 16> seen;
  SmallVector<Block *> work{&body.front()};
  while (!work.empty()) {
    Block *b = work.pop_back_val();
    if (!seen.insert(b).second)
      continue;
    if (!blockIdsOf(b)) {
      if (!n && first)
        *first = b->empty() ? program.getOperation() : &b->back();
      ++n;
    }
    llvm::append_range(work, b->getSuccessors());
  }
  return n;
}

static void cfgBlocksOf(Region &r, SmallVectorImpl<Block *> &out) {
  for (Block &b : r) {
    out.push_back(&b);
    if (!b.empty())
      if (auto loop = dyn_cast<LoopOp>(b.back()))
        cfgBlocksOf(loop.getBody(), out);
  }
}

SmallVector<Block *> cfgBlocks(ProgramOp program) {
  SmallVector<Block *> out;
  cfgBlocksOf(program.getBody(), out);
  return out;
}

llvm::DenseMap<Block *, unsigned> cfgBlockIds(ProgramOp program) {
  llvm::DenseMap<Block *, unsigned> ids;
  for (auto [i, b] : llvm::enumerate(cfgBlocks(program)))
    ids[b] = i;
  return ids;
}

BlockIdNamer::BlockIdNamer(ProgramOp program) : ctx(program.getContext()) {
  for (Block &b : program.getBody())
    if (ArrayAttr ids = blockIdsOf(&b))
      for (Attribute x : ids)
        if (auto s = dyn_cast<StringAttr>(x))
          used.insert(s.getValue());
}

StringAttr BlockIdNamer::fresh(StringRef base) {
  std::string id = base.str();
  for (unsigned k = 1; used.contains(id); ++k)
    id = (base + "." + Twine(k)).str();
  used.insert(id);
  return StringAttr::get(ctx, id);
}

StringAttr BlockIdNamer::derive(Block *parent, StringRef role) {
  ArrayAttr ids = blockIdsOf(parent);
  if (!ids || ids.empty())
    return {};
  auto last = dyn_cast<StringAttr>(ids[ids.size() - 1]);
  if (!last)
    return {};
  std::string base = (last.getValue() + "." + role).str();
  std::string id;
  for (unsigned k = 0;; ++k) {
    id = base + std::to_string(k);
    if (!used.contains(id))
      break;
  }
  used.insert(id);
  return StringAttr::get(ctx, id);
}

ArrayAttr BlockIdNamer::splitTail(Block *tail) {
  ArrayAttr ids = blockIdsOf(tail);
  if (ids)
    set(tail->getTerminator(), derive(tail, "s"));
  return ids;
}

void BlockIdNamer::set(Operation *term, StringAttr id) {
  if (id)
    term->setAttr(kBlockIdsAttr, ArrayAttr::get(term->getContext(), {id}));
}

/// The negation sea-prune-edges makes of a merged assert whose continuation
/// is dead (J1): `sea.assume (xor P, true)` right before the marked
/// `sea.br` into the landing block (prints aside). Any use of that shape
/// counts: cse may merge J1's xor with an identical one before it, and
/// prunedAssertCond (Interpreter.cpp) still reads P through it.
static bool isPrunedAssertNegation(XorOp op) {
  for (Operation *u : op->getUsers()) {
    if (!isa<AssumeOp>(u))
      continue;
    Operation *next = nextNonPrintOp(u);
    auto n = next ? dyn_cast<NameLoc>(next->getLoc()) : NameLoc();
    // kMergedAssertLocName (Passes.h; the dialect does not depend on it)
    if (isa_and_present<BrOp>(next) && n &&
        n.getName().getValue() == "sea.assert")
      return true;
  }
  return false;
}

Operation *negatedSingleUseCompare(XorOp op) {
  if (!op.getResult().getType().isInteger(1))
    return nullptr;
  Value c;
  if (matchPattern(op.getRhs(), m_One()))
    c = op.getLhs();
  else if (matchPattern(op.getLhs(), m_One()))
    c = op.getRhs();
  else
    return nullptr;
  Operation *cmp = c.getDefiningOp();
  if (!isa_and_present<ICmpOp, AddrCmpOp>(cmp) || isPrunedAssertNegation(op))
    return nullptr;
  // the xor is its one use; strong prints aside (they show values and
  // change nothing, docs/design/Print.md: the query stays the same with
  // them, and the comparison stays for them)
  for (Operation *u : c.getUsers())
    if (u != op.getOperation() && !isPrintOp(u))
      return nullptr;
  return cmp;
}

bool isPrintOp(Operation *op) {
  return isa<PrintOp, PrintMemOp, PrintScopeOp, PrintEndOp>(op);
}

bool mayPrintStrong(Value v) {
  SmallVector<Value> work{v};
  DenseSet<Value> seen{v};
  while (!work.empty()) {
    Operation *d = work.pop_back_val().getDefiningOp();
    if (!d)
      continue;
    if (isa<BoxAllOp>(d))
      return false;
    if (isa<AndOp, OrOp>(d) && d->getResult(0).getType().isInteger(1))
      for (Value o : d->getOperands())
        if (seen.insert(o).second)
          work.push_back(o);
  }
  return true;
}

Operation *nextNonPrintOp(Operation *op) {
  Operation *n = op->getNextNode();
  while (n && isPrintOp(n))
    n = n->getNextNode();
  return n;
}

/// The name in a NameLoc at the top of `loc` (directly, or one of a fused
/// location's), except the marker sea-merge-asserts puts on branches.
static std::optional<std::string> nameLocName(Location loc) {
  auto of = [](Location l) -> std::optional<std::string> {
    if (auto n = dyn_cast<NameLoc>(l))
      if (n.getName().getValue() != "sea.assert")
        return n.getName().str();
    return std::nullopt;
  };
  if (auto r = of(loc))
    return r;
  if (auto f = dyn_cast<FusedLoc>(loc))
    for (Location l : f.getLocations())
      if (auto r = of(l))
        return r;
  return std::nullopt;
}

SmallVector<std::string, 2> printNamesOf(Value v) {
  SmallVector<std::string, 2> names;
  Location loc = v.getLoc();
  if (Operation *def = v.getDefiningOp()) {
    if (isa<NondetOp, StructNondetOp, PtrNondetOp, MemNondetOp, MemHavocOp>(
            def))
      names.push_back("nd." + siteKey(cast<NondetSiteOpInterface>(def)));
    if (def->getNumResults() != 1)
      return names;
    loc = def->getLoc();
  }
  if (std::optional<std::string> n = nameLocName(loc))
    names.insert(names.begin(), *n);
  return names;
}

std::optional<std::string> printNameOf(Value v) {
  SmallVector<std::string, 2> names = printNamesOf(v);
  if (names.empty())
    return std::nullopt;
  return names.front();
}

/// The value formats of sea.print / sea.print.mem (and `hexdump`, for
/// print.mem of bytes).
static bool isPrintFormat(StringRef f) {
  return llvm::is_contained(
      ArrayRef<StringRef>{"auto", "u", "s", "x", "b", "c", "bits"}, f);
}

/// A register value type a print can show.
static bool isPrintable(Type t) {
  if (isSeaFloat(t))
    return true;
  if (isa<IntegerType>(t))
    return cast<IntegerType>(t).isSignless();
  if (isa<AddrType, PtrType>(t))
    return true;
  if (auto st = dyn_cast<StructType>(t))
    return llvm::all_of(st.getFields(), isPrintable);
  return false;
}

LogicalResult PrintOp::verify() {
  if (getTag().empty())
    return emitOpError("the tag must not be empty");
  if (getRef() && isStrong())
    return emitOpError("a print is weak (a name) or strong (operands), not "
                       "both");
  if (getRef() && !getType())
    return emitOpError("a value name needs its type");
  if (getRef() && getRef()->empty())
    return emitOpError("the value name must not be empty");
  Type t = getShownType();
  if (!getRef() && !isStrong()) {
    if (getType() || getFmt() || getNames())
      return emitOpError("type / fmt / names need a value");
    return success();
  }
  if (isStrong()) {
    if (getType()) {
      // the leaves of a struct (sea-scalarize-structs)
      auto st = dyn_cast<StructType>(*getType());
      if (!st)
        return emitOpError("a strong print with a type shows a struct by "
                           "its leaves");
      if (getArgs().size() != st.getNumLeaves())
        return emitOpError("expected ")
               << st.getNumLeaves() << " leaves, got " << getArgs().size();
    } else if (getArgs().size() != 1) {
      return emitOpError("several operands need the struct type they are the "
                         "leaves of");
    }
  }
  if (!isPrintable(t))
    return emitOpError("cannot print a value of type ") << t;
  if (auto f = getFmt()) {
    if (!isPrintFormat(*f))
      return emitOpError("unknown format '") << *f << "'";
    if (*f != "auto" && !isa<IntegerType, StructType>(t))
      return emitOpError("format '") << *f << "' needs an integer";
  }
  if (auto names = getNames()) {
    auto st = dyn_cast<StructType>(t);
    if (!st)
      return emitOpError("names need a struct type");
    if (names->size() != st.getNumLeaves())
      return emitOpError("expected ")
             << st.getNumLeaves() << " names, got " << names->size();
  }
  return success();
}

// sea.print "tag"
// sea.print "tag" = "name" : type attr-dict
// sea.print "tag" %a, %b : type, type attr-dict
ParseResult PrintOp::parse(OpAsmParser &parser, OperationState &result) {
  StringAttr tag;
  if (parser.parseAttribute(tag, parser.getBuilder().getNoneType(), "tag",
                            result.attributes))
    return failure();
  if (succeeded(parser.parseOptionalEqual())) {
    StringAttr ref;
    Type t;
    if (parser.parseAttribute(ref, parser.getBuilder().getNoneType(), "ref",
                              result.attributes) ||
        parser.parseColonType(t))
      return failure();
    result.addAttribute("type", TypeAttr::get(t));
  } else {
    SmallVector<OpAsmParser::UnresolvedOperand> ops;
    SmallVector<Type> types;
    if (parser.parseOperandList(ops))
      return failure();
    if (!ops.empty() && (parser.parseColonTypeList(types) ||
                         parser.resolveOperands(ops, types, parser.getNameLoc(),
                                                result.operands)))
      return failure();
  }
  return parser.parseOptionalAttrDict(result.attributes);
}

void PrintOp::print(OpAsmPrinter &p) {
  p << " ";
  p.printAttributeWithoutType(getTagAttr());
  SmallVector<StringRef> elided{"tag"};
  if (getRef()) {
    p << " = ";
    p.printAttributeWithoutType(getRefAttr());
    p << " : " << *getType();
    elided.append({"ref", "type"});
  } else if (isStrong()) {
    p << " " << getArgs() << " : " << getArgs().getTypes();
  }
  p.printOptionalAttrDict((*this)->getAttrs(), elided);
}

LogicalResult verifyPrintMemShape(Operation *op, StringRef tag, Type t,
                                  std::optional<StringRef> fmt) {
  if (tag.empty())
    return op->emitOpError("the tag must not be empty");
  if (auto it = dyn_cast<IntegerType>(t)) {
    if (!it.isSignless() || it.getWidth() % 8 != 0)
      return op->emitOpError("the element must be whole bytes, got ") << t;
  } else if (!isa<AddrType, PtrType>(t)) {
    return op->emitOpError("the element must be an integer or a pointer, got ")
           << t;
  }
  if (fmt) {
    if (*fmt == "hexdump") {
      if (!t.isInteger(8))
        return op->emitOpError("hexdump reads bytes (type i8)");
    } else if (!isPrintFormat(*fmt)) {
      return op->emitOpError("unknown format '") << *fmt << "'";
    } else if (*fmt != "auto" && !isa<IntegerType>(t)) {
      return op->emitOpError("format '") << *fmt << "' needs an integer";
    }
  }
  return success();
}

LogicalResult PrintMemOp::verify() {
  if (failed(verifyPrintMemShape(*this, getTag(), getType(), getFmt())))
    return failure();
  if (isStrong()) {
    if (getMem() || getAddr() || getCountRef())
      return emitOpError("a print is weak (names) or strong (operands), not "
                         "both");
    if (getArgs().size() < 2 || getArgs().size() > 3)
      return emitOpError("expected a memory, an address and an optional "
                         "count");
    auto mt = dyn_cast<MemType>(getArgs()[0].getType());
    if (!mt)
      return emitOpError("the first operand must be a memory");
    if (getArgs()[1].getType() != mt.getIndex())
      return emitOpError("the address must index the memory");
    if (getCountValue()) {
      if (!isa<IntegerType>(getCountValue().getType()))
        return emitOpError("the count must be an integer");
      if (getCount())
        return emitOpError("count and a count operand exclude each other");
    }
    return success();
  }
  if (!getMem() || !getAddr() || getMem()->empty() || getAddr()->empty())
    return emitOpError("a weak print.mem needs memory and address names");
  if (getCount() && getCountRef())
    return emitOpError("count and count_ref exclude each other");
  if (getCountRef() && getCountRef()->empty())
    return emitOpError("the count name must not be empty");
  return success();
}

// sea.print.mem "tag" = "mem"["addr"] : type attr-dict
// sea.print.mem "tag" %m[%p] (, %n)? : memtype (, ntype)? -> type attr-dict
ParseResult PrintMemOp::parse(OpAsmParser &parser, OperationState &result) {
  StringAttr tag;
  if (parser.parseAttribute(tag, parser.getBuilder().getNoneType(), "tag",
                            result.attributes))
    return failure();
  Type t;
  if (succeeded(parser.parseOptionalEqual())) {
    StringAttr mem, addr;
    if (parser.parseAttribute(mem, parser.getBuilder().getNoneType(), "mem",
                              result.attributes) ||
        parser.parseLSquare() ||
        parser.parseAttribute(addr, parser.getBuilder().getNoneType(), "addr",
                              result.attributes) ||
        parser.parseRSquare() || parser.parseColonType(t))
      return failure();
  } else {
    OpAsmParser::UnresolvedOperand m, a, n;
    bool hasCount = false;
    Type mt, nt;
    if (parser.parseOperand(m) || parser.parseLSquare() ||
        parser.parseOperand(a) || parser.parseRSquare())
      return failure();
    if (succeeded(parser.parseOptionalComma())) {
      hasCount = true;
      if (parser.parseOperand(n))
        return failure();
    }
    if (parser.parseColonType(mt))
      return failure();
    if (hasCount && (parser.parseComma() || parser.parseType(nt)))
      return failure();
    if (parser.parseArrow() || parser.parseType(t))
      return failure();
    auto memTy = dyn_cast<MemType>(mt);
    if (!memTy)
      return parser.emitError(parser.getNameLoc(), "expected a memory type");
    if (parser.resolveOperand(m, mt, result.operands) ||
        parser.resolveOperand(a, memTy.getIndex(), result.operands) ||
        (hasCount && parser.resolveOperand(n, nt, result.operands)))
      return failure();
  }
  result.addAttribute("type", TypeAttr::get(t));
  return parser.parseOptionalAttrDict(result.attributes);
}

void PrintMemOp::print(OpAsmPrinter &p) {
  p << " ";
  p.printAttributeWithoutType(getTagAttr());
  SmallVector<StringRef> elided{"tag", "type"};
  if (!isStrong()) {
    p << " = ";
    p.printAttributeWithoutType(getMemAttr());
    p << "[";
    p.printAttributeWithoutType(getAddrAttr());
    p << "] : " << getType();
    elided.append({"mem", "addr"});
  } else {
    p << " " << getMemValue() << "[" << getAddrValue() << "]";
    if (Value n = getCountValue())
      p << ", " << n;
    p << " : " << getMemValue().getType();
    if (Value n = getCountValue())
      p << ", " << n.getType();
    p << " -> " << getType();
  }
  p.printOptionalAttrDict((*this)->getAttrs(), elided);
}

LogicalResult PrintScopeOp::verify() {
  if (getTag().empty())
    return emitOpError("the tag must not be empty");
  return success();
}

LogicalResult PrintEndOp::verify() {
  if (getTag().empty())
    return emitOpError("the tag must not be empty");
  return success();
}

} // namespace sea

//===----------------------------------------------------------------------===//
// Macros: sea.func, sea.call, sea.return (docs/design/PureFunctions.md)
//===----------------------------------------------------------------------===//

std::string sea::macroBodyRefusal(Operation *op) {
  if (!isa_and_nonnull<SeaDialect>(op->getDialect()))
    return "an op of another dialect";
  if (op->getNumRegions() || op->getNumSuccessors() ||
      op->hasTrait<OpTrait::IsTerminator>())
    return "control flow or a nested region";
  if (!isMemoryEffectFree(op))
    return "an op with effects (nondet, assume, assert, store, print)";
  // floats are bits (docs/design/FloatingPoint.md, 5.1); the sea.fp ops
  // are total, so a call still cannot fail
  auto isValue = [](Type t) { return isa<IntegerType>(t) || isSeaFloat(t); };
  if (!llvm::all_of(op->getOperandTypes(), isValue) ||
      !llvm::all_of(op->getResultTypes(), isValue))
    return "a non-integer, non-float operand or result (memory, pointer, "
           "address or struct: a load or pointer op could fail)";
  if (op->hasAttr("nsw") || op->hasAttr("nuw"))
    return "a no-wrap promise (nsw / nuw)";
  return "";
}

ParseResult FuncOp::parse(OpAsmParser &parser, OperationState &result) {
  auto buildFuncType =
      [](Builder &b, ArrayRef<Type> args, ArrayRef<Type> results,
         function_interface_impl::VariadicFlag,
         std::string &) { return b.getFunctionType(args, results); };
  return function_interface_impl::parseFunctionOp(
      parser, result, /*allowVariadic=*/false,
      getFunctionTypeAttrName(result.name), buildFuncType,
      getArgAttrsAttrName(result.name), getResAttrsAttrName(result.name));
}

void FuncOp::print(OpAsmPrinter &p) {
  function_interface_impl::printFunctionOp(
      p, *this, /*isVariadic=*/false, getFunctionTypeAttrName(),
      getArgAttrsAttrName(), getResAttrsAttrName());
}

LogicalResult FuncOp::verify() {
  auto isValue = [](Type t) { return t.isSignlessInteger() || isSeaFloat(t); };
  const bool uf = (*this)->hasAttr(kUfAttrName);
  if (!llvm::all_of(getArgumentTypes(), isValue) ||
      !llvm::all_of(getResultTypes(), isValue))
    return emitOpError("@")
           << getSymName()
           << ": arguments and results must be signless integers or floats "
              "(f64, f32, f16, bf16); a pointer, memory or struct is not "
              "allowed. Pass a pointer as its integer value (sea.ptr.to_int "
              "of a !sea.ptr, sea.addr.to_int of a !sea.addr) ("
           << (uf ? "uf.signature" : "func.signature") << ")";
  if (getResultTypes().empty())
    return emitOpError("@")
           << getSymName()
           << " needs at least one result: a macro is a value, and so is a "
              "sea.uf's application (func.result)";
  if (isExternal() && isPublic()) {
    if (uf)
      return emitOpError("@")
             << getSymName()
             << " is an uninterpreted function (sea.uf), which must be "
                "private: write `sea.func private @"
             << getSymName() << "` (uf.visibility)";
    return emitOpError("@")
           << getSymName()
           << " is a declaration (no body), which must be private: write "
              "`sea.func private`, and give the definition in a side file "
              "passed with --link, or add `attributes {sea.uf}` to leave it "
              "an uninterpreted function (func.visibility)";
  }
  return success();
}

LogicalResult FuncOp::verifyRegions() {
  if (isExternal()) // a declaration (its visibility: SymbolOpInterface)
    return success();
  Block &b = getBody().front();
  if (b.empty() || !isa<ReturnOp>(b.back()))
    return emitOpError("body must end with sea.return (one block, no "
                       "control flow)");
  for (Operation &op : b.without_terminator()) {
    if (std::string why = macroBodyRefusal(&op); !why.empty())
      return op.emitOpError("not allowed in a sea.func body: ") << why;
  }
  return success();
}

LogicalResult ReturnOp::verify() {
  auto fn = cast<FuncOp>((*this)->getParentOp());
  if (getValues().getTypes() != fn.getResultTypes())
    return emitOpError("operand types must be the result types of the "
                       "enclosing sea.func");
  return success();
}

/// True if a call in \p from's body reaches \p target (\p from included),
/// through the macros of the nearest symbol table.
static bool callsReach(FuncOp from, FuncOp target,
                       SymbolTableCollection &symbolTable,
                       llvm::SmallPtrSetImpl<Operation *> &seen) {
  if (from == target)
    return true;
  if (!seen.insert(from).second || from.isExternal())
    return false;
  WalkResult r = from.walk([&](CallOp call) {
    auto callee =
        symbolTable.lookupNearestSymbolFrom<FuncOp>(call, call.getCalleeAttr());
    if (callee && callsReach(callee, target, symbolTable, seen))
      return WalkResult::interrupt();
    return WalkResult::advance();
  });
  return r.wasInterrupted();
}

LogicalResult CallOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  Operation *sym = symbolTable.lookupNearestSymbolFrom(*this, getCalleeAttr());
  if (!sym)
    return emitOpError("no sea.func named ") << getCalleeAttr();
  auto fn = dyn_cast<FuncOp>(sym);
  if (!fn)
    return emitOpError() << getCalleeAttr() << " is no sea.func";
  if (getOperandTypes() != fn.getArgumentTypes() ||
      getResultTypes() != fn.getResultTypes())
    return emitOpError("operand and result types must be the signature of ")
           << getCalleeAttr();
  // no recursion (docs/design/PureFunctions.md, D5): a call in a macro
  // whose callee reaches that macro again
  if (auto self = (*this)->getParentOfType<FuncOp>()) {
    llvm::SmallPtrSet<Operation *, 8> seen;
    if (callsReach(fn, self, symbolTable, seen))
      return emitOpError("recursive call of ")
             << self.getSymNameAttr()
             << " (call.recursive: a macro has no recursion)";
  }
  return success();
}

//===----------------------------------------------------------------------===//
// Lemmas: sea.lemma, sea.lemma.end, sea.apply (docs/design/Lemmas.md)
//===----------------------------------------------------------------------===//

Value LemmaOp::getPreValue() {
  return cast<YieldOp>(getPre().front().getTerminator()).getValue();
}

Value LemmaOp::getPostValue() {
  return cast<YieldOp>(getPost().front().getTerminator()).getValue();
}

Value LemmaOp::getGuardValue() {
  if (getGuard().empty())
    return Value();
  return cast<YieldOp>(getGuard().front().getTerminator()).getValue();
}

bool LemmaOp::requiresIsTrue() {
  auto y = dyn_cast<YieldOp>(getPre().front().getTerminator());
  return y && matchPattern(y.getValue(), m_One());
}

SmallVector<Region *, 3> LemmaOp::getFormulaRegions() {
  SmallVector<Region *, 3> rs{&getPre()};
  if (!getGuard().empty())
    rs.push_back(&getGuard());
  rs.push_back(&getPost());
  return rs;
}

LogicalResult LemmaOp::verify() {
  // an axiom has no obligation, so nothing for an engine to prove
  // (docs/design/UninterpretedFunctions.md, 9.1); a trigger is an axiom's
  if (getAxiom() && (getEngine() || getZ3Params()))
    return emitOpError("an axiom has no obligation: engine and z3_params "
                       "are for a lemma's proof (lemma.axiom-engine)");
  if (getTrigger() && !getAxiom())
    return emitOpError("trigger on a lemma that is no axiom: only axioms are "
                       "instantiated (lemma.trigger)");
  // the guard of a fact; a theorem's guard is its requires (no use of a
  // second one yet: docs/design/Lemmas.md, "Axioms")
  if (!getGuard().empty() && !getAxiom())
    return emitOpError("`when` on a lemma that is no axiom: a theorem's "
                       "condition is its requires (lemma.when-theorem)");
  // the solvers sea-vc runs (docs/design/LemmaJobs.md, section 5)
  std::optional<StringRef> engine = getEngine();
  if (engine && !llvm::is_contained({"z3", "yices", "bitwuzla"}, *engine))
    return emitOpError("engine '")
           << *engine << "' is not z3, yices or bitwuzla (lemma.engine)";
  if (engine && *engine != "z3" && getZ3Params())
    return emitOpError("z3_params with engine '")
           << *engine
           << "': z3 parameters are for a lemma that z3 proves (no engine, "
              "or engine \"z3\") (lemma.engine-params)";
  if (std::optional<ArrayAttr> ps = getZ3Params())
    for (Attribute a : *ps) {
      StringRef kv = cast<StringAttr>(a).getValue();
      auto [k, v] = kv.split('=');
      // one parameter per entry: sea-vc's --z3-param splits at commas
      if (!kv.contains('=') || k.trim().empty() || v.trim().empty() ||
          kv.contains(','))
        return emitOpError("z3_params entry '")
               << kv << "' is not one key=value (lemma.z3-params)";
    }
  return success();
}

/// requires / when / ensures: one block of pure integer ops ending in sea.yield
/// of an i1 (the rule of a sea.func body).
static LogicalResult verifyLemmaFormula(LemmaOp lemma, Region &r,
                                        StringRef what) {
  Block &b = r.front();
  auto y = dyn_cast<YieldOp>(b.getTerminator());
  if (!y || !y.getValue().getType().isInteger(1))
    return lemma.emitOpError()
           << what << " must end with sea.yield of an i1 (lemma.region)";
  for (Operation &op : b.without_terminator())
    if (std::string why = macroBodyRefusal(&op); !why.empty())
      return op.emitOpError("not allowed in a sea.lemma ")
             << what << ": " << why << " (lemma.op)";
  return success();
}

/// Why \p op may not be in a lemma body (empty: it may).
static std::string lemmaBodyRefusal(Operation *op) {
  if (isa<AssertOp, ApplyOp, BrOp, CondBrOp, LemmaEndOp>(op))
    return "";
  if (isa<AssumeOp, UnreachableOp>(op))
    return "an assume or unreachable would weaken the obligation (the "
           "body must prove ensures for every argument that meets requires)";
  if (isa<YieldOp>(op))
    return "sea.yield ends requires / ensures; a proof path ends with "
           "sea.lemma.end";
  return macroBodyRefusal(op);
}

LogicalResult LemmaOp::verifyRegions() {
  TypeRange args = getArgumentTypes();
  // floats are bits (docs/design/FloatingPoint.md, 5.1)
  auto isValue = [](Type t) { return t.isSignlessInteger() || isSeaFloat(t); };
  if (!llvm::all_of(args, isValue))
    return emitOpError(
        "arguments must be signless integers or floats (f64, "
        "f32, f16, bf16) (a lemma is a fact over values; memory, "
        "pointers and structs are not supported) "
        "(lemma.signature)");
  // an axiom has no body (docs/design/UninterpretedFunctions.md, 9.1);
  // every other lemma has one
  if (getAxiom() != getBody().empty())
    return emitOpError(getAxiom()
                           ? "an axiom has no body: it is not proved "
                             "(lemma.region)"
                           : "a lemma has a body (a lemma without one is "
                             "an axiom: mark it `axiom`) (lemma.region)");
  if (!getGuard().empty() && !getGuard().hasOneBlock())
    return emitOpError("when must be one block ending in sea.yield of an "
                       "i1 (lemma.region)");
  if ((!getAxiom() && getBody().front().getArgumentTypes() != args) ||
      getPost().front().getArgumentTypes() != args ||
      (!getGuard().empty() && getGuard().front().getArgumentTypes() != args))
    return emitOpError("requires, when, body and ensures must have the same "
                       "arguments (lemma.signature)");
  if (failed(verifyLemmaFormula(*this, getPre(), "requires")) ||
      (!getGuard().empty() &&
       failed(verifyLemmaFormula(*this, getGuard(), "when"))) ||
      failed(verifyLemmaFormula(*this, getPost(), "ensures")))
    return failure();
  if (getTrigger() && !triggerOf(*this))
    return emitOpError(
        "trigger: requires / when / ensures must have an application of "
        "exactly one uninterpreted function whose operands are the axiom's "
        "arguments in order (the unary trigger; "
        "docs/design/UninterpretedFunctions.md, 9.4) (lemma.trigger)");
  // a trigger instantiates the axiom at every application of its function,
  // where no one established a requires: the condition of the fact
  // belongs in `when` (docs/design/Lemmas.md, "Axioms")
  if (getTrigger() && !requiresIsTrue())
    return emitOpError(
        "trigger on an axiom whose requires is not the constant true: a "
        "trigger instance is made at every application of its function, "
        "where nothing establishes the requires; state the condition of "
        "the fact as its guard, `when` (lemma.trigger-requires)");
  if (getAxiom())
    return success();
  for (Block &b : getBody()) {
    if (!isa<BrOp, CondBrOp, LemmaEndOp>(b.getTerminator()))
      return b.getTerminator()->emitOpError(
          "a sea.lemma body block must end with sea.br, sea.cond_br or "
          "sea.lemma.end (lemma.region)");
    for (Type t : b.getArgumentTypes())
      if (!isValue(t))
        return emitOpError("body block arguments must be signless integers "
                           "or floats (lemma.signature)");
    for (Operation &op : b) {
      if (std::string why = lemmaBodyRefusal(&op); !why.empty())
        return op.emitOpError("not allowed in a sea.lemma body: ")
               << why << " (lemma.op)";
      // a guide's name is its label, lemma.<L>.<label> once lowered
      // (sea-lower-lemmas): the labels the lowering gives its own checks
      // are reserved, so that a name says which check it is
      if (auto a = dyn_cast<AssertOp>(op))
        if (auto n = dyn_cast<NameLoc>(a.getLoc())) {
          StringRef l = n.getName().getValue();
          StringRef digits = l;
          const bool numbered =
              digits.consume_front("assert") && !digits.empty() &&
              llvm::all_of(digits, [](char c) { return c >= '0' && c <= '9'; });
          if (l == "ensures" || l == "requires" || l.starts_with("apply.") ||
              numbered)
            // on the lemma: a guide's location is often its name alone
            return emitOpError("guide label '")
                   << l
                   << "' is reserved: the lowering names its own checks "
                      "ensures, requires, apply.<K>.* and assert<i> "
                      "(lemma.label)";
        }
    }
  }
  // no CFG cycle: a proof path is finite (and the VC needs no unrolling)
  llvm::DenseMap<Block *, int> color; // 1: on the stack, 2: done
  std::function<bool(Block *)> cyclic = [&](Block *b) {
    color[b] = 1;
    for (Block *s : b->getSuccessors()) {
      int c = color.lookup(s);
      if (c == 1 || (c == 0 && cyclic(s)))
        return true;
    }
    color[b] = 2;
    return false;
  };
  if (cyclic(&getBody().front()))
    return emitOpError("the body has a CFG cycle; a proof is loop-free "
                       "(lemma.body-cycle)");
  return success();
}

LogicalResult ApplyOp::verify() {
  Operation *parent = (*this)->getParentOp();
  if (isa<ProgramOp>(parent))
    return success();
  if (auto l = dyn_cast<LemmaOp>(parent);
      l && (*this)->getParentRegion() == &l.getBody())
    return success();
  return emitOpError("must be in a block of a sea.program or of a "
                     "sea.lemma body (lemma.apply-place)");
}

/// True if an application in \p from's body reaches \p target (\p from
/// included).
static bool appliesReach(LemmaOp from, LemmaOp target,
                         SymbolTableCollection &symbolTable,
                         llvm::SmallPtrSetImpl<Operation *> &seen) {
  if (from == target)
    return true;
  if (!seen.insert(from).second)
    return false;
  WalkResult r = from.getBody().walk([&](ApplyOp a) {
    auto l = symbolTable.lookupNearestSymbolFrom<LemmaOp>(a, a.getLemmaAttr());
    if (l && appliesReach(l, target, symbolTable, seen))
      return WalkResult::interrupt();
    return WalkResult::advance();
  });
  return r.wasInterrupted();
}

LogicalResult ApplyOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  auto l = dyn_cast_or_null<LemmaOp>(
      symbolTable.lookupNearestSymbolFrom(*this, getLemmaAttr()));
  if (!l)
    return emitOpError("no sea.lemma named ")
           << getLemmaAttr() << " (lemma.undefined)";
  if (TypeRange(getArgs().getTypes()) != l.getArgumentTypes())
    return emitOpError("operand types must be the argument types of ")
           << getLemmaAttr() << " (lemma.apply-types)";
  // an axiom's instance is a fact of the program's query; a lemma's
  // obligation resting on one is not supported yet
  if (l.isAxiom() && !isa<ProgramOp>((*this)->getParentOp())) {
    // another place is refused by lemma.apply-place before this
    assert(isa<LemmaOp>((*this)->getParentOp()));
    return emitOpError("sea.apply of axiom ")
           << getLemmaAttr()
           << " in a lemma body: an axiom instance goes in a program block, "
              "not in a lemma's body; apply it in the program instead "
              "(lemma.axiom-apply-place)";
  }
  // the apply graph is acyclic (assume-guarantee needs it): an
  // application in a lemma's body whose lemma reaches that lemma again
  if (auto self = (*this)->getParentOfType<LemmaOp>()) {
    llvm::SmallPtrSet<Operation *, 8> seen;
    if (appliesReach(l, self, symbolTable, seen))
      return emitOpError("application of ")
             << getLemmaAttr() << " in @" << self.getSymName()
             << " closes a cycle of lemma applications (lemma.cycle: a "
                "lemma may not rest on itself)";
  }
  return success();
}

bool sea::isUfDecl(FuncOp fn) {
  return fn && fn.isExternal() && fn->hasAttr(kUfAttrName);
}

FuncOp sea::ufCallee(Operation *op) {
  auto call = dyn_cast_or_null<CallOp>(op);
  if (!call)
    return FuncOp();
  auto fn =
      SymbolTable::lookupNearestSymbolFrom<FuncOp>(call, call.getCalleeAttr());
  return isUfDecl(fn) ? fn : FuncOp();
}

FuncOp sea::ufOverriddenCallee(Operation *op) {
  auto call = dyn_cast_or_null<CallOp>(op);
  if (!call)
    return FuncOp();
  auto fn =
      SymbolTable::lookupNearestSymbolFrom<FuncOp>(call, call.getCalleeAttr());
  return fn && !fn.isExternal() && fn->hasAttr(kUfOverriddenAttrName)
             ? fn
             : FuncOp();
}

std::string sea::ufNameOf(Operation *op) {
  // fpMathFnName without the reserved prefix `fn.`
  if (isFpMathUf(op))
    return StringRef(fpMathFnName(op)).drop_front(3).str();
  if (FuncOp fn = ufCallee(op))
    return fn.getSymName().str();
  return "";
}

void sea::copyUfDecls(Operation *from, ModuleOp to) {
  auto module = dyn_cast<ModuleOp>(from);
  if (!module)
    module = from->getParentOfType<ModuleOp>();
  if (!module || module == to)
    return;
  OpBuilder b = OpBuilder::atBlockBegin(to.getBody());
  for (FuncOp fn : module.getOps<FuncOp>())
    if (isUfDecl(fn) && !SymbolTable::lookupSymbolIn(to, fn.getSymNameAttr()))
      b.clone(*fn);
}

CallOp sea::findUndefinedCall(Operation *root) {
  CallOp found;
  llvm::SmallPtrSet<Operation *, 8> seen;
  std::function<bool(Operation *)> visit = [&](Operation *r) {
    WalkResult w = r->walk([&](CallOp c) {
      auto fn =
          SymbolTable::lookupNearestSymbolFrom<FuncOp>(c, c.getCalleeAttr());
      if (!fn) // the verifier's
        return WalkResult::advance();
      if (isUfDecl(fn))
        return WalkResult::advance();
      if (fn.isExternal()) {
        found = c;
        return WalkResult::interrupt();
      }
      if (seen.insert(fn).second && visit(fn))
        return WalkResult::interrupt();
      return WalkResult::advance();
    });
    return w.wasInterrupted();
  };
  visit(root);
  return found;
}

LogicalResult FuncAddrOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  // a program function's name need not resolve; a macro is no object
  if (isa_and_nonnull<FuncOp>(
          symbolTable.lookupNearestSymbolFrom(*this, getNameAttr())))
    return emitOpError() << getNameAttr()
                         << " is a sea.func (a macro), not a function "
                            "with an address";
  return success();
}
