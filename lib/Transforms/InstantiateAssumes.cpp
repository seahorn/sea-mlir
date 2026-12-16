// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- InstantiateAssumes.cpp - box.all assumptions -> instances ----------===//
//
// sea-instantiate-assumes (docs/design/LoopWriteRules.md, section 5): a
// precondition on a root input memory,
//
//   %T = sea.mem.nondet ...                  (no update before the assume)
//   %all = sea.box.all (%t) = (0) to (%N) { phi(t, load T[key(t)]) }
//   sea.assume %all
//
// is replaced by its instances at the cells the program reads from T
// (section 5.2). Per term tau_i (a load of T, or of a version that descends
// from T by updates, and the entry it reads):
//
//   e_i = sea.nondet "instances.<tag>.<i>" [fresh site] : i64
//   cond_br (e_i ult N), ^inst, ^join
//   ^inst: assume phi(e_i, load T[key(e_i)]); br ^join      (at the assume)
//   assume (e_i == tau_i)              (right before the load; at the
//                                       assumption point for a load that
//                                       dominates it)
//
// two dimensions: one branch per ordered pair (e_i, e_j), both in range.
// The instance's load runs only for an index in the box (a select would
// read outside it). Theorem I (soundness): a proof of the instantiated
// program is a proof of the source. A counterexample is a run of the
// instantiated program; the manifest labels the assumption `complete`
// (Theorem I-c: the run is one of the source) or `incomplete`, with the
// reasons.
//
// Shapes taken. The claim has one use, the sea.assume; the box starts at 0
// with step 1 (else instances.box-shape); the body reads one memory T, at
// the cells of its own index only, and T is a root sea.mem.nondet with no
// update of its chain before the assume (else instances.written-memory).
// Memory forms (Q17), key(t):
//   - byte entries: !sea.mem<!sea.ptr<64>, i8>, the body loads w bytes at
//     ptr.add(c, w*t) (t, mul t w, shl t log2 w, or ptr.index c [t]
//     strides [w] offset 0); entry t is the cells c + w*t + j, j < w;
//   - keyed cells: !sea.mem<!sea.addr<64>, iC, keyed>, the body loads the
//     cell at addr.from_int(a + t) (or from_int(t));
//   - address cells: !sea.mem<!sea.addr<64>, iC> (exact), the same key, a
//     load of one cell.
// Anything else stays (one warning each, kinds instances.<why>, and the
// manifest entry `refused`); sea-vc refuses it as before,
// box-all.use-assume.
//
// Terms (5.2). In program order, per load of T's chain: byte entries, a
// load of w' bytes through a ptr.add / ptr.index chain from c's root at
// offset tau reads the entries (tau + j) udiv w for j in {0, w, 2w, ... <
// w'} u {w' - 1}: these cover every entry of the domain the load touches
// for w <= 8 and w' <= 16, checked at 64 bits by the lemma modules of
// utils/gen-straddle-lemmas.py (gate utils/check-straddle-lemmas.py); a
// load outside that table is labelled incomplete, straddle-unchecked
// (kStraddleMaxEntry / kStraddleMaxLoad); keyed and address
// cells, a one-cell load at addr.from_int(x): tau = x - a. A load that may
// run more than once (a CFG cycle, a memory passed to a sea.loop) refuses
// the assumption, instances.load-in-loop: one prophecy index pins one
// value, so a term evaluated twice would block runs (a false proof). A
// load the pass cannot give a term (a pointer not chained from c, a load
// of several cells of an address memory, a load the assumption does not
// dominate and that does not dominate it), a range read (a memmove
// source, a sea.box.all body other than the assumptions on T) or another
// use of the chain gets no term: sound, labelled incomplete.
//
// Domain assert (byte entries only; keyed and address memories have no
// bounds): at the assumption point, per upper bound N,
//   assert (N == 0) or (N ule (2^64 - 1) udiv w and
//                       sea.ptr.dereferenceable(c, w * N))
// named sea.instances.domain: an instance reads only cells of the object
// (the source's box would read them all), and w * N does not wrap, so
// entries share no cell (utils/derive-instances.py, domain / wrap /
// disjoint).
//
// Witness (I-c condition 3). For a one-dimension precondition, a sea.func
// @<program>.pre.<tag>.witness in the module, of the signature
//   (x_1, ..., x_m, k: i64) -> <entry type>
// with x_i the integers the body uses besides the entry and constants, in
// order of first use. The pass asserts, at one arbitrary k (a fresh
// site), (k ult N) implies phi(k, witness(.., k)), named
// sea.instances.witness. <tag> is the box's NameLoc name, else b<n>, its
// position among the program's box ops (as sea-lower-box-all).
//
// Labels (5.3): complete when every load of T's chain has a term, no range
// read, the body reads one entry (one dimension; no body operand computed
// from T), the precondition is the only one on T, and the witness is
// present; else incomplete with the reasons: cross-cell, cross-cell-operand,
// several-preconditions, range-read, pointer-not-chained,
// read-not-dominated, other-read, no-witness, witness-unsupported,
// straddle-unchecked. A
// complete label rests on the witness and domain asserts being proved
// (manifest `rests_on`); its basis is `sea-bed` for every form (manifest
// `basis`): mem_byte_free, mem_entry_free for byte entries of a
// pointer-indexed memory, amem_cell_free, amem_entry_free for
// address-indexed memories, keyed or exact (shallow model only).
//
// Contract.
//   Accepts: any verified sea.program.
//   Produces: the taken assumptions replaced; their box ops erased; fresh
//     sites after every site of the program, (site, context) unique
//     (checked, sea-instantiate-assumes.postcondition).
//   Errors: instances.witness-signature (a witness of another signature);
//     pass: instances.manifest-missing, instances.manifest-no-debuginfo,
//     instances.manifest-out.
//   Reports: warnings instances.<why> per refused assumption; the log
//     lower.instantiate-assumes.
//
//===----------------------------------------------------------------------===//

#include "sea/Transforms/InstantiateAssumes.h"
#include "PassUtils.h"
#include "sea/Interp/Interpreter.h"
#include "sea/Support/Diag.h"
#include "sea/Support/Log.h"
#include "sea/Support/WriteFile.h"
#include "sea/Transforms/SummarizeLoops.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/Dominance.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/IR/RegionGraphTraits.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SCCIterator.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/Support/FormatVariadic.h"

#include <set>

using namespace mlir;
namespace json = llvm::json;

namespace sea {

static log::Tag logInstances("lower.instantiate-assumes", 2,
                             "sea-instantiate-assumes: box.all assumptions "
                             "replaced by instances (1), each (2)");

namespace {

enum class Form { ByteEntries, KeyedCells, AddrCells };

StringRef formName(Form f) {
  switch (f) {
  case Form::ByteEntries:
    return "byte-entries";
  case Form::KeyedCells:
    return "keyed-cells";
  case Form::AddrCells:
    return "address-cells";
  }
  return "";
}

std::string typeText(Type t) {
  std::string s;
  llvm::raw_string_ostream os(s);
  t.print(os);
  return s;
}

/// A term: the entry part `part` (byte offset j of the load) of a load.
struct Term {
  LoadOp load;
  int64_t part = 0;
  /// the pin `assume e == tau` goes at the assumption point (the load
  /// dominates it), else right before the load
  bool atAssumption = false;
};

/// A box.all assumption of the program and what the pass found.
struct Pre {
  unsigned ordinal = 0;
  BoxAllOp box;
  AssumeOp assume;
  std::string tag;
  // refusal (empty: taken)
  std::string refusal;
  std::string refusalWhy;
  Operation *refusalAt = nullptr;
  // the shape
  Value mem;
  Form form = Form::ByteEntries;
  unsigned w = 1; // entry bytes (byte entries); 1 otherwise
  IntegerType entryType;
  Value base; // c (a pointer), or a (an i64; null: key from_int(t))
  // the label
  std::set<std::string> reasons;
  SmallVector<Term> terms;
  SmallVector<Value> thetaFree;
  bool thetaFreeInts = true;
  std::string witnessName;
  FuncOp witness;
  // the result
  SmallVector<int64_t> sites;
  std::optional<int64_t> witnessSite;
  SmallVector<std::pair<StringRef, Operation *>> asserts;
  json::Array termJson;

  bool taken() const { return refusal.empty(); }
  void refuse(StringRef kind, const Twine &why, Operation *at) {
    if (!refusal.empty())
      return;
    refusal = ("instances." + kind).str();
    refusalWhy = why.str();
    refusalAt = at;
  }
};

/// The offset of `p` from `from` through a chain of ptr.add / ptr.index,
/// as the ops of the chain (outermost first); `from` reached or not.
struct PtrChain {
  Value root;
  SmallVector<Operation *> ops; // from p back to root
};

PtrChain ptrChain(Value p, Value stopAt) {
  PtrChain c;
  while (p != stopAt) {
    Operation *d = p.getDefiningOp();
    if (auto add = dyn_cast_or_null<PtrAddOp>(d)) {
      if (add.getOffset().getType() != IntegerType::get(d->getContext(), 64))
        break;
      c.ops.push_back(d);
      p = add.getPtr();
      continue;
    }
    if (auto idx = dyn_cast_or_null<PtrIndexOp>(d)) {
      c.ops.push_back(d);
      p = idx.getBase();
      continue;
    }
    break;
  }
  c.root = p;
  return c;
}

/// The sum of the chain's offsets (i64), built at b; null for no offset.
Value chainOffset(OpBuilder &b, Location loc, const PtrChain &c) {
  Value sum;
  for (Operation *op : llvm::reverse(c.ops)) {
    Value off;
    if (auto add = dyn_cast<PtrAddOp>(op))
      off = add.getOffset();
    else
      off = ptrIndexOffsetValue(b, cast<PtrIndexOp>(op));
    sum = sum ? Value(AddOp::create(b, loc, sum, off)) : off;
  }
  return sum;
}

/// Is `v` the box's index `d`, times the constant w (byte entries)?
/// Returns the dimension, or -1.
int indexTimes(Value v, Block &body, uint64_t w) {
  auto argIndex = [&](Value x) -> int {
    if (auto a = dyn_cast<BlockArgument>(x); a && a.getOwner() == &body)
      return int(a.getArgNumber());
    return -1;
  };
  if (w == 1)
    return argIndex(v);
  Operation *d = v.getDefiningOp();
  auto isConst = [&](Value x, uint64_t k) {
    std::optional<APInt> c = foldConstant(x);
    return c && c->getBitWidth() == 64 && c->getZExtValue() == k;
  };
  if (auto mul = dyn_cast_or_null<MulOp>(d)) {
    if (isConst(mul.getRhs(), w))
      return argIndex(mul.getLhs());
    if (isConst(mul.getLhs(), w))
      return argIndex(mul.getRhs());
  }
  if (auto shl = dyn_cast_or_null<ShlOp>(d); shl && llvm::isPowerOf2_64(w))
    if (isConst(shl.getRhs(), llvm::Log2_64(w)))
      return argIndex(shl.getLhs());
  return -1;
}

bool definedOutside(Value v, BoxAllOp box) {
  return !box.getBody().isAncestor(v.getParentRegion());
}

/// Matches a body load against key(t) of the form; sets base / w / entry
/// type on the first; returns the dimension, or -1 with `why`.
int matchBodyLoad(Pre &p, LoadOp ld, bool first, std::string &why) {
  Block &body = p.box.getBodyBlock();
  auto ty = dyn_cast<IntegerType>(ld.getType());
  if (!ty) {
    why = "a body load of a non-integer value";
    return -1;
  }
  if (p.form == Form::ByteEntries) {
    if (ty.getWidth() % 8) {
      why = "a body load whose width is not whole bytes";
      return -1;
    }
    uint64_t w = ty.getWidth() / 8;
    Value c;
    int d = -1;
    Operation *def = ld.getAddr().getDefiningOp();
    if (auto add = dyn_cast_or_null<PtrAddOp>(def)) {
      c = add.getPtr();
      d = indexTimes(add.getOffset(), body, w);
    } else if (auto idx = dyn_cast_or_null<PtrIndexOp>(def)) {
      if (idx.getIndices().size() == 1 && idx.getOffset() == 0 &&
          idx.getStrides().size() == 1 && idx.getStrides()[0] == int64_t(w) &&
          idx.getIndices()[0].getType() ==
              IntegerType::get(def->getContext(), 64)) {
        c = idx.getBase();
        d = indexTimes(idx.getIndices()[0], body, 1);
      }
    }
    if (d < 0 || !c || !definedOutside(c, p.box)) {
      why = "a body load not at ptr.add(c, " + std::to_string(w) +
            " * t) for the box's own index t and a pointer c defined "
            "before the box";
      return -1;
    }
    if (first) {
      p.base = c;
      p.w = unsigned(w);
      p.entryType = ty;
    } else if (c != p.base || ty != p.entryType) {
      why = "body loads of different entries (base or width)";
      return -1;
    }
    return d;
  }
  // keyed / address cells: one cell at addr.from_int(a + t)
  auto mt = cast<MemType>(ld.getMem().getType());
  if (ty != mt.getCell()) {
    why = "a body load of more than one cell";
    return -1;
  }
  auto fi = ld.getAddr().getDefiningOp<AddrFromIntOp>();
  if (!fi) {
    why = "a body load not at addr.from_int(a + t)";
    return -1;
  }
  Value x = fi.getValue();
  Value a;
  int d = indexTimes(x, body, 1);
  if (d < 0)
    if (auto add = x.getDefiningOp<AddOp>()) {
      if ((d = indexTimes(add.getRhs(), body, 1)) >= 0)
        a = add.getLhs();
      else if ((d = indexTimes(add.getLhs(), body, 1)) >= 0)
        a = add.getRhs();
    }
  if (d < 0 || (a && !definedOutside(a, p.box))) {
    why = "a body load not at addr.from_int(a + t) for the box's own "
          "index t and an a defined before the box";
    return -1;
  }
  if (first) {
    p.base = a;
    p.entryType = ty;
  } else if (a != p.base) {
    why = "body loads at different bases";
    return -1;
  }
  return d;
}

/// The blocks of `region` in a CFG cycle (reachable from the entry).
DenseSet<Block *> cycleBlocks(Region &region) {
  DenseSet<Block *> in;
  if (region.empty())
    return in;
  for (auto it = llvm::scc_begin(&region.front()); !it.isAtEnd(); ++it)
    if (it.hasCycle())
      for (Block *b : *it)
        in.insert(b);
  return in;
}

/// Does a run reach `to` after `from` (both in one region)?
bool reaches(Operation *from, Operation *to) {
  Block *fb = from->getBlock(), *tb = to->getBlock();
  if (fb == tb && from->isBeforeInBlock(to))
    return true;
  SmallVector<Block *> work(fb->getSuccessors().begin(),
                            fb->getSuccessors().end());
  DenseSet<Block *> seen;
  while (!work.empty()) {
    Block *b = work.pop_back_val();
    if (!seen.insert(b).second)
      continue;
    if (b == tb)
      return true;
    for (Block *s : b->getSuccessors())
      work.push_back(s);
  }
  return false;
}

/// The memory chain of a root: its versions, updates and reading users.
struct Chain {
  llvm::SetVector<Value> versions;
  SmallVector<Operation *> updates;
  SmallVector<Operation *> rangeReads; // memmove sources
  SmallVector<Operation *> loopUses;   // sea.loop operands
  SmallVector<Operation *> otherUses;
  DenseSet<Operation *> loads;
};

Chain memoryChain(Value root) {
  Chain c;
  c.versions.insert(root);
  for (size_t i = 0; i < c.versions.size(); ++i) {
    Value v = c.versions[i];
    for (OpOperand &use : v.getUses()) {
      Operation *u = use.getOwner();
      if (auto ld = dyn_cast<LoadOp>(u)) {
        c.loads.insert(u);
        continue;
      }
      if (auto mv = dyn_cast<MemMoveOp>(u)) {
        if (use.getOperandNumber() == mv.getSrcMutable().getOperandNumber())
          c.rangeReads.push_back(u);
        if (mv.getMem() == v) {
          c.updates.push_back(u);
          c.versions.insert(mv.getResult());
        }
        continue;
      }
      if (isa<StoreOp, MemSetOp, MemHavocOp, MemFillOp, ResetModifiedOp,
              BoxSetOp>(u)) {
        c.updates.push_back(u);
        c.versions.insert(u->getResult(0));
        continue;
      }
      if (auto br = dyn_cast<BranchOpInterface>(u)) {
        for (unsigned s = 0; s < u->getNumSuccessors(); ++s) {
          SuccessorOperands so = br.getSuccessorOperands(s);
          for (unsigned k = 0; k < so.size(); ++k)
            if (so[k] == v)
              c.versions.insert(u->getSuccessor(s)->getArgument(
                  k + so.getProducedOperandCount()));
        }
        continue;
      }
      if (isa<LoopOp>(u)) {
        c.loopUses.push_back(u);
        continue;
      }
      if (isa<PrintMemOp, IsModifiedOp>(u))
        continue; // no cell is read (marks are kept by the model)
      c.otherUses.push_back(u);
    }
  }
  return c;
}

/// Does `v` depend on a load of the chain (operands, block arguments
/// through their branches)?
bool dependsOnChain(Value v, const Chain &chain) {
  SmallVector<Value> work{v};
  DenseSet<Value> seen;
  while (!work.empty()) {
    Value x = work.pop_back_val();
    if (!seen.insert(x).second)
      continue;
    if (auto arg = dyn_cast<BlockArgument>(x)) {
      Block *b = arg.getOwner();
      for (Block *pred : b->getPredecessors()) {
        auto br = dyn_cast<BranchOpInterface>(pred->getTerminator());
        if (!br)
          return true; // unknown: conservative
        for (unsigned s = 0; s < pred->getTerminator()->getNumSuccessors();
             ++s) {
          if (pred->getTerminator()->getSuccessor(s) != b)
            continue;
          SuccessorOperands so = br.getSuccessorOperands(s);
          unsigned k = arg.getArgNumber();
          if (k < so.getProducedOperandCount())
            return true;
          work.push_back(so[k - so.getProducedOperandCount()]);
        }
      }
      continue;
    }
    Operation *d = x.getDefiningOp();
    if (chain.loads.contains(d))
      return true;
    for (Value o : d->getOperands())
      work.push_back(o);
  }
  return false;
}

/// The values the body's claim uses besides the entry: operands defined
/// outside the box of the ops the yield depends on, loads cut (their value
/// is the entry), in order of first use; sea.const values are not
/// arguments (the witness's body has its own constants).
void thetaFreeValues(Pre &p) {
  Block &body = p.box.getBodyBlock();
  DenseSet<Operation *> needed;
  SmallVector<Value> work{p.box.getYielded()};
  while (!work.empty()) {
    Value x = work.pop_back_val();
    Operation *d = x.getDefiningOp();
    if (!d || d->getBlock() != &body || isa<LoadOp>(d) ||
        !needed.insert(d).second)
      continue;
    for (Value o : d->getOperands())
      work.push_back(o);
  }
  llvm::SetVector<Value> free;
  for (Operation &op : body.without_terminator())
    if (needed.contains(&op))
      for (Value o : op.getOperands())
        if (definedOutside(o, p.box) && !o.getDefiningOp<ConstOp>())
          free.insert(o);
  for (Value o : body.getTerminator()->getOperands())
    if (definedOutside(o, p.box) && !o.getDefiningOp<ConstOp>())
      free.insert(o);
  p.thetaFree.assign(free.begin(), free.end());
  p.thetaFreeInts = llvm::all_of(
      p.thetaFree, [](Value v) { return isa<IntegerType>(v.getType()); });
}

/// The table of (entry bytes w, load bytes L) whose straddle fact is
/// checked at 64 bits: every entry of the domain a load touches is one of
/// the entries at J (straddleParts). The lemma modules of
/// utils/gen-straddle-lemmas.py prove it per (w, L); the gate
/// utils/check-straddle-lemmas.py checks this table (its defaults must
/// match these constants). A load outside it keeps its terms (sound) and
/// labels the assumption incomplete, straddle-unchecked.
constexpr uint64_t kStraddleMaxEntry = 8;
constexpr uint64_t kStraddleMaxLoad = 16;

/// The offsets J of a load of `wl` bytes whose entries cover it; none for
/// a load of no whole byte (labelled straddle-unchecked).
SmallVector<int64_t> straddleParts(uint64_t w, uint64_t wl) {
  if (wl < 1)
    return {};
  std::set<int64_t> js;
  for (uint64_t j = 0; j < wl; j += w)
    js.insert(int64_t(j));
  js.insert(int64_t(wl - 1));
  return SmallVector<int64_t>(js.begin(), js.end());
}

uint64_t loadBytes(LoadOp ld) {
  Type t = ld.getType();
  if (auto it = dyn_cast<IntegerType>(t))
    return (it.getWidth() + 7) / 8;
  if (auto pt = dyn_cast<PtrType>(t))
    return (pt.getWidth() + 7) / 8;
  if (auto at = dyn_cast<AddrType>(t))
    return (at.getWidth() + 7) / 8;
  return 0;
}

/// The term of a load: can it get one? (no IR built)
bool loadHasTerm(Pre &p, LoadOp ld, std::string &reason) {
  if (p.form == Form::ByteEntries) {
    PtrChain lc = ptrChain(ld.getAddr(), p.base);
    if (lc.root == p.base)
      return true;
    PtrChain cc = ptrChain(p.base, Value());
    if (lc.root != cc.root) {
      reason = "pointer-not-chained";
      return false;
    }
    return true;
  }
  auto mt = cast<MemType>(ld.getMem().getType());
  if (ld.getType() != mt.getCell()) {
    reason = "range-read";
    return false;
  }
  if (!ld.getAddr().getDefiningOp<AddrFromIntOp>()) {
    reason = "pointer-not-chained";
    return false;
  }
  return true;
}

/// Builds the term (i64) of `t` at b.
Value buildTerm(OpBuilder &b, Location loc, Pre &p, Term t) {
  auto i64 = b.getI64Type();
  auto c64 = [&](uint64_t v) -> Value {
    return ConstOp::create(b, loc, i64, IntegerAttr::get(i64, v));
  };
  Value tau;
  if (p.form == Form::ByteEntries) {
    PtrChain lc = ptrChain(t.load.getAddr(), p.base);
    if (lc.root == p.base) {
      tau = chainOffset(b, loc, lc);
    } else {
      PtrChain cc = ptrChain(p.base, Value());
      Value lo = chainOffset(b, loc, lc), co = chainOffset(b, loc, cc);
      tau = lo ? lo : c64(0);
      if (co)
        tau = SubOp::create(b, loc, tau, co);
    }
    if (!tau)
      tau = c64(0);
    if (t.part)
      tau = AddOp::create(b, loc, tau, c64(uint64_t(t.part)));
    if (p.w != 1)
      tau = UDivOp::create(b, loc, tau, c64(p.w));
    return tau;
  }
  Value x = t.load.getAddr().getDefiningOp<AddrFromIntOp>().getValue();
  if (!p.base)
    return x;
  if (auto add = x.getDefiningOp<AddOp>()) {
    if (add.getLhs() == p.base)
      return add.getRhs();
    if (add.getRhs() == p.base)
      return add.getLhs();
  }
  return SubOp::create(b, loc, x, p.base);
}

/// Analyses one assumption: the shape (refusals) and the label.
void analyse(Pre &p, ProgramOp program, ModuleOp module,
             const DenseSet<Block *> &cycles, DominanceInfo &dom,
             DenseSet<Operation *> &takenBoxes) {
  BoxAllOp box = p.box;
  if (!box.getResult().hasOneUse() ||
      !isa<AssumeOp>(*box.getResult().getUsers().begin())) {
    p.refuse("claim-uses", "the claim has other uses than one sea.assume", box);
    return;
  }
  p.assume = cast<AssumeOp>(*box.getResult().getUsers().begin());
  for (int64_t lo : box.getLowerBounds())
    if (lo != 0)
      p.refuse("box-shape", "the box does not start at 0", box);
  for (int64_t st : box.getSteps())
    if (st != 1)
      p.refuse("box-shape", "the box's step is not 1", box);
  if (!p.taken())
    return;
  if (p.assume->getParentOp() != program.getOperation() ||
      cycles.contains(p.assume->getBlock())) {
    p.refuse("assume-in-loop",
             "the assumption is not in the program's region outside every "
             "cycle (it may run more than once)",
             p.assume);
    return;
  }
  // the body: loads of one memory, nothing else that reads memory
  SmallVector<LoadOp> bodyLoads;
  for (Operation &op : box.getBodyBlock().without_terminator()) {
    if (auto ld = dyn_cast<LoadOp>(op)) {
      bodyLoads.push_back(ld);
      continue;
    }
    if (isa<IsModifiedOp>(op)) {
      p.refuse("body-form", "the body reads the marks of a memory", &op);
      return;
    }
  }
  if (bodyLoads.empty()) {
    p.refuse("body-form", "the body reads no memory", box);
    return;
  }
  p.mem = bodyLoads.front().getMem();
  for (LoadOp ld : bodyLoads)
    if (ld.getMem() != p.mem) {
      p.refuse("body-form", "the body reads more than one memory version", ld);
      return;
    }
  auto root = p.mem.getDefiningOp<MemNondetOp>();
  if (!root) {
    Operation *d = p.mem.getDefiningOp();
    if (d && isa<StoreOp, MemSetOp, MemMoveOp, MemHavocOp, MemFillOp,
                 ResetModifiedOp, BoxSetOp>(d))
      p.refuse("written-memory",
               "the precondition is on a memory that has been written "
               "(Q14)",
               d);
    else
      p.refuse("memory-root",
               "the body reads a memory that is not a root sea.mem.nondet",
               box);
    return;
  }
  // an arbitrary shadow memory: its cells are metadata keys, not the
  // forms below (not until a use)
  if (root.getShadow()) {
    p.refuse("memory-form", "the memory is a shadow memory", root);
    return;
  }
  auto mt = cast<MemType>(p.mem.getType());
  if (auto pt = dyn_cast<PtrType>(mt.getIndex());
      pt && pt.getWidth() == 64 && mt.getLayout() == MemLayout::exact &&
      mt.getCell().getWidth() == 8)
    p.form = Form::ByteEntries;
  else if (auto at = dyn_cast<AddrType>(mt.getIndex());
           at && mt.getIndexWidth() == 64 &&
           (mt.isKeyed() || mt.getLayout() == MemLayout::exact))
    p.form = mt.isKeyed() ? Form::KeyedCells : Form::AddrCells;
  else {
    p.refuse("memory-form",
             "the memory is not a byte data memory !sea.mem<!sea.ptr<64>, "
             "i8>, a keyed or an exact address-indexed memory of 64-bit "
             "addresses",
             box);
    return;
  }
  SmallVector<bool, 2> dimRead(box.getNumDims(), false);
  for (auto [i, ld] : llvm::enumerate(bodyLoads)) {
    std::string why;
    int d = matchBodyLoad(p, ld, i == 0, why);
    if (d < 0) {
      p.refuse("body-form", why, ld);
      return;
    }
    dimRead[d] = true;
  }
  // the chain of the root: no update before the assumption
  Chain chain = memoryChain(p.mem);
  for (Operation *u : chain.updates)
    if (reaches(u, p.assume)) {
      p.refuse("written-memory",
               "an update of the memory's chain runs before the "
               "assumption (Q14)",
               u);
      return;
    }
  if (!chain.loopUses.empty()) {
    p.refuse("load-in-loop",
             "the memory is passed to a sea.loop that is not summarized: "
             "its loads may run more than once",
             chain.loopUses.front());
    return;
  }
  // terms, in program order
  program.walk([&](LoadOp ld) {
    if (!chain.loads.contains(ld) || !p.taken())
      return;
    if (auto other = ld->getParentOfType<BoxAllOp>()) {
      if (!takenBoxes.contains(other) || other == box) {
        if (other != box)
          p.reasons.insert("range-read");
      }
      return;
    }
    if (ld->getParentOp() != program.getOperation() ||
        cycles.contains(ld->getBlock())) {
      p.refuse("load-in-loop",
               "a load of the memory may run more than once (a CFG cycle): "
               "one prophecy index pins one value",
               ld);
      return;
    }
    std::string reason;
    if (!loadHasTerm(p, ld, reason)) {
      p.reasons.insert(reason);
      return;
    }
    bool before;
    if (dom.properlyDominates(p.assume.getOperation(), ld))
      before = false;
    else if (dom.properlyDominates(ld.getOperation(), p.assume.getOperation()))
      before = true;
    else {
      p.reasons.insert("read-not-dominated");
      return;
    }
    SmallVector<int64_t> parts{0};
    if (p.form == Form::ByteEntries) {
      uint64_t wl = loadBytes(ld);
      if (p.w > kStraddleMaxEntry || wl < 1 || wl > kStraddleMaxLoad)
        p.reasons.insert("straddle-unchecked");
      parts = straddleParts(p.w, wl);
    }
    for (int64_t j : parts)
      p.terms.push_back(Term{ld, j, before});
  });
  if (!p.taken())
    return;
  if (!chain.rangeReads.empty())
    p.reasons.insert("range-read");
  if (!chain.otherUses.empty())
    p.reasons.insert("other-read");
  if (box.getNumDims() > 1)
    p.reasons.insert("cross-cell");
  // a body operand or bound computed from the memory: two entries per index
  bool cross = false;
  box.getBody().walk([&](Operation *op) {
    for (Value o : op->getOperands())
      if (definedOutside(o, box) && dependsOnChain(o, chain))
        cross = true;
  });
  for (Value ub : box.getUpperBounds())
    cross |= dependsOnChain(ub, chain);
  if (cross)
    p.reasons.insert("cross-cell-operand");
  // the witness
  if (box.getNumDims() == 1) {
    thetaFreeValues(p);
    p.witnessName = (program.getSymName() + ".pre." + p.tag + ".witness").str();
    if (module)
      p.witness = dyn_cast_or_null<FuncOp>(
          SymbolTable::lookupSymbolIn(module, p.witnessName));
    if (!p.thetaFreeInts)
      p.reasons.insert("witness-unsupported");
    else if (!p.witness)
      p.reasons.insert("no-witness");
  }
}

/// The location `loc` named `name`.
Location named(MLIRContext *ctx, StringRef name, Location loc) {
  return NameLoc::get(StringAttr::get(ctx, name), loc);
}

/// Replaces one taken assumption by its instances.
void rewrite(Pre &p, ProgramOp program, BlockIdNamer &ids, uint64_t &nextSite,
             InstantiateCounts &counts) {
  MLIRContext *ctx = program.getContext();
  Location loc = p.box.getLoc();
  auto i64 = IntegerType::get(ctx, 64);
  auto i1 = IntegerType::get(ctx, 1);
  OpBuilder b(p.assume);
  auto c64 = [&](uint64_t v) -> Value {
    return ConstOp::create(b, loc, i64, IntegerAttr::get(i64, v));
  };
  auto true1 = [&]() -> Value {
    return ConstOp::create(b, loc, i1, IntegerAttr::get(i1, 1));
  };
  Block &body = p.box.getBodyBlock();
  // the domain asserts (byte entries): no wrap, in the object
  if (p.form == Form::ByteEntries) {
    llvm::SetVector<Value> ubs(p.box.getUpperBounds().begin(),
                               p.box.getUpperBounds().end());
    for (Value n : ubs) {
      Value zero = ICmpOp::create(b, loc, ICmpPredicate::eq, n, c64(0));
      Value len = p.w == 1 ? n : Value(MulOp::create(b, loc, n, c64(p.w)));
      Value in = PtrDereferenceableOp::create(b, loc, i1, p.base, len);
      if (p.w != 1) {
        Value fits = ICmpOp::create(b, loc, ICmpPredicate::ule, n,
                                    c64(~uint64_t(0) / p.w));
        in = AndOp::create(b, loc, fits, in);
      }
      Value ok = OrOp::create(b, loc, zero, in);
      auto a =
          AssertOp::create(b, obligationLoc("sea.instances.domain", loc), ok);
      p.asserts.push_back({"domain", a});
    }
  }
  auto nondet = [&](const std::string &name) -> Value {
    int64_t site = int64_t(nextSite++);
    ++counts.sites;
    return NondetOp::create(b, named(ctx, name, loc), i64,
                            b.getStringAttr(name), b.getI64IntegerAttr(site),
                            /*ctx=*/ArrayAttr());
  };
  Value n0 = p.box.getUpperBounds()[0];
  // the witness obligation: (k ult N) implies phi(k, witness(.., k))
  if (p.witness && p.box.getNumDims() == 1 && p.thetaFreeInts &&
      p.reasons.count("witness-unsupported") == 0) {
    Value k = nondet("instances." + p.tag + ".witness");
    p.witnessSite = k.getDefiningOp<NondetOp>().getSite();
    SmallVector<Value> args(p.thetaFree.begin(), p.thetaFree.end());
    args.push_back(k);
    auto call = CallOp::create(b, loc, TypeRange{p.entryType}, p.witnessName,
                               args, ArrayAttr(), ArrayAttr());
    IRMapping map;
    map.map(body.getArgument(0), k);
    for (Operation &op : body.without_terminator()) {
      if (auto ld = dyn_cast<LoadOp>(op)) {
        map.map(ld.getResult(), call.getResult(0));
        continue;
      }
      b.clone(op, map);
    }
    Value ok = map.lookupOrDefault(p.box.getYielded());
    Value in = ICmpOp::create(b, loc, ICmpPredicate::ult, k, n0);
    Value out = XorOp::create(b, loc, in, true1());
    auto a = AssertOp::create(b, obligationLoc("sea.instances.witness", loc),
                              OrOp::create(b, loc, out, ok));
    p.asserts.push_back({"witness", a});
  }
  // the prophecy indices
  SmallVector<Value> es;
  for (unsigned i = 0; i < p.terms.size(); ++i) {
    es.push_back(nondet("instances." + p.tag + "." + std::to_string(i)));
    p.sites.push_back(es.back().getDefiningOp<NondetOp>().getSite());
  }
  // pins of the loads that dominate the assumption
  for (auto [i, t] : llvm::enumerate(p.terms))
    if (t.atAssumption)
      AssumeOp::create(b, loc,
                       ICmpOp::create(b, loc, ICmpPredicate::eq, es[i],
                                      buildTerm(b, loc, p, t)));
  // the instances: one branch per term (per ordered pair of terms)
  auto instance = [&](ArrayRef<Value> idx) {
    Value in;
    for (unsigned d = 0; d < idx.size(); ++d) {
      Value c = ICmpOp::create(b, loc, ICmpPredicate::ult, idx[d],
                               p.box.getUpperBounds()[d]);
      in = in ? Value(AndOp::create(b, loc, in, c)) : c;
    }
    Block *blk = p.assume->getBlock();
    Block *join = blk->splitBlock(p.assume.getOperation());
    Block *inst = new Block();
    program.getBody().getBlocks().insertAfter(Region::iterator(blk), inst);
    OpBuilder hb(ctx);
    hb.setInsertionPointToEnd(blk);
    auto cbr =
        CondBrOp::create(hb, loc, in, ValueRange{}, ValueRange{}, inst, join);
    if (ArrayAttr l = ids.splitTail(join))
      cbr->setAttr(kBlockIdsAttr, l);
    OpBuilder ib(ctx);
    ib.setInsertionPointToStart(inst);
    IRMapping map;
    for (unsigned d = 0; d < idx.size(); ++d)
      map.map(body.getArgument(d), idx[d]);
    for (Operation &op : body.without_terminator())
      ib.clone(op, map);
    AssumeOp::create(ib, loc, map.lookupOrDefault(p.box.getYielded()));
    BlockIdNamer::set(BrOp::create(ib, loc, ValueRange{}, join),
                      ids.derive(join, "i"));
    b.setInsertionPoint(p.assume);
    ++counts.instances;
  };
  if (p.box.getNumDims() == 1) {
    for (Value e : es)
      instance({e});
  } else {
    for (Value e : es)
      for (Value f : es)
        instance({e, f});
  }
  // pins of the loads the assumption dominates, right before each load
  for (auto [i, t] : llvm::enumerate(p.terms)) {
    json::Object tj{{"site", p.sites[i]},
                    {"part", t.part},
                    {"pinned", t.atAssumption ? "assumption" : "load"}};
    addManifestLocFields(tj, t.load.getLoc());
    p.termJson.push_back(std::move(tj));
    if (t.atAssumption)
      continue;
    OpBuilder lb(t.load);
    Value tau = buildTerm(lb, loc, p, t);
    AssumeOp::create(lb, loc,
                     ICmpOp::create(lb, loc, ICmpPredicate::eq, es[i], tau));
  }
}

json::Object entryJson(Pre &p, unsigned index) {
  json::Object o;
  o["index"] = index;
  o["tag"] = p.tag;
  addManifestLocFields(o, p.box.getLoc());
  if (!p.taken()) {
    o["status"] = "refused";
    o["refusal"] = p.refusal;
    return o;
  }
  o["status"] = p.reasons.empty() ? "complete" : "incomplete";
  // the free-memory premise: proved in sea-bed for every form
  o["basis"] = "sea-bed";
  if (p.reasons.empty()) {
    // a sat at another assert is a run of the source once these are proved
    json::Array rests;
    for (auto [role, op] : p.asserts)
      rests.push_back(role.str());
    o["rests_on"] = std::move(rests);
  }
  json::Array reasons;
  for (const std::string &r : p.reasons)
    reasons.push_back(r);
  o["reasons"] = std::move(reasons);
  auto root = p.mem.getDefiningOp<MemNondetOp>();
  o["memory"] = json::Object{{"site", root.getSite()},
                             {"name", root.getName().str()},
                             {"type", typeText(p.mem.getType())}};
  o["form"] = formName(p.form).str();
  o["entry_type"] = typeText(p.entryType);
  if (p.form == Form::ByteEntries)
    o["entry_bytes"] = int64_t(p.w);
  o["dims"] = int64_t(p.box.getNumDims());
  json::Array sites;
  for (int64_t s : p.sites)
    sites.push_back(s);
  o["instance_sites"] = std::move(sites);
  o["terms"] = json::Array(p.termJson);
  json::Array asserts;
  for (auto [role, op] : p.asserts) {
    json::Object a{{"role", role.str()}};
    addManifestLocFields(a, op->getLoc());
    asserts.push_back(std::move(a));
  }
  o["asserts"] = std::move(asserts);
  if (!p.witnessName.empty()) {
    json::Array args;
    for (Value v : p.thetaFree)
      args.push_back(typeText(v.getType()));
    args.push_back("i64");
    o["witness"] = json::Object{{"name", p.witnessName},
                                {"args", std::move(args)},
                                {"result", typeText(p.entryType)},
                                {"present", bool(p.witness)}};
    if (p.witnessSite)
      o["witness_site"] = *p.witnessSite;
  }
  return o;
}

} // namespace

FailureOr<InstantiateCounts>
instantiateAssumes(ProgramOp program, const InstantiateOptions &opts) {
  InstantiateCounts counts;
  // every box op, for the tags; the assumptions among them
  std::vector<Pre> pres;
  unsigned ordinal = 0;
  program.walk([&](BoxAllOp box) {
    unsigned o = ordinal++;
    if (llvm::none_of(box.getResult().getUsers(),
                      [](Operation *u) { return isa<AssumeOp>(u); }))
      return;
    Pre p;
    p.ordinal = o;
    p.box = box;
    if (auto nl = dyn_cast<NameLoc>(box.getLoc()))
      p.tag = nl.getName().str();
    else
      p.tag = "b" + std::to_string(o);
    pres.push_back(std::move(p));
  });
  if (pres.empty())
    return counts;
  DenseSet<Block *> cycles = cycleBlocks(program.getBody());
  DominanceInfo dom(program);
  // which boxes are assumptions of the precondition shape (their bodies
  // are not range reads of each other): two rounds, the second with the
  // taken set of the first (a refusal only shrinks it)
  DenseSet<Operation *> takenBoxes;
  for (Pre &p : pres)
    takenBoxes.insert(p.box);
  for (int round = 0; round < 2; ++round) {
    for (Pre &p : pres) {
      Pre fresh;
      fresh.ordinal = p.ordinal;
      fresh.box = p.box;
      fresh.tag = p.tag;
      p = std::move(fresh);
      analyse(p, program, opts.module, cycles, dom, takenBoxes);
    }
    DenseSet<Operation *> now;
    for (Pre &p : pres)
      if (p.taken())
        now.insert(p.box);
    if (now == takenBoxes)
      break;
    takenBoxes = std::move(now);
  }
  // several preconditions on one memory
  DenseMap<Value, unsigned> perMem;
  for (Pre &p : pres)
    if (p.taken())
      ++perMem[p.mem];
  for (Pre &p : pres)
    if (p.taken() && perMem[p.mem] > 1)
      p.reasons.insert("several-preconditions");
  // the witnesses' signatures
  for (Pre &p : pres) {
    if (!p.taken() || !p.witness || !p.thetaFreeInts)
      continue;
    SmallVector<Type> want;
    for (Value v : p.thetaFree)
      want.push_back(v.getType());
    want.push_back(IntegerType::get(program.getContext(), 64));
    FunctionType ft = p.witness.getFunctionType();
    if (ft.getInputs() != ArrayRef<Type>(want) || ft.getNumResults() != 1 ||
        ft.getResult(0) != p.entryType) {
      std::string sig;
      llvm::raw_string_ostream os(sig);
      os << "(";
      llvm::interleaveComma(want, os);
      os << ") -> " << p.entryType;
      diag::error("instances.witness-signature",
                  "sea-instantiate-assumes: witness @" + p.witnessName +
                      " must have the signature " + sig,
                  p.witness.getLoc());
      return failure();
    }
  }
  // fresh sites after every site of the program
  uint64_t nextSite = 0;
  program.walk([&](Operation *op) {
    if (auto s = op->getAttrOfType<IntegerAttr>("site"))
      nextSite = std::max<uint64_t>(nextSite, s.getValue().getZExtValue() + 1);
  });
  BlockIdNamer ids(program);
  for (auto [i, p] : llvm::enumerate(pres)) {
    if (!p.taken()) {
      ++counts.refused;
      diag::warn(p.refusal,
                 "sea.box.all assumption not instantiated: " + p.refusalWhy +
                     "; it stays (sea-vc refuses it, box-all.use-assume)",
                 p.refusalAt ? p.refusalAt->getLoc() : p.box.getLoc());
      if (opts.manifestEntries)
        opts.manifestEntries->push_back(entryJson(p, unsigned(i)));
      continue;
    }
    ++counts.taken;
    counts.complete += p.reasons.empty();
    BoxAllOp box = p.box;
    Location loc = box.getLoc();
    rewrite(p, program, ids, nextSite, counts);
    SEA_LOG(logInstances, log::Object)
        .msg(p.reasons.empty() ? "complete" : "incomplete")
        .kv("terms", uint64_t(p.terms.size()))
        .at(loc);
    if (opts.manifestEntries)
      opts.manifestEntries->push_back(entryJson(p, unsigned(i)));
    p.assume->erase();
    box->erase();
  }
  // postcondition: (site, context) unique
  std::set<std::pair<int64_t, std::string>> seen;
  bool dup = false;
  Operation *at = nullptr;
  program.walk([&](Operation *op) {
    auto s = op->getAttrOfType<IntegerAttr>("site");
    if (!s || dup)
      return;
    std::string c;
    if (Attribute ctxAttr = op->getAttr("ctx")) {
      llvm::raw_string_ostream os(c);
      ctxAttr.print(os);
    }
    if (!seen.insert({s.getInt(), c}).second) {
      dup = true;
      at = op;
    }
  });
  if (dup)
    return postconditionFailed("sea-instantiate-assumes",
                               "a (site, context) pair is not unique", at);
  return counts;
}

json::Value instancesManifest(json::Object programs) {
  return json::Object{{"format", "sea-instances-manifest"},
                      {"version", kInstancesManifestVersion},
                      {"programs", std::move(programs)}};
}

namespace {
class InstantiateAssumesPass
    : public PassWrapper<InstantiateAssumesPass, OperationPass<ModuleOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(InstantiateAssumesPass)

  InstantiateAssumesPass() = default;
  InstantiateAssumesPass(const InstantiateAssumesPass &other)
      : PassWrapper(other) {}

  StringRef getArgument() const final { return "sea-instantiate-assumes"; }
  StringRef getDescription() const final {
    return "sea.box.all assumptions over a root input memory -> their "
           "instances at the cells the program reads, with a manifest "
           "(docs/design/LoopWriteRules.md, section 5)";
  }
  Option<std::string> manifest{
      *this, "manifest",
      llvm::cl::desc("write the instances manifest to this file ('-': "
                     "stdout, shared with the printed module: give sea-opt "
                     "-o); required; needs the module printed with "
                     "--mlir-print-debuginfo or as bytecode"),
      llvm::cl::init("")};

  void runOnOperation() override {
    if (failed(refuseFloatValues(getOperation(), "instances",
                                 "sea-instantiate-assumes")))
      return signalPassFailure();
    if (manifest.empty()) {
      diag::error("instances.manifest-missing",
                  "sea-instantiate-assumes: needs manifest=<file> (the "
                  "manifest says which assumptions were instantiated and "
                  "whether a counterexample is one of the source)");
      return signalPassFailure();
    }
    if (!OpPrintingFlags().shouldPrintDebugInfo() &&
        !bytecodeOutputRequested()) {
      diag::error("instances.manifest-no-debuginfo",
                  "sea-instantiate-assumes{manifest}: the manifest names "
                  "asserts and loads by their locations, which the printed "
                  "module keeps only with --mlir-print-debuginfo (or "
                  "--emit-bytecode)");
      return signalPassFailure();
    }
    ModuleOp module = getOperation();
    json::Object programs;
    SmallVector<ProgramOp> progs(module.getOps<ProgramOp>());
    for (ProgramOp p : progs) {
      json::Array entries;
      InstantiateOptions opts;
      opts.module = module;
      opts.manifestEntries = &entries;
      FailureOr<InstantiateCounts> n = instantiateAssumes(p, opts);
      if (failed(n))
        return signalPassFailure();
      if (n->taken || n->refused)
        SEA_LOG(logInstances, log::Flow)
            .kv("taken", n->taken)
            .kv("refused", n->refused)
            .kv("complete", n->complete)
            .kv("instances", n->instances)
            .kv("sites", n->sites);
      if (!entries.empty())
        programs[p.getSymName()] =
            json::Object{{"assumptions", std::move(entries)}};
    }
    json::Value file = instancesManifest(std::move(programs));
    if (failed(writeFileAtomic(
            manifest,
            [&](raw_ostream &os) {
              os << llvm::formatv("{0:2}", file) << "\n";
              return success();
            },
            "instances.manifest-out", "sea-instantiate-assumes{manifest}")))
      return signalPassFailure();
  }
};
} // namespace

std::unique_ptr<Pass> createInstantiateAssumesPass() {
  return std::make_unique<InstantiateAssumesPass>();
}

} // namespace sea
