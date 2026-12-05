// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- LowerFatPointers.cpp - object metadata as explicit values -*- C++
//-*-===//
//
// sea.ptr.base and sea.ptr.dereferenceable ask for a pointer's object,
// which an address does not keep. This pass makes the object metadata
// explicit at the abstract level, as SeaHorn's fat pointers (address,
// offset, size), so placement can then run unchanged: every pointer value
// gets two companion integers of the pointer width, its offset in its
// object and the object's size, computed alongside it:
//   alloca/malloc n, global      -> (0, size);  func_addr, null, from_int
//                                   -> (0, 0)
//   ptr.add p, o                 -> (off(p) + o, size(p))
//   select / block arguments     -> the same choice of companions
//   load of a pointer at q in m  -> read from m's companion memories at q
// and every memory that stores pointers gets two companion memories (the
// offset and size of the pointer stored at each address): metadata that
// travels with the data, so a pointer store writes all three, memmove
// copies all three, and memset / memhavoc zero the companions over their
// range. A companion memory has the keyed layout (a pointer-width cell at
// every byte address, independent cells), so its accesses are never split
// or widened. A companion access carries the data access's `align` (and
// memmove's src_align): the promise is about the address, which the two
// share. Without it the companion memories were never widened, and 63 % of
// their accesses on vcc were split into bytes in the measured corpus. Then
//   sea.ptr.base p               -> ptr.add p, -off(p)
//   sea.ptr.dereferenceable p, n -> p != null and off <= size and
//                                   n <= size - off
// After placement the triple is SeaHorn's (address, offset, size).
//
// Contract.
//   Accepts: abstract programs with structs scalarized (sea-scalarize-
//     structs) and no pointer-valued op other than those above
//     (fat.unsupported); pointers must not flow through unreachable blocks;
//     a pointer loaded or stored has the width of its memory's index
//     (fat.mixed-pointer-width: a companion cell has the index width, and a
//     keyed access is one cell). Checked whenever the pass lowers
//     anything (a program with no sea.ptr.base / dereferenceable is left
//     alone); sea-place-static refuses mixed widths anyway.
//   Produces: no sea.ptr.base / sea.ptr.dereferenceable (checked); the
//     companions are ordinary values and memories (dead ones are harmless).
//   Not modeled: an integer store into a pointer-holding memory (a store,
//     memset, fill, box.set) leaves the companions at that address
//     unchanged; the
//     abstract semantics stops on a pointer load from such cells, but the
//     VC does not: the loaded pointer has the address of the cell's bytes
//     and the metadata of the pointer stored there before. So do a pointer
//     store over part of a stored pointer (the companions are keyed by the
//     store's address: the covered pointer's stay) and, with free roots
//     (below), a cell no pointer was stored to (the program's own assumes
//     about a loaded pointer constrain the free companions). Each query of
//     such metadata (a sea.ptr.base or sea.ptr.dereferenceable of a
//     pointer loaded from memory, through ptr.add / ptr.index / select /
//     block arguments) without the address check below rests on the named
//     assumption ptr-meta-intact: counted on the program (kPtrMetaAttr;
//     PtrMetaCounts decides; sea-vc's assume.ptr-meta-intact, --check-inb's
//     under=), unless the syntactic condition of zero roots below holds.
//     Clearing the companions at every integer store was rejected: a cost
//     on every integer store, and its reach depends on the alignment of the
//     stores; strict aliasing (and a static analysis to come) is the way
//     to rule integer writes over pointers out.
//   Roots (ptr-meta-root, sea-vc --ptr-meta-root): the companions of a
//     root memory (sea.mem.nondet, sea.mem.const; a program's entry block
//     has no arguments, so there is no other root). zero (default):
//     constant 0, the metadata of a pointer made from an integer (from_int,
//     ptr.nondet: (0, 0)). A pointer loaded from a never-written cell has
//     size 0 and is not dereferenceable: every dereferenceable of a
//     non-empty range is false, also in the program's own assumes. Reading
//     metadata no write made is a read without a write, and a pointer must
//     point to something: a harness makes its input pointers from objects,
//     not from unwritten memory. One that does becomes vacuous there; a
//     pointer load from a memory no pointer store, memset or fill reaches
//     (def-use, through memmove sources and block arguments; a memset or a
//     fill gives the bytes a value, e.g. a zero-initialized global: a
//     genuine null) is warned fat.ptr-load-unwritten and counted
//     (unwritten_loads). free: unconstrained nondet memories
//     (sites "fat.offset", "fat.size"), the behaviour before zero was the
//     default; every unchecked query of a loaded pointer names
//     ptr-meta-intact. Invariant with zero roots, when the program has no
//     integer write (int_writes) and no partial pointer write
//     (partial_ptr_writes) into a pointer-holding memory: at every
//     address q, the companions are (0, 0) or those of the pointer P stored
//     whole at q whose bytes the cell holds. Root: (0, 0). A pointer store has
//     align >= the pointer's size (else it is partial), so it starts at a
//     multiple of the size and covers no other stored pointer's cell partly: it
//     writes P's bytes and companions at q, and the other addresses it covers
//     are not multiples of the size, where no pointer was stored (their
//     companions are (0, 0)). A whole memmove (both aligns >= the size, length
//     a constant multiple of it) copies bytes and companions of whole cells
//     together, and keeps addresses' residues modulo the size. memset /
//     memhavoc / fill count as integer writes. So a loaded pointer's metadata
//     is its cell's pointer's, or that of a pointer made from the loaded bytes,
//     which no bounds check of a non-empty access passes: the queries need
//     no ptr-meta-intact (PtrMetaCounts::metaIntactBySyntax; root_zero in
//     kPtrMetaAttr).
//   ptr-meta-addr=check (sea-vc --ptr-meta-addr=check): a third companion,
//     the address the metadata belongs to: of a pointer, null (its own
//     address, by construction) unless loaded from memory, then the
//     address read from the cell's address companion, moved by ptr.add /
//     ptr.index like the offset; of a memory, a third keyed memory written
//     by pointer stores (ptr.to_int of the stored pointer, or its recorded
//     address), copied by memmove, zeroed by memset / memhavoc, nondet
//     ("fat.addr") at the root. A sea.ptr.dereferenceable that sea-check-inb
//     marked (kInbDerefAttr) of a loaded pointer p lowers to
//     `to_int(p) == addr(p) && <the bounds check>`: stale metadata fails
//     the check, unless the cell's bytes are the address of the old
//     pointer, which the metadata then describes. Placement's redzone
//     keeps the addresses of a pointer in its object or one past its end
//     out of every other object, so such bytes, copied from a pointer into
//     another object, never pass. Bytes of a pointer outside its object
//     and past its end (pointer arithmetic without inbounds) can equal an
//     address in the old pointer's object: the check passes on that
//     object's metadata, while --seam's load resolution sees the copied
//     pointer's object (an integer load keeps the pointer it reads). So
//     the checks rest on the named assumption ptr-int-copy-inb, pointer
//     bytes that reach another pointer's cell other than whole come from
//     pointers in their object or one past their end, when the program
//     has an integer load from a pointer-holding memory and an integer
//     write into one (int_loads, int_writes), or a pointer store or
//     memmove into one that may cover part of a stored pointer
//     (partial_ptr_writes: align below the pointer's size; the trusted
//     align of the others is counted, aligned_ptr_writes). A root cell
//     needs nothing: its address companion is free, so the check can fail.
//     The program's own queries are not marked (one in an assume must not
//     be strengthened) and stay unchecked.
//
//===----------------------------------------------------------------------===//

#include "PassUtils.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Support/Diag.h"
#include "sea/Transforms/Passes.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/RegionGraphTraits.h"
#include "mlir/Pass/Pass.h"

#include "llvm/ADT/PostOrderIterator.h"

using namespace mlir;

namespace sea {
/// The type of a companion memory of data memory \p t: a cell of the
/// pointer width at every byte address (the keyed layout):
/// a companion access is one cell at the pointer's address, never split or
/// widened, and is independent of the data memory's layout.
static MemType companionType(MemType t) {
  unsigned w = bitWidthOf(t.getIndex());
  return MemType::get(t.getContext(), t.getIndex(),
                      IntegerType::get(t.getContext(), w), MemLayout::keyed);
}

namespace {

class LowerFatPointersPass
    : public PassWrapper<LowerFatPointersPass, OperationPass<ProgramOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(LowerFatPointersPass)

  LowerFatPointersPass() = default;
  LowerFatPointersPass(const LowerFatPointersPass &o) : PassWrapper(o) {}
  LowerFatPointersPass(PtrMetaAddr mode, PtrMetaRoot root) {
    ptrMetaAddr = mode == PtrMetaAddr::Check ? "check" : "off";
    ptrMetaRoot = root == PtrMetaRoot::Zero ? "zero" : "free";
  }

  Option<std::string> ptrMetaAddr{
      *this, "ptr-meta-addr",
      llvm::cl::desc("off (default: no address companion; the queries on "
                     "loaded pointers rest on ptr-meta-intact) or check (a "
                     "third companion, the address the metadata belongs to; "
                     "the bounds checks of sea-check-inb also check it)"),
      llvm::cl::init("off")};
  Option<std::string> ptrMetaRoot{
      *this, "ptr-meta-root",
      llvm::cl::desc("zero (default: the offset / size companions of a root "
                     "memory are constant 0, so a pointer loaded from a cell "
                     "no pointer was stored to has size 0 and is not "
                     "dereferenceable) or free (unconstrained)"),
      llvm::cl::init("zero")};

  StringRef getArgument() const final { return "sea-lower-fat-pointers"; }
  StringRef getDescription() const final {
    return "Make pointer offsets and object sizes explicit (fat pointers), "
           "so sea.ptr.base / dereferenceable can be placed";
  }

  void runOnOperation() override;

private:
  Value find(Value v) {
    Value &p = parent[v];
    if (!p)
      p = v;
    return p == v ? v : (p = find(p));
  }
  void unite(Value a, Value b) { parent[find(a)] = find(b); }

  llvm::DenseMap<Value, Value> parent;
};

/// Companions: of a pointer, its offset and size; of a memory, its offset
/// and size memories. With ptr-meta-addr=check also `addr`: of a memory,
/// its address memory; of a pointer, the address its metadata belongs to,
/// null when that is the pointer's own address by construction (a pointer
/// not loaded from memory, and ptr.add / ptr.index of one). `loaded`: the
/// pointer's metadata may come from memory (any mode).
struct Pair {
  Value off, size, addr;
  bool loaded = false;
};

void LowerFatPointersPass::runOnOperation() {
  ProgramOp program = getOperation();
  bool any = false;
  program.walk([&](Operation *op) {
    any = any || isa<PtrBaseOp, PtrDereferenceableOp>(op);
  });
  if (!any)
    return;
  if (ptrMetaAddr != "off" && ptrMetaAddr != "check") {
    diag::error("fat.ptr-meta-addr",
                "sea-lower-fat-pointers: ptr-meta-addr must be off or check, "
                "not '" +
                    ptrMetaAddr.getValue() + "'",
                program.getLoc());
    return signalPassFailure();
  }
  if (ptrMetaRoot != "free" && ptrMetaRoot != "zero") {
    diag::error("fat.ptr-meta-root",
                "sea-lower-fat-pointers: ptr-meta-root must be free or zero, "
                "not '" +
                    ptrMetaRoot.getValue() + "'",
                program.getLoc());
    return signalPassFailure();
  }
  const bool withAddr = ptrMetaAddr == "check";
  const bool rootZero = ptrMetaRoot == "zero";
  parent.clear();
  auto isPtr = [](Value v) { return isa<PtrType>(v.getType()); };
  auto isMem = [](Value v) { return isa<MemType>(v.getType()); };

  // Memories that hold pointers (def-use classes).
  program.walk([&](Operation *op) {
    if (isa<StoreOp, MemSetOp, MemMoveOp, MemHavocOp, MemFillOp, BoxSetOp,
            ResetModifiedOp>(op))
      unite(op->getOperand(0), op->getResult(0));
    if (auto mv = dyn_cast<MemMoveOp>(op))
      unite(mv.getSrc(), mv.getMem());
    if (auto br = dyn_cast<BranchOpInterface>(op))
      for (unsigned i = 0, n = op->getNumSuccessors(); i < n; ++i) {
        SuccessorOperands ops = br.getSuccessorOperands(i);
        for (unsigned j = 0, m = ops.size(); j < m; ++j)
          if (Value in = ops[j]; in && isMem(in))
            unite(in, op->getSuccessor(i)->getArgument(j));
      }
  });
  llvm::DenseSet<Value> holdsPtrs;
  uint64_t ptrLoads = 0; // pointer loads (kPtrMetaAttr)
  bool ok = true;
  // a companion cell has the memory's index width and holds the offset or
  // size of one pointer (keyed: one cell per access), so a pointer of
  // another width has no companion cell
  auto checkWidth = [&](Operation *op, Value mem, Value ptr) {
    unsigned pw = cast<PtrType>(ptr.getType()).getWidth();
    unsigned iw = cast<MemType>(mem.getType()).getIndexWidth();
    if (pw == iw)
      return;
    diag::error("fat.mixed-pointer-width",
                "sea-lower-fat-pointers: a " + std::to_string(pw) +
                    "-bit pointer in a memory indexed by " +
                    std::to_string(iw) +
                    "-bit addresses (companion cells have the index width)",
                op->getLoc());
    ok = false;
  };
  program.walk([&](Operation *op) {
    if (auto st = dyn_cast<StoreOp>(op); st && isPtr(st.getValue())) {
      holdsPtrs.insert(find(st.getMem()));
      checkWidth(op, st.getMem(), st.getValue());
    }
    if (auto ld = dyn_cast<LoadOp>(op); ld && isPtr(ld.getResult())) {
      ++ptrLoads;
      holdsPtrs.insert(find(ld.getMem()));
      checkWidth(op, ld.getMem(), ld.getResult());
    }
    for (Type t : op->getResultTypes())
      if (isa<StructType>(t)) {
        diag::error("fat.unsupported",
                    "sea-lower-fat-pointers needs structs scalarized first",
                    op->getLoc());
        ok = false;
      }
  });
  if (!ok)
    return signalPassFailure();
  auto needsMem = [&](Value v) {
    return isMem(v) && holdsPtrs.contains(find(v));
  };
  // The ways a pointer's bytes can reach a cell whose companions belong to
  // another pointer (check mode's ptr-int-copy-inb; syntactic, by def-use
  // class: conservative): integer loads from a pointer-holding memory and
  // integer writes into one (a store of an integer, memset, memhavoc,
  // fill), which together copy bytes as integers; pointer writes that may
  // cover part of a stored pointer (partialPtrWrites: a pointer store
  // whose align is less than the pointer's size, a memmove whose
  // destination or source align is, or whose length is not a constant
  // multiple of it). The others (alignedPtrWrites) cover whole pointer
  // cells only because their align says so: the trusted front-end
  // annotation, counted.
  uint64_t intWrites = 0, intLoads = 0, partialPtrWrites = 0,
           alignedPtrWrites = 0;
  auto alignedTo = [](std::optional<uint64_t> a, uint64_t k) {
    return a && *a >= k;
  };
  program.walk([&](Operation *op) {
    if (auto st = dyn_cast<StoreOp>(op)) {
      if (!needsMem(st.getMem()))
        return;
      if (!isPtr(st.getValue())) {
        ++intWrites;
        return;
      }
      uint64_t k = cast<PtrType>(st.getValue().getType()).getWidth() / 8;
      ++(alignedTo(st.getAlign(), k) ? alignedPtrWrites : partialPtrWrites);
    } else if (auto mv = dyn_cast<MemMoveOp>(op)) {
      if (!needsMem(mv.getMem()))
        return;
      uint64_t k = cast<MemType>(mv.getMem().getType()).getIndexWidth() / 8;
      std::optional<APInt> len = foldConstant(mv.getLen());
      bool whole = alignedTo(mv.getAlign(), k) &&
                   alignedTo(mv.getSrcAlign(), k) && len &&
                   len->getActiveBits() <= 64 && len->getZExtValue() % k == 0;
      ++(whole ? alignedPtrWrites : partialPtrWrites);
    } else if (isa<MemSetOp, MemHavocOp, MemFillOp, BoxSetOp>(op)) {
      intWrites += needsMem(op->getOperand(0));
    } else if (auto ld = dyn_cast<LoadOp>(op)) {
      intLoads += !isPtr(ld.getResult()) && needsMem(ld.getMem());
    }
  });

  // ptr-meta-root=zero: a pointer load from a memory value no pointer
  // store, memset or fill reaches reads the root's companions, the zeros a
  // memhavoc wrote, or zeros a memmove copied from such a memory, over
  // bytes no write gave a value: the loaded pointer has size 0, so it is
  // not dereferenceable, and nothing in the program made it. A memset or a
  // fill gives the bytes a value (SeaHorn exports a zero-initialized
  // global as a memset over a nondet root: a pointer loaded there is a
  // genuine null), so their results count as written; roots and memhavoc
  // do not. Syntactic and conservative: a memory value is written when a
  // pointer store, memset or fill made it, or it is made from a written
  // one (any op's memory result, a block argument it is passed to); an op
  // with a memory result other than a root, a store, memmove, memhavoc or
  // reset_modified counts as written. A load warned here may still sit on
  // no path that matters.
  uint64_t unwrittenLoads = 0;
  if (rootZero && ptrLoads) {
    llvm::DenseSet<Value> written;
    SmallVector<Value> work;
    auto mark = [&](Value v) {
      if (isMem(v) && written.insert(v).second)
        work.push_back(v);
    };
    program.walk([&](Operation *op) {
      if (auto st = dyn_cast<StoreOp>(op); st && isPtr(st.getValue()))
        mark(st.getResult());
      else if (!isa<MemNondetOp, MemConstOp, StoreOp, MemMoveOp, MemHavocOp,
                    ResetModifiedOp>(op))
        for (Value r : op->getResults())
          mark(r);
    });
    while (!work.empty()) {
      Value v = work.pop_back_val();
      for (OpOperand &use : v.getUses()) {
        Operation *user = use.getOwner();
        if (auto br = dyn_cast<BranchOpInterface>(user)) {
          for (unsigned i = 0, n = user->getNumSuccessors(); i < n; ++i) {
            SuccessorOperands ops = br.getSuccessorOperands(i);
            for (unsigned j = 0, m = ops.size(); j < m; ++j)
              if (ops[j] == v)
                mark(user->getSuccessor(i)->getArgument(j));
          }
          continue;
        }
        for (Value r : user->getResults())
          mark(r);
      }
    }
    program.walk([&](LoadOp ld) {
      if (!isPtr(ld.getResult()) || written.contains(ld.getMem()))
        return;
      ++unwrittenLoads;
      diag::warn("fat.ptr-load-unwritten",
                 "a pointer loaded from memory no pointer was stored to "
                 "before the load has no object (size 0): any assume that "
                 "it is dereferenceable is false",
                 ld.getLoc());
    });
  }

  MLIRContext *ctx = &getContext();
  OpBuilder b(ctx);
  llvm::DenseMap<Value, Pair> fat; // pointer or memory -> companions
  // fresh nondet sites, after every site in the program
  uint64_t nextSite = 0;
  program.walk([&](Operation *op) {
    if (auto site = op->getAttrOfType<IntegerAttr>("site"))
      nextSite = std::max<uint64_t>(nextSite, site.getInt() + 1);
  });
  auto intOf = [&](Value p) {
    return IntegerType::get(ctx, cast<PtrType>(p.getType()).getWidth());
  };
  auto cst = [&](Location loc, Type t, const APInt &v) -> Value {
    return ConstOp::create(b, loc, t, IntegerAttr::get(t, v));
  };
  auto zero = [&](Location loc, Type t) {
    return cst(loc, t, APInt::getZero(t.getIntOrFloatBitWidth()));
  };

  // the address of p as an integer (the metadata's address of a pointer
  // whose addr companion is null: its own)
  auto addrOf = [&](Location loc, Value p, const Pair &c) -> Value {
    if (c.addr)
      return c.addr;
    return PtrToIntOp::create(b, loc, intOf(p), p);
  };
  // queries (ptr.base / dereferenceable) of loaded pointers without an
  // address check, and with one (kPtrMetaAttr)
  uint64_t unchecked = 0, addrChecks = 0;

  // Companion block arguments first, appended in the order of their values.
  // A pointer argument counts as loaded when the program loads a pointer
  // (conservative); with check, it gets an address argument then.
  Region &body = program.getBody();
  llvm::DenseMap<Block *, SmallVector<unsigned>> extraArgsOf;
  for (Block &block : body) {
    unsigned n = block.getNumArguments();
    for (unsigned j = 0; j < n; ++j) {
      BlockArgument a = block.getArgument(j);
      Type t1, t2;
      if (isPtr(a))
        t1 = t2 = intOf(a);
      else if (needsMem(a))
        t1 = t2 = companionType(cast<MemType>(a.getType()));
      else
        continue;
      Value off = block.addArgument(t1, a.getLoc());
      Value size = block.addArgument(t2, a.getLoc());
      Pair c{off, size};
      c.loaded = isPtr(a) && ptrLoads;
      if (withAddr && (needsMem(a) || c.loaded))
        c.addr = block.addArgument(t1, a.getLoc());
      fat[a] = c;
      extraArgsOf[&block].push_back(j);
    }
  }

  llvm::DenseSet<Block *> visited;
  SmallVector<Operation *> toErase;
  auto lookup = [&](Value v, Operation *at) -> std::optional<Pair> {
    auto it = fat.find(v);
    if (it != fat.end())
      return it->second;
    diag::error("fat.unsupported",
                "sea-lower-fat-pointers: no offset/size for a value of " +
                    at->getName().getStringRef(),
                at->getLoc());
    ok = false;
    return std::nullopt;
  };
  for (Block *block : llvm::ReversePostOrderTraversal<Region *>(&body)) {
    visited.insert(block);
    for (Operation &opRef : llvm::make_early_inc_range(*block)) {
      Operation *op = &opRef;
      Location loc = op->getLoc();
      b.setInsertionPointAfter(op);
      if (isa<AllocaOp, MallocOp>(op)) {
        Value p = op->getResult(0);
        b.setInsertionPointAfter(op);
        fat[p] = {zero(loc, intOf(p)), op->getOperand(0)};
      } else if (auto g = dyn_cast<GlobalOp>(op)) {
        Type t = intOf(g.getResult());
        fat[g.getResult()] = {
            zero(loc, t),
            cst(loc, t, APInt(t.getIntOrFloatBitWidth(), g.getSize()))};
      } else if (isa<FuncAddrOp, PtrNullOp, PtrFromIntOp, PtrNondetOp>(op)) {
        Type t = intOf(op->getResult(0));
        fat[op->getResult(0)] = {zero(loc, t), zero(loc, t)};
      } else if (auto pa = dyn_cast<PtrAddOp>(op)) {
        auto in = lookup(pa.getPtr(), op);
        if (!in)
          continue;
        Value off =
            AddOp::create(b, loc, in->off.getType(), in->off, pa.getOffset());
        Pair c{off, in->size};
        c.loaded = in->loaded;
        if (in->addr)
          c.addr = AddOp::create(b, loc, in->addr.getType(), in->addr,
                                 pa.getOffset());
        fat[pa.getResult()] = c;
      } else if (auto pi = dyn_cast<PtrIndexOp>(op)) {
        // the offset companion moves by the op's offset, as plain arithmetic
        auto in = lookup(pi.getBase(), op);
        if (!in)
          continue;
        Value delta = ptrIndexOffsetValue(b, pi);
        Value off = AddOp::create(b, loc, in->off.getType(), in->off, delta);
        Pair c{off, in->size};
        c.loaded = in->loaded;
        if (in->addr)
          c.addr = AddOp::create(b, loc, in->addr.getType(), in->addr, delta);
        fat[pi.getResult()] = c;
      } else if (auto s = dyn_cast<SelectOp>(op); s && isPtr(s.getResult())) {
        auto t = lookup(s.getTrueValue(), op),
             f = lookup(s.getFalseValue(), op);
        if (!t || !f)
          continue;
        Pair c{SelectOp::create(b, loc, t->off.getType(), s.getCondition(),
                                t->off, f->off),
               SelectOp::create(b, loc, t->size.getType(), s.getCondition(),
                                t->size, f->size)};
        c.loaded = t->loaded || f->loaded;
        if (t->addr || f->addr)
          c.addr = SelectOp::create(b, loc, t->off.getType(), s.getCondition(),
                                    addrOf(loc, s.getTrueValue(), *t),
                                    addrOf(loc, s.getFalseValue(), *f));
        fat[s.getResult()] = c;
      } else if (auto pb = dyn_cast<PtrBaseOp>(op)) {
        auto in = lookup(pb.getPtr(), op);
        if (!in)
          continue;
        b.setInsertionPoint(op);
        Value neg = SubOp::create(b, loc, in->off.getType(),
                                  zero(loc, in->off.getType()), in->off);
        Value base = PtrAddOp::create(b, loc, pb.getType(), pb.getPtr(), neg);
        pb.getResult().replaceAllUsesWith(base);
        Pair c{zero(loc, in->off.getType()), in->size};
        c.loaded = in->loaded;
        if (in->addr)
          c.addr = AddOp::create(b, loc, in->addr.getType(), in->addr, neg);
        fat[base] = c;
        // a base from a loaded pointer's offset: the program's own query
        unchecked += in->loaded;
        toErase.push_back(op);
      } else if (auto pd = dyn_cast<PtrDereferenceableOp>(op)) {
        auto in = lookup(pd.getPtr(), op);
        if (!in)
          continue;
        b.setInsertionPoint(op);
        Value null = PtrNullOp::create(b, loc, pd.getPtr().getType());
        Value nonNull =
            PtrCmpOp::create(b, loc, ICmpPredicate::ne, pd.getPtr(), null);
        Value inObj =
            ICmpOp::create(b, loc, ICmpPredicate::ule, in->off, in->size);
        Value room =
            SubOp::create(b, loc, in->size.getType(), in->size, in->off);
        Value fits =
            ICmpOp::create(b, loc, ICmpPredicate::ule, pd.getLen(), room);
        Value r = AndOp::create(b, loc, nonNull.getType(), nonNull, inObj);
        r = AndOp::create(b, loc, r.getType(), r, fits);
        // the metadata belongs to this address: a check of the A-INB job
        // (kInbDerefAttr) of a pointer whose metadata came from memory
        if (in->loaded) {
          if (in->addr && pd->hasAttr(kInbDerefAttr)) {
            Value own =
                PtrToIntOp::create(b, loc, intOf(pd.getPtr()), pd.getPtr());
            Value same =
                ICmpOp::create(b, loc, ICmpPredicate::eq, own, in->addr);
            r = AndOp::create(b, loc, r.getType(), same, r);
            ++addrChecks;
          } else {
            ++unchecked;
          }
        }
        pd.getResult().replaceAllUsesWith(r);
        toErase.push_back(op);
      } else if (auto ld = dyn_cast<LoadOp>(op); ld && isPtr(ld.getResult())) {
        auto m = lookup(ld.getMem(), op);
        if (!m)
          continue;
        Type t = intOf(ld.getResult());
        Pair c{
            LoadOp::create(b, loc, t, m->off, ld.getAddr(), ld.getAlignAttr()),
            LoadOp::create(b, loc, t, m->size, ld.getAddr(),
                           ld.getAlignAttr())};
        c.loaded = true;
        if (m->addr)
          c.addr = LoadOp::create(b, loc, t, m->addr, ld.getAddr(),
                                  ld.getAlignAttr());
        fat[ld.getResult()] = c;
      } else if (isa<MemNondetOp, MemConstOp>(op) &&
                 needsMem(op->getResult(0))) {
        // The initial companions: the abstract semantics stops on a
        // pointer load from cells no pointer was stored to, but the VC
        // reads them. zero (default): (0, 0), the metadata of a pointer
        // made from an integer; free: unconstrained, so the program's own
        // assumes about such a pointer constrain them (ptr-meta-intact).
        Value m = op->getResult(0);
        auto memTy = companionType(cast<MemType>(m.getType()));
        auto root = [&](StringRef name) -> Value {
          if (rootZero)
            return MemConstOp::create(b, loc, memTy,
                                      zero(loc, memTy.getCell()));
          return MemNondetOp::create(b, loc, memTy, b.getStringAttr(name),
                                     b.getI64IntegerAttr(nextSite++),
                                     /*ctx=*/ArrayAttr());
        };
        Pair c{root("fat.offset"), root("fat.size")};
        if (withAddr)
          c.addr =
              MemNondetOp::create(b, loc, memTy, b.getStringAttr("fat.addr"),
                                  b.getI64IntegerAttr(nextSite++),
                                  /*ctx=*/ArrayAttr());
        fat[m] = c;
      } else if (isa<StoreOp, MemSetOp, MemMoveOp, MemHavocOp, MemFillOp,
                     BoxSetOp, ResetModifiedOp>(op) &&
                 needsMem(op->getOperand(0))) {
        auto m = lookup(op->getOperand(0), op);
        if (!m)
          continue;
        Value result = op->getResult(0);
        auto memTy = companionType(cast<MemType>(result.getType()));
        Pair next = *m;
        b.setInsertionPoint(op);
        if (auto st = dyn_cast<StoreOp>(op); st && isPtr(st.getValue())) {
          auto v = lookup(st.getValue(), op);
          if (!v)
            continue;
          next.off = StoreOp::create(b, loc, memTy, m->off, st.getAddr(),
                                     v->off, true, st.getAlignAttr());
          next.size = StoreOp::create(b, loc, memTy, m->size, st.getAddr(),
                                      v->size, true, st.getAlignAttr());
          // the address the stored metadata belongs to: the stored
          // pointer's own, or the one its metadata came with
          if (m->addr)
            next.addr = StoreOp::create(b, loc, memTy, m->addr, st.getAddr(),
                                        addrOf(loc, st.getValue(), *v), true,
                                        st.getAlignAttr());
        } else if (auto mv = dyn_cast<MemMoveOp>(op)) {
          auto src = lookup(mv.getSrc(), op);
          if (!src)
            continue;
          next.off = MemMoveOp::create(
              b, loc, memTy, m->off, mv.getAddr(), src->off, mv.getSrcAddr(),
              mv.getLen(), true, mv.getAlignAttr(), mv.getSrcAlignAttr());
          next.size = MemMoveOp::create(
              b, loc, memTy, m->size, mv.getAddr(), src->size, mv.getSrcAddr(),
              mv.getLen(), true, mv.getAlignAttr(), mv.getSrcAlignAttr());
          if (m->addr)
            next.addr =
                MemMoveOp::create(b, loc, memTy, m->addr, mv.getAddr(),
                                  src->addr, mv.getSrcAddr(), mv.getLen(), true,
                                  mv.getAlignAttr(), mv.getSrcAlignAttr());
        } else if (isa<MemSetOp, MemHavocOp>(op)) {
          Value addr = op->getOperand(1);
          Value len = isa<MemSetOp>(op) ? cast<MemSetOp>(op).getLen()
                                        : cast<MemHavocOp>(op).getLen();
          Value z = zero(loc, memTy.getUnitType());
          IntegerAttr al = isa<MemSetOp>(op) ? cast<MemSetOp>(op).getAlignAttr()
                                             : IntegerAttr();
          next.off =
              MemSetOp::create(b, loc, memTy, m->off, addr, z, len, true, al);
          next.size =
              MemSetOp::create(b, loc, memTy, m->size, addr, z, len, true, al);
          if (m->addr)
            next.addr = MemSetOp::create(b, loc, memTy, m->addr, addr, z, len,
                                         true, al);
        }
        fat[result] = next;
      } else if (auto br = dyn_cast<BranchOpInterface>(op)) {
        // companions made here (ptr.to_int of addrOf) precede the
        // terminator
        b.setInsertionPoint(op);
        for (unsigned i = 0, n = op->getNumSuccessors(); i < n; ++i) {
          Block *dest = op->getSuccessor(i);
          auto it = extraArgsOf.find(dest);
          if (it == extraArgsOf.end())
            continue;
          SuccessorOperands ops = br.getSuccessorOperands(i);
          SmallVector<Value> extra;
          for (unsigned j : it->second)
            if (auto c = lookup(ops[j], op)) {
              extra.push_back(c->off);
              extra.push_back(c->size);
              // the target's argument has an address companion
              if (fat.lookup(dest->getArgument(j)).addr)
                extra.push_back(isPtr(ops[j]) ? addrOf(loc, ops[j], *c)
                                              : c->addr);
            }
          ops.append(extra);
        }
      } else {
        for (Value r : op->getResults())
          if (isPtr(r)) {
            diag::error("fat.unsupported",
                        "sea-lower-fat-pointers: pointers made by " +
                            op->getName().getStringRef() + " are not supported",
                        loc);
            ok = false;
          }
      }
    }
  }
  for (Block &block : body)
    if (!visited.contains(&block))
      for (Block *succ : block.getSuccessors())
        if (extraArgsOf.count(succ)) {
          diag::error("fat.unreachable",
                      "a pointer or pointer-holding memory flows through an "
                      "unreachable block",
                      block.getTerminator()->getLoc());
          ok = false;
        }
  if (!ok)
    return signalPassFailure();
  for (Operation *op : toErase)
    op->erase();
  if (ptrLoads && (unchecked || addrChecks || unwrittenLoads)) {
    SmallVector<NamedAttribute> attrs = {
        b.getNamedAttr("loads", b.getI64IntegerAttr(ptrLoads)),
        b.getNamedAttr("unchecked", b.getI64IntegerAttr(unchecked)),
        b.getNamedAttr("checked", b.getI64IntegerAttr(addrChecks)),
        b.getNamedAttr("int_writes", b.getI64IntegerAttr(intWrites)),
        b.getNamedAttr("int_loads", b.getI64IntegerAttr(intLoads)),
        b.getNamedAttr("partial_ptr_writes",
                       b.getI64IntegerAttr(partialPtrWrites)),
        b.getNamedAttr("aligned_ptr_writes",
                       b.getI64IntegerAttr(alignedPtrWrites))};
    if (rootZero) {
      attrs.push_back(b.getNamedAttr("root_zero", b.getI64IntegerAttr(1)));
      attrs.push_back(b.getNamedAttr("unwritten_loads",
                                     b.getI64IntegerAttr(unwrittenLoads)));
    }
    program->setAttr(kPtrMetaAttr, b.getDictionaryAttr(attrs));
  }
  program.walk([&](Operation *op) {
    if (isa<PtrBaseOp, PtrDereferenceableOp>(op)) {
      (void)postconditionFailed("sea-lower-fat-pointers", "a fat-pointer query",
                                op);
      signalPassFailure();
    }
  });
}

} // namespace

PtrMetaCounts readPtrMetaCounts(Operation *program) {
  PtrMetaCounts c;
  auto d = program->getAttrOfType<DictionaryAttr>(kPtrMetaAttr);
  if (!d)
    return c;
  auto get = [&](StringRef k) -> uint64_t {
    if (auto i = d.getAs<IntegerAttr>(k))
      return i.getInt();
    return 0;
  };
  c.loads = get("loads");
  c.unchecked = get("unchecked");
  c.checked = get("checked");
  c.intWrites = get("int_writes");
  c.intLoads = get("int_loads");
  c.partialPtrWrites = get("partial_ptr_writes");
  c.alignedPtrWrites = get("aligned_ptr_writes");
  c.rootZero = get("root_zero");
  c.unwrittenLoads = get("unwritten_loads");
  return c;
}

std::unique_ptr<Pass> createLowerFatPointersPass(PtrMetaAddr metaAddr,
                                                 PtrMetaRoot metaRoot) {
  return std::make_unique<LowerFatPointersPass>(metaAddr, metaRoot);
}

} // namespace sea
