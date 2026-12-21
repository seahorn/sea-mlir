// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- FuzzIntrospect.cpp - input sites and conditions over them ----------===//
//
// Static introspection for sea-run --fuzz (docs/reference/fuzzing.md, "For
// agents"): the input sites of a program (--fuzz-sites), and a blocking
// assume's condition written over them (the cond= field of fuzz.blocked).
// The condition is a bounded backward walk, not a symbolic execution: it
// stops (`?`) at memory other than a load from a sea.mem.nondet that only
// loads use, at pointers the text would show as input bits (a pointer
// load, a pointer field of a struct), at block arguments with several
// incoming values, at ops with effects, and at the depth and node bounds.
//
//===----------------------------------------------------------------------===//

#include "sea/Interp/Fuzz.h"

#include "mlir/IR/Dominance.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/Support/MathExtras.h"

#include <functional>
#include <map>
#include <set>

using namespace mlir;

namespace sea {

std::vector<InputSite> inputSitesOf(ProgramOp program) {
  std::vector<InputSite> out;
  program.walk([&](Operation *op) {
    InputSite s;
    s.op = op;
    if (auto n = dyn_cast<NondetOp>(op)) {
      s.site = n.getSite();
      s.callee = n.getCallee().str();
      s.width = n.getType().getIntOrFloatBitWidth();
    } else if (auto n = dyn_cast<StructNondetOp>(op)) {
      s.site = n.getSite();
      s.callee = n.getCallee().str();
      s.width = n.getBitsWidth();
    } else if (auto m = dyn_cast<MemNondetOp>(op)) {
      s.site = m.getSite();
      s.callee = m.getName().str();
      s.width = cast<MemType>(m.getType()).getCell().getWidth();
      s.memory = true;
    } else if (auto h = dyn_cast<MemHavocOp>(op)) {
      s.site = h.getSite();
      s.callee = "-";
      s.width = cast<MemType>(h.getMem().getType()).getCell().getWidth();
      s.memory = true;
    } else {
      return;
    }
    out.push_back(std::move(s));
  });
  return out;
}

std::vector<Operation *> blockingOpsOf(ProgramOp program) {
  std::vector<Operation *> out;
  program.walk([&](Operation *op) {
    if (isa<AssumeOp, UnreachableOp>(op))
      out.push_back(op);
  });
  return out;
}

namespace {

class CondWriter {
public:
  std::string render(Value v, unsigned depth);
  std::set<uint64_t> sites;

private:
  /// The one value every predecessor passes to block argument `arg`, or
  /// null (none or several; the entry block).
  static Value singleIncoming(BlockArgument arg);
  std::string site(uint64_t n) {
    sites.insert(n);
    return "s" + std::to_string(n);
  }
  unsigned nodes = 0;
};

} // namespace

/// The ops describeCondition renders, by name, with the attributes it
/// shows or that no value depends on; null: not rendered.
static const llvm::StringSet<> *allowedAttrs(Operation *op) {
  static const llvm::StringMap<llvm::StringSet<>> table = [] {
    llvm::StringMap<llvm::StringSet<>> t;
    for (const char *n :
         {"udiv",         "sdiv",        "urem",          "srem",
          "and",          "or",          "xor",           "lshr",
          "ashr",         "umin",        "umax",          "smin",
          "smax",         "bswap",       "ctpop",         "fshl",
          "fshr",         "uaddo",       "saddo",         "usubo",
          "ssubo",        "umulo",       "smulo",         "sdivo",
          "nego",         "concat",      "zext",          "sext",
          "trunc",        "select",      "struct.create", "addr.add",
          "addr.diff",    "addr.to_int", "addr.from_int", "addr.from_bits",
          "addr.to_bits", "ptr.add",     "ptr.diff",      "ptr.null"})
      t[std::string("sea.") + n] = {};
    for (const char *n : {"add", "sub", "mul", "shl"})
      t[std::string("sea.") + n] = {"nsw", "nuw"};
    t["sea.abs"] = {"nsw"};
    for (const char *n : {"icmp", "addr.cmp", "ptr.cmp"})
      t[std::string("sea.") + n] = {"predicate"};
    t["sea.extract"] = {"low"};
    t["sea.struct.extract"] = {"index"};
    t["sea.struct.insert"] = {"index"};
    // an object's pointer: its name identifies it; size, align and label
    // do not change the value
    t["sea.global"] = {"name", "size", "align", "label"};
    t["sea.func_addr"] = {"name"};
    t["sea.ptr.index"] = {"strides", "offset", "inbounds", "nusw", "nuw"};
    return t;
  }();
  auto it = table.find(op->getName().getStringRef());
  return it == table.end() ? nullptr : &it->second;
}

/// The one value every predecessor passes to block argument `arg`, or null
/// (none or several; the entry block).
static Value singleIncomingValue(BlockArgument arg) {
  Block *b = arg.getOwner();
  Value in;
  for (auto it = b->pred_begin(), e = b->pred_end(); it != e; ++it) {
    auto br = dyn_cast<BranchOpInterface>((*it)->getTerminator());
    if (!br)
      return {};
    Value v = br.getSuccessorOperands(it.getSuccessorIndex())
                  .getForwardedOperands()[arg.getArgNumber()];
    if (in && v != in)
      return {};
    in = v;
  }
  return in;
}

Value CondWriter::singleIncoming(BlockArgument arg) {
  return singleIncomingValue(arg);
}

std::string CondWriter::render(Value v, unsigned depth) {
  if (auto arg = dyn_cast<BlockArgument>(v)) {
    // following an argument counts as a level (bounds a cycle)
    Value in = depth < kConditionDepth ? singleIncoming(arg) : Value();
    return in ? render(in, depth + 1) : "?";
  }
  Operation *op = v.getDefiningOp();
  // leaves: input sites and constants, at any depth, within the node bound
  if (++nodes > kConditionNodes)
    return "?";
  if (auto n = dyn_cast<NondetOp>(op))
    return site(n.getSite());
  if (auto n = dyn_cast<StructNondetOp>(op))
    return site(n.getSite());
  if (auto c = dyn_cast<ConstOp>(op)) {
    if (auto a = dyn_cast<IntegerAttr>(c.getValue()))
      return llvm::toString(a.getValue(), 10, /*Signed=*/false);
    return "?";
  }
  if (auto s = dyn_cast<SegmentOp>(op))
    return llvm::toString(s.getBase(), 10, /*Signed=*/false);
  if (depth >= kConditionDepth)
    return "?";
  // a pointer field of a struct is a pointer put there or, from a
  // sea.struct.nondet, the null pointer (no input bits make it): the
  // struct's text cannot tell which, and would name the struct's site for
  // a value that does not depend on its bits
  if (auto e = dyn_cast<StructExtractOp>(op); e && isa<PtrType>(e.getType()))
    return "?";
  if (auto l = dyn_cast<LoadOp>(op)) {
    // only a load from the initial memory of a sea.mem.nondet that nothing
    // but loads uses (an inplace update would change the cells it reads):
    // the cells it reads are that site's inputs
    auto m = l.getMem().getDefiningOp<MemNondetOp>();
    if (!m || llvm::any_of(m->getUsers(),
                           [](Operation *u) { return !isa<LoadOp>(u); }))
      return "?";
    // align is a promise; no value depends on it
    for (NamedAttribute a : op->getAttrs())
      if (a.getName() != "align")
        return "?";
    // a pointer is an object and an offset, not the bits of the cells: from
    // input cells a load gives the null pointer (all zero, addr0-is-null)
    // or stops the run, so the text cannot show it as a function of them
    if (isa<PtrType>(l.getType()))
      return "?";
    // an integer or an address: the bits of the cells it reads
    std::string w = std::to_string(bitWidthOf(l.getType()));
    std::string s = site(m.getSite());
    return "(load:" + w + " " + s + "@" + render(l.getAddr(), depth + 1) + ")";
  }
  // An allow-list: the ops whose value the rendering fully shows, with the
  // attributes it shows (or that no value depends on). Anything else, and
  // an allowed op with an attribute not listed, is `?`.
  const llvm::StringSet<> *attrs = allowedAttrs(op);
  if (!attrs)
    return "?";
  for (NamedAttribute a : op->getAttrs())
    if (!attrs->contains(a.getName().strref()))
      return "?";
  std::string head;
  if (auto c = dyn_cast<ICmpOp>(op))
    head = stringifyICmpPredicate(c.getPredicate()).str();
  else if (auto c = dyn_cast<AddrCmpOp>(op))
    head = stringifyICmpPredicate(c.getPredicate()).str();
  else if (auto c = dyn_cast<PtrCmpOp>(op))
    head = stringifyICmpPredicate(c.getPredicate()).str();
  else
    head = op->getName().getStringRef().drop_front(4).str(); // "sea."
  // wrap flags (add, sub, mul, shl; abs: nsw): promises, shown
  if (op->hasAttr("nsw"))
    head += ".nsw";
  if (op->hasAttr("nuw") && !isa<PtrIndexOp>(op))
    head += ".nuw";
  std::string text = "(" + head;
  // the result width of the ops that change it: casts, extract
  if (isa<ZExtOp, SExtOp, TruncOp, ExtractOp>(op))
    text += ":" +
            std::to_string(op->getResult(0).getType().getIntOrFloatBitWidth());
  if (auto g = dyn_cast<GlobalOp>(op))
    return text + " @" + g.getName().str() + ")";
  if (auto f = dyn_cast<FuncAddrOp>(op))
    return text + " @" + f.getName().str() + ")";
  for (Value o : op->getOperands())
    text += " " + render(o, depth + 1);
  if (auto e = dyn_cast<ExtractOp>(op))
    text += " " + std::to_string(e.getLow());
  if (auto e = dyn_cast<StructExtractOp>(op))
    text += " " + std::to_string(e.getIndex());
  if (auto e = dyn_cast<StructInsertOp>(op))
    text += " " + std::to_string(e.getIndex());
  if (auto pi = dyn_cast<PtrIndexOp>(op)) {
    text +=
        " strides=" +
        llvm::join(llvm::map_range(pi.getStrides(),
                                   [](int64_t x) { return std::to_string(x); }),
                   ",");
    text += " offset=" + std::to_string(pi.getOffset());
    if (pi.getInbounds())
      text += " inbounds";
    if (pi.getNusw())
      text += " nusw";
    if (pi.getNuw())
      text += " nuw";
  }
  return text + ")";
}

//===----------------------------------------------------------------------===//
// Ranges of value sites, and the export form's final assume
//===----------------------------------------------------------------------===//

/// `v`, through block arguments with one incoming value (at most
/// kConditionDepth of them, as describeCondition).
static Value strip(Value v) {
  for (unsigned i = 0; i < kConditionDepth; ++i) {
    auto arg = dyn_cast<BlockArgument>(v);
    if (!arg)
      return v;
    Value in = singleIncomingValue(arg);
    if (!in)
      return v;
    v = in;
  }
  return v;
}

/// The site of a sea.nondet of at most 64 bits.
static std::optional<uint64_t> rangeSite(Value v) {
  auto n = strip(v).getDefiningOp<NondetOp>();
  if (!n || n.getType().getIntOrFloatBitWidth() > 64)
    return std::nullopt;
  return n.getSite();
}

static std::optional<uint64_t> constOf(Value v) {
  auto c = strip(v).getDefiningOp<ConstOp>();
  auto a = c ? dyn_cast<IntegerAttr>(c.getValue()) : IntegerAttr();
  if (!a || a.getValue().getBitWidth() > 64)
    return std::nullopt;
  return a.getValue().getZExtValue();
}

/// `v` as a sum of constants and value sites, within describeCondition's
/// bounds: sea.add (any flags: the value does not depend on them), and
/// sea.sub of a constant read as the add of its negation (`n - c` is
/// `n + (-c)` modulo 2^w).
static bool sumOf(Value v, unsigned depth, unsigned &nodes, uint64_t mask,
                  InputRange::Sum &out) {
  if (++nodes > kConditionNodes)
    return false;
  if (std::optional<uint64_t> c = constOf(v)) {
    out.constant = (out.constant + *c) & mask;
    return true;
  }
  if (std::optional<uint64_t> s = rangeSite(v)) {
    out.sites.push_back(*s);
    return true;
  }
  Operation *def = strip(v).getDefiningOp();
  if (!def || depth >= kConditionDepth)
    return false;
  if (auto add = dyn_cast<AddOp>(def))
    return sumOf(add.getLhs(), depth + 1, nodes, mask, out) &&
           sumOf(add.getRhs(), depth + 1, nodes, mask, out);
  if (auto sub = dyn_cast<SubOp>(def)) {
    std::optional<uint64_t> c = constOf(sub.getRhs());
    if (!c)
      return false;
    out.constant = (out.constant - *c) & mask;
    return sumOf(sub.getLhs(), depth + 1, nodes, mask, out);
  }
  return false;
}

/// The conjuncts of an assume's condition: through i1 sea.and (and block
/// arguments with one incoming value), at most kConditionDepth deep.
static void conjunctsOf(Value v, unsigned depth, SmallVectorImpl<Value> &out) {
  Value s = strip(v);
  if (auto a = s.getDefiningOp<AndOp>();
      a && a.getType().isInteger(1) && depth < kConditionDepth) {
    conjunctsOf(a.getLhs(), depth + 1, out);
    conjunctsOf(a.getRhs(), depth + 1, out);
    return;
  }
  out.push_back(s);
}

namespace {
/// What one comparison says about one of its sites, in a normal form: the
/// subject is the site plus a constant (`sN + M`, or `sN - c`), seen as the
/// offset lo = -M; the other side is a sum of value sites and constants.
/// A comparison gives one per side that is a subject (`ule s6 s7` gives an
/// upper bound of s6 and a lower bound of s7).
enum class BoundKind {
  Upper,        // subject - lo in [0, span or bound], unsigned
  SignedUpper,  // subject - lo s<= span or bound
  SignedLower0, // subject - lo s>= 0
  Unread,       // a comparison of a site that gives no range (reason)
};

struct Atom {
  unsigned assume = 0;     // the assume's id (blockingOpsOf)
  Operation *op = nullptr; // the assume
  unsigned conj = 0;       // its conjunct, numbered over the program
  uint64_t site = 0;
  unsigned width = 0;
  uint64_t lo = 0;
  BoundKind kind = BoundKind::Unread;
  std::optional<uint64_t> span;
  std::optional<InputRange::Sum> bound;
  bool empty = false;           // no value passes
  bool used = false;            // a range uses it
  const char *reason = nullptr; // why it gives no range
};
} // namespace

static bool isOrder(ICmpPredicate p) {
  return p != ICmpPredicate::eq && p != ICmpPredicate::ne;
}

/// `b p a` for `a q b`.
static ICmpPredicate swapped(ICmpPredicate p) {
  switch (p) {
  case ICmpPredicate::ult:
    return ICmpPredicate::ugt;
  case ICmpPredicate::ule:
    return ICmpPredicate::uge;
  case ICmpPredicate::ugt:
    return ICmpPredicate::ult;
  case ICmpPredicate::uge:
    return ICmpPredicate::ule;
  case ICmpPredicate::slt:
    return ICmpPredicate::sgt;
  case ICmpPredicate::sle:
    return ICmpPredicate::sge;
  case ICmpPredicate::sgt:
    return ICmpPredicate::slt;
  case ICmpPredicate::sge:
    return ICmpPredicate::sle;
  default:
    return p;
  }
}

/// `c` (a w-bit value) as a signed number.
static int64_t signedOf(uint64_t c, unsigned w) {
  return w == 64 ? int64_t(c) : llvm::SignExtend64(c, w);
}

/// The site under a zext / sext / trunc of a sea.nondet, if `v` is one.
static std::optional<uint64_t> castSite(Value v) {
  Operation *def = strip(v).getDefiningOp();
  if (!isa_and_nonnull<ZExtOp, SExtOp, TruncOp>(def))
    return std::nullopt;
  if (auto n = strip(def->getOperand(0)).getDefiningOp<NondetOp>())
    return n.getSite();
  return std::nullopt;
}

/// The atoms of comparison `cmp`, conjunct `conj` of assume `assume`.
static void atomsOf(ICmpOp cmp, Operation *assumeOp, unsigned assume,
                    unsigned conj, std::vector<Atom> &out) {
  if (!isOrder(cmp.getPredicate()))
    return;
  unsigned w = cmp.getLhs().getType().getIntOrFloatBitWidth();
  if (w > 64)
    return;
  uint64_t mask = w == 64 ? ~uint64_t(0) : (uint64_t(1) << w) - 1;
  for (bool swap : {false, true}) {
    Value subj = swap ? cmp.getRhs() : cmp.getLhs();
    Value other = swap ? cmp.getLhs() : cmp.getRhs();
    ICmpPredicate p = swap ? swapped(cmp.getPredicate()) : cmp.getPredicate();
    Atom a;
    a.assume = assume;
    a.op = assumeOp;
    a.conj = conj;
    a.width = w;
    InputRange::Sum s;
    unsigned nodes = 0;
    if (!sumOf(subj, 0, nodes, mask, s) || s.sites.size() != 1) {
      // a cast of a site: a comparison of the site the reader cannot use
      if (std::optional<uint64_t> c = castSite(subj)) {
        a.site = *c;
        a.reason = "cast";
        out.push_back(a);
      }
      continue;
    }
    a.site = s.sites.front();
    a.lo = (0 - s.constant) & mask;
    InputRange::Sum o;
    nodes = 0;
    bool sum = sumOf(other, 0, nodes, mask, o);
    switch (p) {
    case ICmpPredicate::ult:
    case ICmpPredicate::ule:
    case ICmpPredicate::slt:
    case ICmpPredicate::sle: {
      bool isSigned = p == ICmpPredicate::slt || p == ICmpPredicate::sle;
      bool strict = p == ICmpPredicate::ult || p == ICmpPredicate::slt;
      if (!sum) {
        a.reason = "bound-form";
        break;
      }
      a.kind = isSigned ? BoundKind::SignedUpper : BoundKind::Upper;
      if (!o.sites.empty()) {
        // x < E is x <= E - 1; E = 0 (or, signed, E <= 0) lets no
        // subject value pass, so the wrapped bound is never used for one
        o.constant = (o.constant - (strict ? 1 : 0)) & mask;
        a.bound = std::move(o);
      } else if (isSigned) {
        int64_t k = signedOf(o.constant, w);
        if (strict ? k <= 0 : k < 0)
          a.empty = true;
        else
          a.span = uint64_t(strict ? k - 1 : k);
      } else if (strict && o.constant == 0) {
        a.empty = true;
      } else {
        a.span = strict ? o.constant - 1 : o.constant;
      }
      break;
    }
    case ICmpPredicate::sge:
    case ICmpPredicate::sgt:
      if (sum && o.sites.empty() &&
          signedOf(o.constant, w) == (p == ICmpPredicate::sge ? 0 : -1))
        a.kind = BoundKind::SignedLower0;
      else
        a.reason = "lower-bound";
      break;
    default: // ugt, uge
      a.reason = "lower-bound";
      break;
    }
    out.push_back(std::move(a));
  }
}

std::vector<InputRange> inputRangesOf(ProgramOp program, RangeStats &stats) {
  stats = RangeStats();
  // every comparison of a site in a conjunct of an assume, normalised
  std::vector<Atom> atoms;
  unsigned conjuncts = 0;
  for (auto [id, op] : llvm::enumerate(blockingOpsOf(program))) {
    auto a = dyn_cast<AssumeOp>(op);
    if (!a)
      continue;
    SmallVector<Value, 4> cs;
    conjunctsOf(a.getCond(), 0, cs);
    for (Value c : cs) {
      if (auto cmp = c.getDefiningOp<ICmpOp>())
        atomsOf(cmp, op, id, conjuncts, atoms);
      ++conjuncts;
    }
  }
  // a signed upper bound of a subject that is also s>= 0 is an unsigned
  // one: 0 s<= x s<= E means x u<= E (and nothing passes when E s< 0).
  // The subject's (site, lo) must match exactly, and the s>= 0 must hold
  // where the upper bound does: a conjunct of the same assume, or an
  // assume that dominates it (an s>= 0 on another path, or only after the
  // upper bound, says nothing about the values that pass it)
  DominanceInfo dom(program);
  // upper atom -> its s>= 0 partners
  std::map<size_t, std::vector<size_t>> partners;
  for (Atom &a : atoms)
    if (a.kind == BoundKind::SignedLower0)
      a.reason = "lower-bound";
  for (auto [i, a] : llvm::enumerate(atoms)) {
    if (a.kind != BoundKind::SignedUpper)
      continue;
    for (auto [j, l] : llvm::enumerate(atoms))
      if (l.kind == BoundKind::SignedLower0 && l.site == a.site &&
          l.lo == a.lo &&
          (l.assume == a.assume || dom.properlyDominates(l.op, a.op)))
        partners[i].push_back(j);
    if (partners.count(i))
      a.kind = BoundKind::Upper;
    else
      a.reason = "signed-without-lower";
  }

  std::map<uint64_t, InputRange> bySite;
  for (auto [i, a] : llvm::enumerate(atoms)) {
    if (a.kind != BoundKind::Upper)
      continue;
    if (a.empty) {
      a.reason = "empty";
      continue;
    }
    auto [it, fresh] = bySite.try_emplace(a.site);
    InputRange &r = it->second;
    if (fresh) {
      r.site = a.site;
      r.width = a.width;
      r.lo = a.lo;
    } else if (r.lo != a.lo || r.width != a.width) {
      a.reason = "offset-conflict"; // intervals do not intersect simply
      continue;
    }
    if (a.span)
      r.spanConst = r.spanConst ? std::min(*r.spanConst, *a.span) : *a.span;
    if (a.bound)
      r.bounds.push_back(*a.bound);
    r.assumes.push_back(a.assume);
    a.used = true;
  }
  // drop the ranges whose bounds reach back to themselves (cycles)
  std::map<uint64_t, int> state; // 0 new, 1 on the stack, 2 done
  std::set<uint64_t> cyclic;
  std::function<bool(uint64_t)> visit = [&](uint64_t s) {
    int &st = state[s];
    if (st == 1)
      return false;
    if (st == 2)
      return !cyclic.count(s);
    st = 1;
    bool ok = true;
    if (auto it = bySite.find(s); it != bySite.end())
      for (const InputRange::Sum &b : it->second.bounds)
        for (uint64_t t : b.sites)
          ok = visit(t) && ok;
    state[s] = 2;
    if (!ok)
      cyclic.insert(s);
    return ok;
  };
  for (auto &[s, r] : bySite)
    if (!visit(s))
      cyclic.insert(s);
  for (Atom &a : atoms)
    if (a.used && cyclic.count(a.site)) {
      a.used = false;
      a.reason = "cycle";
    }
  // the s>= 0 halves of the signed bounds used
  for (auto &[i, js] : partners)
    if (atoms[i].used)
      for (size_t j : js)
        if (!atoms[j].used) {
          atoms[j].used = true;
          bySite[atoms[j].site].assumes.push_back(atoms[j].assume);
        }

  std::vector<InputRange> out;
  std::set<unsigned> usedAssumes;
  for (auto &[s, r] : bySite) {
    if (cyclic.count(s))
      continue;
    llvm::sort(r.assumes);
    r.assumes.erase(llvm::unique(r.assumes), r.assumes.end());
    usedAssumes.insert(r.assumes.begin(), r.assumes.end());
    ++stats.sites;
    out.push_back(std::move(r));
  }
  stats.assumes = usedAssumes.size();
  // skipped: assumes with a range form (an unsigned upper bound, after the
  // signed pairing) of which no range uses anything
  std::set<unsigned> rangeForm;
  for (const Atom &a : atoms)
    if (a.kind == BoundKind::Upper && !usedAssumes.count(a.assume))
      rangeForm.insert(a.assume);
  stats.skipped = rangeForm.size();
  // unread: one line per conjunct that compares a site and gives no range;
  // upper bounds first. A lower bound is listed only for a site that has
  // nothing else: no range, and no other comparison whose line says why
  std::set<uint64_t> notOnlyLower;
  for (const Atom &a : atoms)
    if (StringRef(a.reason) != "lower-bound")
      notOnlyLower.insert(a.site);
  auto hasRange = [&](uint64_t s) {
    return (bySite.count(s) && !cyclic.count(s)) || notOnlyLower.count(s);
  };
  for (size_t i = 0; i < atoms.size();) {
    size_t j = i;
    bool used = false;
    const Atom *best = nullptr;
    for (; j < atoms.size() && atoms[j].conj == atoms[i].conj; ++j) {
      used |= atoms[j].used;
      bool lower = StringRef(atoms[j].reason) == "lower-bound";
      if (!best || (StringRef(best->reason) == "lower-bound" && !lower))
        best = &atoms[j];
    }
    i = j;
    if (used || !best->reason ||
        (StringRef(best->reason) == "lower-bound" && hasRange(best->site)))
      continue;
    stats.unread.push_back({best->assume, best->site, best->reason});
  }
  return out;
}

bool isAssumeBeforeAssertFalse(Operation *op) {
  if (!isa_and_nonnull<AssumeOp>(op))
    return false;
  llvm::SmallPtrSet<Block *, 4> seen;
  Operation *next = op->getNextNode();
  while (next) {
    if (auto br = dyn_cast<BrOp>(next)) {
      Block *dest = br.getDest();
      if (!seen.insert(dest).second || dest->empty())
        return false;
      next = &dest->front();
      continue;
    }
    auto as = dyn_cast<AssertOp>(next);
    if (!as) {
      // pure ops (the constant of the assert) change nothing on the way
      if (!isPure(next))
        return false;
      next = next->getNextNode();
      continue;
    }
    std::optional<uint64_t> c = constOf(as.getCond());
    return c && *c == 0;
  }
  return false;
}

ConditionText describeCondition(Value cond) {
  CondWriter w;
  ConditionText out;
  out.text = w.render(cond, 0);
  out.sites.assign(w.sites.begin(), w.sites.end());
  return out;
}

} // namespace sea
