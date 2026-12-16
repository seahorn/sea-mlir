// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- PromoteAllocas.cpp - private stack cells -> seaimp variables -------===//
//
// sea-promote-allocas (docs/design/PromoteAllocas.md): LLVM's mem2reg and
// the scalar split of SROA, on a program in CFG form, through seaimp. No
// alias analysis: one syntactic escape check per object.
//
// The check (PrivateObjects::check; sea-isolate-allocas uses it without
// the slot conditions, PrivateCheckOptions). An object O, the result of a
// `sea.alloca` in the program's region whose size is a constant, is
// private if every use of its pointer, through `sea.ptr.add` /
// `sea.ptr.index` with constant offsets only (every intermediate pointer
// within [0, size]), is the address operand of a top-level `sea.load` or
// `sea.store` of an integer whose bytes lie in [0, size), the accesses are
// slots (offset, width) that are pairwise equal or disjoint, and they all
// access one data memory of byte cells (or aligned words over bytes, at
// word offsets) whose Mem-SSA chain is linear (sea-erase-mem-ssa's check,
// sea/Transforms/MemChain.h) and starts at one root in the entry block, a
// `sea.mem.nondet` or a `sea.mem.const` of a constant; and the program
// has no `sea.ptr.from_int` (nor does a `sea.func` of its module). A
// strong `sea.print` of the pointer is admitted (it shows the pointer,
// which does not change). Otherwise O stays in memory with the first
// reason of this list that applies, counted; the warning is
// `promote.kept-<reason>` of the first reason that is not one of size,
// range-op, box-body, symbolic-offset (which only say O is an array,
// isArrayKeepReason; with those alone, the log event promote.kept-array):
//   loop-op          O is allocated in a sea.loop, or its pointer or
//                    memory is passed into or out of one (run
//                    sea-inline-loops first);
//   irreducible      O is allocated outside the entry block of an
//                    irreducible program: the interpreter runs such a
//                    program without loop contexts, so a nondet made at
//                    the alloca would repeat its value where each new
//                    object has fresh cells;
//   size             the size is not a constant (or above 2^63);
//   stored           the pointer (or one derived) is a stored value;
//   passed           select, a branch operand (block argument), sea.call,
//                    sea.apply, struct.create / insert, sea.free;
//   compared         ptr.cmp, ptr.diff;
//   converted        ptr.to_int, ptr.base, ptr.dereferenceable,
//                    shadow.key;
//   range-op         memset, memmove (either side), memhavoc, mem.fill,
//                    box.set through O;
//   tracked          a `tracked` store, is_modified / reset_modified;
//   printed          a strong print.mem through O (it shows the memory);
//   box-body         a load in a sea.box.all body (or another nested
//                    region: other);
//   symbolic-offset  ptr.add / ptr.index with a non-constant offset;
//   out-of-bounds    a constant access, or pointer, outside the object, or
//                    a flagged ptr.index whose constant products or sum
//                    break its promise;
//   pointer          a load or store of a pointer or an address;
//   width            two slots that overlap and are not equal;
//   layout           a memory whose cells are not bytes (aligned words
//                    over bytes: an access at a non-word offset, or an
//                    object aligned below the word size);
//   memories         accesses in two memories;
//   shadow           the memory is a shadow memory;
//   other            any other use (named in the warning);
//   int-to-ptr       program-wide: a ptr.from_int (a pointer without
//                    provenance could address O);
//   non-linear       the memory's chain is not linear, or a memory value
//                    of it is made by an op that is no root or update;
//   root             the chain has not exactly one root in the entry
//                    block of the kinds above.
// `sea.addr.from_int` / `addr.from_bits` make addresses, which index only
// address-indexed memories and never become pointers (ptr.from_int,
// counted above, takes an integer): they cannot address O.
//
// The rewrite, for every private object (decided on the input, before any
// change): each slot (offset, W) becomes `seaimp.var "<object>.<offset>"
// [site] : !seaimp.var<iW>` (entry block), set right after the alloca to
// the slot's initial value: a fresh `sea.nondet "<object>.<offset>"
// [site]` when the root is a sea.mem.nondet, the cell constant repeated
// over W bits when it is a sea.mem.const (only for slots some load reads).
// Each execution of the alloca makes a new object, so a slot starts again
// there (an alloca in a CFG loop). An alloca in the entry block runs once:
// with a nondet root its slots take the variable's own initial value (the
// variable's site; sea-lower-seaimp makes the nondet only if a load reads
// it) and get no set. Each load becomes `seaimp.get`, each
// store `seaimp.set` with its memory result replaced by its memory
// operand. The alloca stays (placement does not change); the pointer
// arithmetic left without uses is dead. sea-lower-seaimp then makes SSA
// values (the variable is in the entry block, its handle used by get /
// set only: what the seaimp verifier admits).
//
// Contract.
//   Accepts: any verified sea.program (meant: CFG form, before
//     sea-lift-loops). Objects that fail the check stay as they are.
//   Produces: no load or store through a promoted object; the program
//     verifies (checked: sea-promote-allocas.postcondition). The result
//     holds seaimp ops when an object was promoted.
//   Reports: the warnings above (and promote.weak-print-mem once when a
//     program with a promoted object has a weak sea.print.mem: it shows
//     the memory, which no longer holds the promoted stores); on stderr,
//     per program,
//     `promote: program=<p> objects=<n> promoted=<p> kept=<k> slots=<s>`
//     and per reason `promote.kept: program=<p> reason=<r> count=<c>`.
//
//===----------------------------------------------------------------------===//

#include "sea/Transforms/PromoteAllocas.h"
#include "PassUtils.h"
#include "sea/Analysis/Wto.h"
#include "sea/Dialect/SeaImp/SeaImpOps.h"
#include "sea/Support/Diag.h"
#include "sea/Support/Log.h"
#include "sea/Support/UnionFind.h"
#include "sea/Transforms/MemChain.h"
#include "sea/Transforms/Passes.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/Verifier.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/raw_ostream.h"

#include <set>

using namespace mlir;

namespace sea {

static constexpr StringLiteral kPass = "sea-promote-allocas";

static constexpr StringLiteral kReasons[] = {
    "loop-op",       "irreducible", "size",      "stored",
    "passed",        "compared",    "converted", "range-op",
    "tracked",       "printed",     "box-body",  "symbolic-offset",
    "out-of-bounds", "pointer",     "width",     "layout",
    "memories",      "shadow",      "other",     "int-to-ptr",
    "non-linear",    "root"};

ArrayRef<StringLiteral> promoteKeepReasons() { return kReasons; }

bool isArrayKeepReason(StringRef reason) {
  return llvm::is_contained({"symbolic-offset", "range-op", "size", "box-body"},
                            reason);
}

static log::Tag logKept("promote.kept-array", 2,
                        "an object kept in memory for an array use");

static unsigned rankOf(StringRef reason) {
  for (unsigned i = 0; i < std::size(kReasons); ++i)
    if (kReasons[i] == reason)
      return i;
  llvm_unreachable("unknown promote reason");
}

namespace {

bool isMem(Value v) { return isa<MemType>(v.getType()); }

/// What is known of one memory class.
struct ClassInfo {
  std::string reason; // empty: usable
  std::string detail;
  Operation *at = nullptr;
  Operation *root = nullptr;
};

std::string opName(Operation *op) { return op->getName().getStringRef().str(); }

} // namespace

struct PrivateObjects::Impl {
  ProgramOp program;
  UnionFind<Value> classes;
  /// a ptr.from_int in the program or a sea.func of its module
  Operation *intToPtr = nullptr;
  bool irreducible = false;
  DenseMap<Value, ClassInfo> info; // by class representative

  explicit Impl(ProgramOp program) : program(program) {
    Region &body = program.getBody();
    for (Block &b : body) {
      for (BlockArgument a : b.getArguments())
        if (isMem(a))
          classes.insert(a);
      for (Operation &op : b) {
        for (Value r : op.getResults())
          if (isMem(r)) {
            classes.insert(r);
            if (Value m = consumedMemOf(&op))
              classes.unite(r, m);
          }
        if (auto br = dyn_cast<BranchOpInterface>(&op))
          for (OpOperand &o : op.getOpOperands())
            if (isMem(o.get()))
              if (std::optional<BlockArgument> arg =
                      br.getSuccessorBlockArgument(o.getOperandNumber()))
                classes.unite(o.get(), *arg);
      }
    }
    auto findIntToPtr = [&](Operation *scope) {
      scope->walk([&](PtrFromIntOp op) {
        if (!intToPtr)
          intToPtr = op;
      });
    };
    findIntToPtr(program);
    irreducible = Wto(body).isIrreducible();
    // reads the module's sea.func ops (a call could inline one), changes
    // nothing outside the program. Defensive: the sea.func verifier admits
    // integer ops only, so no function holds a ptr.from_int today
    if (auto module = program->getParentOfType<ModuleOp>())
      for (auto f : module.getOps<FuncOp>())
        findIntToPtr(f);
  }

  const ClassInfo &classInfo(Value rep) {
    auto it = info.find(rep);
    if (it != info.end())
      return it->second;
    ClassInfo ci = computeClass(rep);
    return info[rep] = ci;
  }

  ClassInfo computeClass(Value rep) {
    ClassInfo ci;
    auto fail = [&](StringRef reason, const Twine &detail, Operation *at) {
      if (!ci.reason.empty())
        return;
      ci.reason = reason.str();
      ci.detail = detail.str();
      ci.at = at;
    };
    auto inClass = [&](Value v) {
      return isMem(v) && classes.contains(v) && classes.find(v) == rep;
    };
    Region &body = program.getBody();
    SmallVector<Operation *> roots;
    // a version that a sea.loop passes out at an exit (the block argument
    // of its exit successor)
    for (Block &b : body)
      for (BlockArgument a : b.getArguments())
        if (inClass(a))
          for (Block *pred : b.getPredecessors())
            if (isa<LoopOp>(pred->getTerminator()))
              fail("loop-op",
                   "a version of the memory comes out of a sea.loop (run "
                   "sea-inline-loops first)",
                   pred->getTerminator());
    for (Block &b : body)
      for (Operation &op : b) {
        if (isa<LoopOp>(&op) && llvm::any_of(op.getOperands(), inClass))
          fail("loop-op",
               "the memory is passed to a sea.loop (run sea-inline-loops "
               "first)",
               &op);
        for (Value r : op.getResults()) {
          if (!inClass(r))
            continue;
          if (isMemRoot(&op))
            roots.push_back(&op);
          else if (!consumedMemOf(&op))
            fail(isa<LoopOp>(&op) ? "loop-op" : "non-linear",
                 opName(&op) + " makes a version of the memory and is no "
                               "root or update",
                 &op);
        }
      }
    if (!ci.reason.empty())
      return ci;
    if (roots.size() != 1) {
      fail("root",
           Twine("the memory has ") + Twine(roots.size()) +
               " roots (one sea.mem.nondet or sea.mem.const in the entry "
               "block is needed)",
           roots.empty() ? program.getOperation() : roots[1]);
      return ci;
    }
    Operation *root = roots.front();
    bool shadow = false;
    if (auto mn = dyn_cast<MemNondetOp>(root))
      shadow = mn.getShadow();
    if (auto mc = dyn_cast<MemConstOp>(root)) {
      shadow = mc.getShadow();
      if (!foldConstant(mc.getValue()))
        fail("root", "a sea.mem.const root whose value is not a constant",
             root);
    }
    if (root->getBlock() != &body.front())
      fail("root", "the memory's root is not in the entry block", root);
    if (shadow)
      fail("shadow", "the memory is a shadow memory", root);
    if (!ci.reason.empty())
      return ci;
    if (std::optional<MemChainViolation> v = checkMemChainLinear(body, inClass))
      fail("non-linear", v->what, v->at);
    ci.root = root;
    return ci;
  }
};

PrivateObjects::PrivateObjects(ProgramOp program)
    : impl(std::make_unique<Impl>(program)) {}
PrivateObjects::~PrivateObjects() = default;

PrivateObject privateObject(AllocaOp alloca) {
  return PrivateObjects(alloca->getParentOfType<ProgramOp>()).check(alloca);
}

PrivateObject PrivateObjects::check(AllocaOp alloca,
                                    const PrivateCheckOptions &opts) {
  assert(!(opts.slots && opts.symbolicOffsets) &&
         "symbolic offsets need slots off");
  PrivateObject out;
  auto keep = [&](StringRef reason, const Twine &detail, Operation *at) {
    // the first reason that is no array reason, apart (the warning)
    if (!isArrayKeepReason(reason) &&
        (out.surprise.empty() || rankOf(reason) < rankOf(out.surprise))) {
      out.surprise = reason.str();
      out.surpriseDetail = detail.str();
      out.surpriseAt = at;
    }
    if (!out.reason.empty() && rankOf(out.reason) <= rankOf(reason))
      return;
    out.reason = reason.str();
    out.detail = detail.str();
    out.at = at;
  };
  Region &body = impl->program.getBody();
  if (alloca->getParentRegion() != &body) {
    keep(alloca->getParentOfType<LoopOp>() ? "loop-op" : "other",
         "the object is allocated in a nested region (in a sea.loop: run "
         "sea-inline-loops first)",
         alloca);
    return out;
  }
  if (opts.slots && impl->irreducible && alloca->getBlock() != &body.front())
    keep("irreducible",
         "the object is allocated outside the entry block of an irreducible "
         "program (no loop contexts: a nondet would repeat its value where a "
         "new object has fresh cells)",
         alloca);
  // a size that is not a constant keeps O, but the walk still runs: its
  // other reasons may be warnings (a stored pointer); without a size, only
  // a negative constant offset is out of bounds
  std::optional<APInt> sizeC = foldConstant(alloca.getSize());
  const bool sizeKnown = sizeC && sizeC->getActiveBits() <= 63;
  if (!sizeKnown)
    keep("size", "the object's size is not a constant", alloca);
  const __int128 size = sizeKnown ? __int128(sizeC->getZExtValue()) : 0;
  unsigned ptrWidth = cast<PtrType>(alloca.getType()).getWidth();
  const __int128 half = __int128(1) << (ptrWidth - 1);

  // the pointers derived from O, with their offsets (none: not a constant,
  // opts.symbolicOffsets only)
  SmallVector<std::pair<Value, std::optional<__int128>>> work{
      {alloca.getResult(), 0}};
  std::set<PromoteSlotKey> slots;
  llvm::SmallSetVector<Value, 2> mems;
  auto constOf = [&](Value v) -> std::optional<__int128> {
    std::optional<APInt> c = foldConstant(v);
    if (!c || c->getBitWidth() > 64)
      return std::nullopt;
    return __int128(c->getSExtValue());
  };
  while (!work.empty()) {
    auto [ptr, offB] = work.pop_back_val();
    const std::optional<__int128> off = offB;
    for (OpOperand &use : ptr.getUses()) {
      Operation *user = use.getOwner();
      bool top = user->getParentRegion() == &body;
      auto derived = [&](Value result, std::optional<__int128> o) {
        if (!o) {
          if (opts.symbolicOffsets)
            work.push_back({result, std::nullopt});
          else
            keep("symbolic-offset",
                 opName(user) + " of the object with a non-constant offset",
                 user);
          return;
        }
        if (*o < 0 || (sizeKnown && *o > size)) {
          keep("out-of-bounds",
               opName(user) + " makes a pointer outside the object", user);
          return;
        }
        work.push_back({result, *o});
      };
      auto access = [&](Operation *op, Value mem, Type type) {
        if (!top) {
          keep(op->getParentOfType<BoxAllOp>() ? "box-body" : "other",
               opName(op) + " of the object in a nested region", op);
          return;
        }
        auto it = dyn_cast<IntegerType>(type);
        if (!it) {
          keep("pointer", opName(op) + " of a pointer or address", op);
          return;
        }
        unsigned bytes = it.getWidth() / 8;
        if (it.getWidth() % 8 || (off && sizeKnown && *off + bytes > size)) {
          keep("out-of-bounds",
               opName(op) + " of bytes outside the object (offset " +
                   (off ? Twine(int64_t(*off)) : Twine("?")) + ", " +
                   Twine(bytes) + " bytes, size " + Twine(int64_t(size)) + ")",
               op);
          return;
        }
        if (off)
          slots.insert({int64_t(*off), it.getWidth()});
        else
          out.symbolic = true;
        mems.insert(mem);
        out.accesses.push_back(op);
      };
      if (auto add = dyn_cast<PtrAddOp>(user)) {
        std::optional<__int128> c = constOf(add.getOffset());
        derived(add.getResult(),
                c && off ? std::optional<__int128>(*off + *c) : std::nullopt);
      } else if (auto pi = dyn_cast<PtrIndexOp>(user)) {
        std::optional<__int128> sum = pi.getOffset();
        bool flagged = pi.getInbounds() || pi.getNusw() || pi.getNuw();
        bool broken = flagged && (*sum < -half || *sum >= half);
        for (auto [idx, stride] : llvm::zip(pi.getIndices(), pi.getStrides())) {
          std::optional<__int128> i = constOf(idx);
          if (!i) {
            sum.reset();
            break;
          }
          __int128 p = *i * __int128(stride);
          broken |= flagged && (p < -half || p >= half);
          broken |= pi.getNuw() && (*i < 0 || p < 0);
          *sum += p;
        }
        if (sum) {
          broken |= flagged && (*sum < -half || *sum >= half);
          broken |= pi.getNuw() && *sum < 0;
          if (broken) {
            keep("out-of-bounds",
                 "a flagged sea.ptr.index whose constant offset breaks its "
                 "promise",
                 user);
            continue;
          }
        }
        derived(pi.getResult(), sum && off
                                    ? std::optional<__int128>(*off + *sum)
                                    : std::nullopt);
      } else if (auto ld = dyn_cast<LoadOp>(user)) {
        access(ld, ld.getMem(), ld.getType());
      } else if (auto st = dyn_cast<StoreOp>(user)) {
        if (use.get() == st.getValue())
          keep("stored", "the object's pointer is stored", st);
        else if (st.getTracked())
          keep("tracked", "a tracked store to the object", st);
        else
          access(st, st.getMem(), st.getValue().getType());
      } else if (isa<MemSetOp, MemMoveOp, MemHavocOp, MemFillOp, BoxSetOp>(
                     user)) {
        keep("range-op", opName(user) + " through the object", user);
      } else if (isa<IsModifiedOp, ResetModifiedOp>(user)) {
        keep("tracked", opName(user) + " of the object", user);
      } else if (isa<PtrCmpOp, PtrDiffOp>(user)) {
        keep("compared", opName(user) + " of the object's pointer", user);
      } else if (isa<PtrToIntOp, PtrBaseOp, PtrDereferenceableOp, ShadowKeyOp>(
                     user)) {
        keep("converted", opName(user) + " of the object's pointer", user);
      } else if (isa<LoopOp>(user)) {
        keep("loop-op",
             "the object's pointer is an operand of a sea.loop (run "
             "sea-inline-loops first)",
             user);
      } else if (isa<SelectOp, BranchOpInterface, CallOp, ApplyOp,
                     StructCreateOp, StructInsertOp, FreeOp>(user)) {
        keep("passed", "the object's pointer is passed to " + opName(user),
             user);
      } else if (isa<PrintMemOp>(user)) {
        keep("printed", "a sea.print.mem through the object", user);
      } else if (isa<PrintOp>(user)) {
        // shows the pointer, which does not change
      } else {
        keep("other", "the object's pointer is used by " + opName(user), user);
      }
    }
  }
  // slots: pairwise equal or disjoint
  if (opts.slots) {
    std::optional<PromoteSlotKey> prev;
    for (const PromoteSlotKey &s : slots) {
      if (prev && prev->offset + prev->width / 8 > s.offset)
        keep("width",
             "two accesses of the object overlap and are not equal (offset " +
                 Twine(prev->offset) + " i" + Twine(prev->width) + ", offset " +
                 Twine(s.offset) + " i" + Twine(s.width) + ")",
             alloca);
      if (!prev || s.offset + s.width / 8 > prev->offset + prev->width / 8)
        prev = s;
    }
  }
  // the memory
  if (mems.size()) {
    SmallVector<Value> reps;
    for (Value m : mems) {
      Value r = impl->classes.find(m);
      if (!llvm::is_contained(reps, r))
        reps.push_back(r);
    }
    if (reps.size() > 1) {
      keep("memories", "the object is accessed in two memories", alloca);
    } else {
      auto mt = cast<MemType>(mems.front().getType());
      bool bytes = mt.isByteCells();
      bool words = mt.getLayout() == MemLayout::aligned &&
                   mt.getUnitType().getWidth() == 8;
      if (!opts.slots) {
        // isolation keeps every access (on another memory of the same
        // type): the layout's checks are the same in both programs
      } else if (!bytes && !words)
        keep("layout",
             "the object's memory has no byte cells (exact i8, or aligned "
             "words)",
             alloca);
      else if (words) {
        // the interpreter checks a word access's alignment (the object's
        // alignment and the offset): a dropped access must not be one
        // that fails it
        if (alloca.getAlign() % mt.getCellUnits())
          keep("layout", "the object is less aligned than the memory's words",
               alloca);
        for (const PromoteSlotKey &s : slots)
          if (s.offset % mt.getCellUnits()) {
            keep("layout", "an access of the object at a non-word offset",
                 alloca);
            break;
          }
      }
      const ClassInfo &ci = impl->classInfo(reps.front());
      if (!ci.reason.empty())
        keep(ci.reason, ci.detail, ci.at);
      out.root = ci.root;
    }
  }
  if (impl->intToPtr)
    keep("int-to-ptr",
         "the program has a sea.ptr.from_int (a pointer without provenance "
         "could address the object)",
         impl->intToPtr);
  if (!out.reason.empty()) {
    out.slots.clear();
    out.accesses.clear();
    out.root = nullptr;
    out.symbolic = false;
    return out;
  }
  if (opts.slots)
    out.slots.assign(slots.begin(), slots.end());
  return out;
}

//===----------------------------------------------------------------------===//
// The rewrite
//===----------------------------------------------------------------------===//

static std::string objectName(AllocaOp a) {
  if (std::optional<StringRef> l = a.getLabel())
    return l->str();
  return "alloca." + std::to_string(a.getSite());
}

FailureOr<PromoteCounts> promoteAllocas(ProgramOp program, bool report) {
  if (failed(refuseFloatValues(program, "promote", "sea-promote-allocas")))
    return failure();
  PromoteCounts counts;
  SmallVector<AllocaOp> allocas;
  program.walk([&](AllocaOp a) { allocas.push_back(a); });
  SmallVector<std::pair<AllocaOp, PrivateObject>> promote;
  {
    PrivateObjects check(program);
    for (AllocaOp a : allocas) {
      PrivateObject r = check.check(a);
      ++counts.objects;
      counts.verdict[a.getSite()] = r.reason;
      if (!r) {
        ++counts.kept;
        ++counts.keptBy[r.reason];
        // a reason that is no array reason warns, also behind a counted
        // array reason
        if (!r.surprise.empty())
          diag::warn(
              "promote.kept-" + r.surprise,
              Twine(kPass) + ": " + objectName(a) +
                  " stays in memory: " + r.surpriseDetail +
                  (r.surprise == r.reason ? ""
                                          : " (counted as " + r.reason + ")"),
              (r.surpriseAt ? r.surpriseAt : a.getOperation())->getLoc());
        else
          SEA_LOG(logKept, log::Object)
              .msg("kept")
              .kv("object", objectName(a))
              .kv("reason", r.reason)
              .kv("detail", r.detail)
              .at((r.at ? r.at : a.getOperation())->getLoc());
        continue;
      }
      ++counts.promoted;
      counts.slots += r.slots.size();
      promote.push_back({a, std::move(r)});
    }
  }

  // a weak print.mem names a memory, not an object: after the promotion
  // it shows the promoted cells as the memory holds them (no longer
  // written); prints change nothing
  if (!promote.empty()) {
    Operation *weak = nullptr;
    program.walk([&](PrintMemOp pm) {
      if (!weak && !pm.isStrong())
        weak = pm;
    });
    if (weak)
      diag::warn("promote.weak-print-mem",
                 Twine(kPass) +
                     ": a weak sea.print.mem in a program with promoted "
                     "objects shows their cells without the promoted stores",
                 weak->getLoc());
  }

  // fresh sites: above every site of the program
  uint64_t nextSite = 0;
  program.walk([&](NondetSiteOpInterface op) {
    if (std::optional<uint64_t> s = op.getSite())
      nextSite = std::max(nextSite, *s + 1);
  });

  MLIRContext *ctx = program.getContext();
  Block &entry = program.getBody().front();
  OpBuilder entryB(&entry, entry.begin());
  for (auto &entryPair : promote) {
    AllocaOp alloca = entryPair.first;
    PrivateObject &obj = entryPair.second;
    std::string name = objectName(alloca);
    // the slot of each access, and which slots a load reads
    std::map<PromoteSlotKey, Value> vars;
    std::set<PromoteSlotKey> read;
    auto slotOf = [&](Operation *op) {
      // the access's bytes are one slot (the check made them so); find it
      // by the offset the check computed again from the address
      Value addr = isa<LoadOp>(op) ? cast<LoadOp>(op).getAddr()
                                   : cast<StoreOp>(op).getAddr();
      __int128 off = 0;
      while (addr != alloca.getResult()) {
        Operation *def = addr.getDefiningOp();
        if (auto add = dyn_cast<PtrAddOp>(def)) {
          off += foldConstant(add.getOffset())->getSExtValue();
          addr = add.getPtr();
        } else {
          auto pi = cast<PtrIndexOp>(def);
          off += pi.getOffset();
          for (auto [idx, stride] : llvm::zip(pi.getIndices(), pi.getStrides()))
            off += __int128(foldConstant(idx)->getSExtValue()) * stride;
          addr = pi.getBase();
        }
      }
      Type t = isa<LoadOp>(op) ? cast<LoadOp>(op).getType()
                               : cast<StoreOp>(op).getValue().getType();
      return PromoteSlotKey{int64_t(off), t.getIntOrFloatBitWidth()};
    };
    for (Operation *op : obj.accesses)
      if (isa<LoadOp>(op))
        read.insert(slotOf(op));
    OpBuilder atAlloca(ctx);
    atAlloca.setInsertionPointAfter(alloca);
    for (const PromoteSlotKey &s : obj.slots) {
      std::string vname = name + "." + std::to_string(s.offset);
      auto it = IntegerType::get(ctx, s.width);
      PromotedSlot ps{alloca.getSite(), s, nextSite++, std::nullopt,
                      std::nullopt};
      Value var = imp::VarOp::create(
          entryB, alloca.getLoc(), imp::VarType::get(ctx, it),
          entryB.getStringAttr(vname),
          entryB.getI64IntegerAttr(int64_t(ps.varSite)), Value(), UnitAttr());
      vars[s] = var;
      bool inEntry = alloca->getBlock() == &entry;
      if (read.count(s) && inEntry && isa<MemNondetOp>(obj.root)) {
        // the alloca runs once: the variable's own initial value, a nondet
        // with its name and site that sea-lower-seaimp makes when a load
        // reads it
        ps.initSite = ps.varSite;
      } else if (read.count(s)) {
        Value init;
        if (isa<MemNondetOp>(obj.root)) {
          ps.initSite = nextSite++;
          init = NondetOp::create(
              atAlloca, alloca.getLoc(), it, atAlloca.getStringAttr(vname),
              atAlloca.getI64IntegerAttr(*ps.initSite), alloca.getCtxAttr());
        } else {
          APInt cell = *foldConstant(cast<MemConstOp>(obj.root).getValue());
          ps.splat = APInt::getSplat(s.width, cell);
          init = ConstOp::create(atAlloca, alloca.getLoc(), it,
                                 IntegerAttr::get(it, *ps.splat));
        }
        imp::SetOp::create(atAlloca, alloca.getLoc(), var, init);
      }
      counts.promotedSlots.push_back(ps);
    }
    for (Operation *op : obj.accesses) {
      PromoteSlotKey s = slotOf(op);
      Value var = vars.at(s);
      OpBuilder b(op);
      if (auto ld = dyn_cast<LoadOp>(op)) {
        Value v = imp::GetOp::create(b, ld.getLoc(), ld.getType(), var);
        ld.getResult().replaceAllUsesWith(v);
      } else {
        auto st = cast<StoreOp>(op);
        imp::SetOp::create(b, st.getLoc(), var, st.getValue());
        st.getResult().replaceAllUsesWith(st.getMem());
      }
      op->erase();
    }
  }

  // postcondition: no load or store through a promoted object; verifies
  for (auto &[alloca, obj] : promote) {
    SmallVector<Value> work{alloca.getResult()};
    while (!work.empty()) {
      Value p = work.pop_back_val();
      for (Operation *user : p.getUsers()) {
        if (isa<LoadOp, StoreOp>(user))
          return postconditionFailed(kPass, "an access of a promoted object",
                                     user);
        if (isa<PtrAddOp, PtrIndexOp>(user))
          work.push_back(user->getResult(0));
      }
    }
  }
  if (!promote.empty() && failed(verify(program)))
    return postconditionFailed(kPass, "the program does not verify", program);

  if (report) {
    // one write per program (programs may run in parallel)
    std::string text;
    llvm::raw_string_ostream os(text);
    os << "promote: program=" << program.getSymName()
       << " objects=" << counts.objects << " promoted=" << counts.promoted
       << " kept=" << counts.kept << " slots=" << counts.slots << "\n";
    for (const auto &[r, c] : counts.keptBy)
      os << "promote.kept: program=" << program.getSymName() << " reason=" << r
         << " count=" << c << "\n";
    llvm::errs() << text;
  }
  return counts;
}

namespace {

class PromoteAllocasPass
    : public PassWrapper<PromoteAllocasPass, OperationPass<ProgramOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(PromoteAllocasPass)

  StringRef getArgument() const final { return "sea-promote-allocas"; }
  StringRef getDescription() const final {
    return "Promote private sea.alloca cells (a syntactic escape check, no "
           "alias analysis) to seaimp integer variables, one per slot; "
           "run sea-lower-seaimp next (docs/design/PromoteAllocas.md)";
  }
  void getDependentDialects(DialectRegistry &registry) const override {
    registry.insert<SeaDialect, imp::SeaImpDialect>();
  }
  void runOnOperation() override {
    if (failed(promoteAllocas(getOperation(), /*report=*/true)))
      signalPassFailure();
  }
};

} // namespace

std::unique_ptr<Pass> createPromoteAllocasPass() {
  return std::make_unique<PromoteAllocasPass>();
}

} // namespace sea
