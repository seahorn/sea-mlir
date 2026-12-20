// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- SeaImpOps.cpp - seaimp dialect operations ----------------*- C++ -*-===//
//
// The verifier rules and the Mem2Reg interfaces of seaimp.var / get / set,
// and the verifiers of the region accesses (docs/design/SeaImp.md).
// Upstream Mem2Reg (tryToPromoteMemorySlots) refuses a slot silently; the
// verifier admits only variables it promotes: the handle is used only as
// the variable operand of seaimp ops, in the variable's own region (a CFG
// region of sea.br / sea.cond_br, which are BranchOpInterface), and the
// variable is in the entry block (its default value, made at the start of
// that block, dominates every use). The region accesses are expanded into
// get / sea op / set before Mem2Reg runs (sea-lower-seaimp), so Mem2Reg
// sees only get and set.
//
//===----------------------------------------------------------------------===//

#include "sea/Dialect/SeaImp/SeaImpOps.h"
#include "sea/Dialect/Sea/FloatingPoint.h"
#include "sea/Dialect/Sea/SeaOps.h"

#include "mlir/IR/Builders.h"
#include "mlir/Interfaces/FunctionImplementation.h"

using namespace mlir;
using namespace sea::imp;

//===----------------------------------------------------------------------===//
// Region types
//===----------------------------------------------------------------------===//

static sea::MemType regionOf(Type varType) {
  if (auto v = dyn_cast<VarType>(varType))
    return dyn_cast<sea::MemType>(v.getValueType());
  return {};
}

Type sea::imp::regionIndexType(Type varType) {
  if (sea::MemType m = regionOf(varType))
    return m.getIndex();
  return NoneType::get(varType.getContext());
}

Type sea::imp::regionLenType(Type varType) {
  if (sea::MemType m = regionOf(varType))
    return IntegerType::get(varType.getContext(), m.getIndexWidth());
  return NoneType::get(varType.getContext());
}

Type sea::imp::regionUnitType(Type varType) {
  if (sea::MemType m = regionOf(varType))
    return m.getUnitType();
  return NoneType::get(varType.getContext());
}

Type sea::imp::regionCellType(Type varType) {
  if (sea::MemType m = regionOf(varType))
    return m.getCell();
  return NoneType::get(varType.getContext());
}

#define GET_OP_CLASSES
#include "sea/Dialect/SeaImp/SeaImpOps.cpp.inc"

//===----------------------------------------------------------------------===//
// VarOp
//===----------------------------------------------------------------------===//

LogicalResult VarOp::verify() {
  // a procedure's variables are lowered on their own, before the body is
  // copied (sea-inline-procs; docs/design/Procedures.md, section 3)
  if (!isa_and_nonnull<sea::ProgramOp, ProcOp>((*this)->getParentOp()))
    return emitOpError("must be in a sea.program or a seaimp.proc");
  if (!(*this)->getBlock()->isEntryBlock())
    return emitOpError(
        "must be in the entry block of its sea.program or seaimp.proc");
  // the initial value: a site (a nondet input), or a constant memory
  if (getInit()) {
    if (!isa<sea::MemType>(getValueType()))
      return emitOpError("init is only for a memory variable (a region)");
    if (getSite())
      return emitOpError("a variable with init has no site (it starts "
                         "constant, not nondet)");
  } else {
    if (!getSite())
      return emitOpError("needs a site (its nondet initial value), or init "
                         "for a memory");
    if (getShadow())
      return emitOpError("shadow is a flag of init");
  }
  for (OpOperand &use : getResult().getUses()) {
    Operation *user = use.getOwner();
    // every operand of a seaimp access that may hold a handle is a
    // variable operand (the others are typed as sea values), except set's
    // stored value
    bool ok = isa<GetOp, LoadOp, StoreOp, MemSetOp, MemMoveOp, MemHavocOp,
                  MemFillOp, IsModifiedOp, ResetModifiedOp, PrintMemOp,
                  AllocaOp, MallocOp, GlobalOp>(user) ||
              (isa<SetOp>(user) && use.getOperandNumber() == 0);
    if (!ok) {
      InFlightDiagnostic diag =
          emitOpError("the variable handle may be used only as the variable "
                      "operand of seaimp ops");
      diag.attachNote(user->getLoc()) << "used here by " << user->getName();
      return diag;
    }
  }
  return success();
}

SmallVector<MemorySlot> VarOp::getPromotableSlots() {
  return {MemorySlot{getResult(), getValueType()}};
}

Value VarOp::getDefaultValue(const MemorySlot &slot, OpBuilder &builder) {
  Location loc = getLoc();
  Type t = slot.valueType;
  if (Value init = getInit()) {
    // a constant memory: made right after the variable, which its init
    // value dominates (Mem2Reg's builder is at the start of the entry
    // block); the variable dominates every access
    builder.setInsertionPointAfter(*this);
    auto c = sea::MemConstOp::create(builder, loc, t, init);
    c.setShadow(getShadow());
    return c;
  }
  if (isa<IntegerType>(t) || sea::isSeaFloat(t))
    return sea::NondetOp::create(builder, loc, t, getNameAttr(), getSiteAttr(),
                                 /*ctx=*/mlir::ArrayAttr());
  if (isa<sea::StructType>(t))
    return sea::StructNondetOp::create(builder, loc, t, getNameAttr(),
                                       getSiteAttr(),
                                       /*ctx=*/mlir::ArrayAttr());
  if (isa<sea::PtrType>(t))
    return sea::PtrNullOp::create(builder, loc, t);
  if (isa<sea::MemType>(t))
    return sea::MemNondetOp::create(builder, loc, t, getNameAttr(),
                                    getSiteAttr(), /*ctx=*/mlir::ArrayAttr());
  // VarType::verify admits only the types above
  llvm_unreachable("seaimp.var of a type without a initial value");
}

void VarOp::handleBlockArgument(const MemorySlot &slot, BlockArgument argument,
                                OpBuilder &builder) {}

std::optional<PromotableAllocationOpInterface>
VarOp::handlePromotionComplete(const MemorySlot &slot, Value defaultValue,
                               OpBuilder &builder) {
  if (defaultValue && defaultValue.use_empty())
    defaultValue.getDefiningOp()->erase();
  this->erase();
  return std::nullopt;
}

//===----------------------------------------------------------------------===//
// GetOp / SetOp
//===----------------------------------------------------------------------===//

static LogicalResult verifyAccess(Operation *op, Value var) {
  auto decl = var.getDefiningOp<VarOp>();
  if (!decl)
    return op->emitOpError(
        "the variable operand must be the result of a seaimp.var");
  if (decl->getParentRegion() == op->getParentRegion())
    return success();
  // a region read in a sea.box.all body directly in the variable's region:
  // the lowering reads the memory before the box (the body only reads)
  if (isa<sea::BoxBodyReadOpInterface>(op)) {
    auto box = dyn_cast_or_null<sea::BoxAllOp>(op->getParentOp());
    if (box && box->getParentRegion() == decl->getParentRegion())
      return success();
    return op->emitOpError("must be in the region of its seaimp.var or in a "
                           "sea.box.all body directly in it");
  }
  return op->emitOpError("must be in the region of its seaimp.var (not in "
                         "a nested region)");
}

/// get and set: not on a memory variable. Memory is reached only through
/// the region ops, so seaimp code never holds a memory version, and every
/// version the lowering makes is used linearly (docs/design/SeaImp.md).
static LogicalResult verifyWholeAccess(Operation *op, Value var) {
  if (failed(verifyAccess(op, var)))
    return failure();
  if (isa<sea::MemType>(cast<VarType>(var.getType()).getValueType()))
    return op->emitOpError()
           << "on a memory variable (a region): memory is read and written "
              "only through the region ops (seaimp.load, store, memset, "
              "memmove, memhavoc, is_modified, reset_modified, print.mem)";
  return success();
}

LogicalResult GetOp::verify() { return verifyWholeAccess(*this, getVar()); }
LogicalResult SetOp::verify() { return verifyWholeAccess(*this, getVar()); }

bool GetOp::loadsFrom(const MemorySlot &slot) { return getVar() == slot.ptr; }

bool GetOp::storesTo(const MemorySlot &slot) { return false; }

Value GetOp::getStored(const MemorySlot &slot, OpBuilder &builder,
                       Value reachingDef, const DataLayout &dataLayout) {
  llvm_unreachable("getStored called on seaimp.get");
}

bool GetOp::canUsesBeRemoved(const MemorySlot &slot,
                             const SmallPtrSetImpl<OpOperand *> &blockingUses,
                             SmallVectorImpl<OpOperand *> &newBlockingUses,
                             const DataLayout &dataLayout) {
  if (blockingUses.size() != 1)
    return false;
  Value blockingUse = (*blockingUses.begin())->get();
  return blockingUse == slot.ptr && getVar() == slot.ptr &&
         getResult().getType() == slot.valueType;
}

DeletionKind
GetOp::removeBlockingUses(const MemorySlot &slot,
                          const SmallPtrSetImpl<OpOperand *> &blockingUses,
                          OpBuilder &builder, Value reachingDefinition,
                          const DataLayout &dataLayout) {
  getResult().replaceAllUsesWith(reachingDefinition);
  return DeletionKind::Delete;
}

bool SetOp::loadsFrom(const MemorySlot &slot) { return false; }

bool SetOp::storesTo(const MemorySlot &slot) { return getVar() == slot.ptr; }

Value SetOp::getStored(const MemorySlot &slot, OpBuilder &builder,
                       Value reachingDef, const DataLayout &dataLayout) {
  return getValue();
}

bool SetOp::canUsesBeRemoved(const MemorySlot &slot,
                             const SmallPtrSetImpl<OpOperand *> &blockingUses,
                             SmallVectorImpl<OpOperand *> &newBlockingUses,
                             const DataLayout &dataLayout) {
  if (blockingUses.size() != 1)
    return false;
  Value blockingUse = (*blockingUses.begin())->get();
  return blockingUse == slot.ptr && getVar() == slot.ptr &&
         getValue() != slot.ptr && getValue().getType() == slot.valueType;
}

DeletionKind
SetOp::removeBlockingUses(const MemorySlot &slot,
                          const SmallPtrSetImpl<OpOperand *> &blockingUses,
                          OpBuilder &builder, Value reachingDefinition,
                          const DataLayout &dataLayout) {
  return DeletionKind::Delete;
}

//===----------------------------------------------------------------------===//
// Region accesses
//===----------------------------------------------------------------------===//

/// `align` (bytes, as LLVM's) is a power of two.
static LogicalResult verifyAlign(Operation *op, std::optional<uint64_t> align,
                                 StringRef name = "align") {
  if (align && !llvm::isPowerOf2_64(*align))
    return op->emitOpError()
           << name << " must be a power of two, got " << *align;
  return success();
}

/// A value loaded or stored spans whole cells (as sea.load / sea.store); on a
/// keyed memory it is exactly one cell.
static LogicalResult verifyCellValue(Operation *op, Value var, Type t,
                                     StringRef what) {
  sea::MemType mem = regionOf(var.getType());
  unsigned cell = mem.getCell().getWidth();
  if (mem.isKeyed() && sea::bitWidthOf(t) != cell)
    return op->emitOpError()
           << what << " type " << t << " is not one cell " << mem.getCell()
           << ": an access of a keyed memory is one whole cell";
  if (sea::bitWidthOf(t) % cell == 0)
    return success();
  return op->emitOpError() << what << " type " << t << " does not fit cells "
                           << mem.getCell();
}

LogicalResult LoadOp::verify() {
  if (failed(verifyAccess(*this, getVar())) ||
      failed(verifyAlign(*this, getAlign())))
    return failure();
  return verifyCellValue(*this, getVar(), getResult().getType(), "result");
}

LogicalResult StoreOp::verify() {
  if (failed(verifyAccess(*this, getVar())) ||
      failed(verifyAlign(*this, getAlign())))
    return failure();
  return verifyCellValue(*this, getVar(), getValue().getType(), "value");
}

LogicalResult MemSetOp::verify() {
  if (failed(verifyAccess(*this, getVar())))
    return failure();
  return verifyAlign(*this, getAlign());
}

LogicalResult MemMoveOp::verify() {
  if (failed(verifyAccess(*this, getVar())) ||
      failed(verifyAccess(*this, getSrc())) ||
      failed(verifyAlign(*this, getAlign())))
    return failure();
  return verifyAlign(*this, getSrcAlign(), "src_align");
}

LogicalResult MemHavocOp::verify() { return verifyAccess(*this, getVar()); }

LogicalResult MemFillOp::verify() {
  if (failed(verifyAccess(*this, getVar())))
    return failure();
  return sea::verifyMemFillData(*this, regionOf(getVar().getType()), getData());
}

LogicalResult IsModifiedOp::verify() { return verifyAccess(*this, getVar()); }

LogicalResult ResetModifiedOp::verify() {
  return verifyAccess(*this, getVar());
}

LogicalResult PrintMemOp::verify() {
  if (failed(verifyAccess(*this, getVar())) ||
      failed(sea::verifyPrintMemShape(*this, getTag(), getType(), getFmt())))
    return failure();
  if (getCountValue() && getCount())
    return emitOpError("count and a count operand exclude each other");
  return success();
}

//===----------------------------------------------------------------------===//
// Allocation in a region
//===----------------------------------------------------------------------===//

/// The result is the pointer type that indexes the region.
static LogicalResult verifyObjectPtr(Operation *op, Value var, Type result) {
  sea::MemType mem = regionOf(var.getType());
  if (result != mem.getIndex())
    return op->emitOpError("result must be the pointer type that indexes the "
                           "region (")
           << mem.getIndex() << "), got " << result;
  return success();
}

/// As sea.alloca / sea.malloc (Sea_AllocOp's verifier), plus the region.
template <typename Op>
static LogicalResult verifyAlloc(Op op) {
  if (failed(verifyAccess(op, op.getVar())) ||
      failed(verifyObjectPtr(op, op.getVar(), op.getResult().getType())))
    return failure();
  auto ptr = cast<sea::PtrType>(op.getResult().getType());
  if (sea::bitWidthOf(op.getSize().getType()) != ptr.getWidth())
    return op.emitOpError("size must have the pointer width");
  if (!llvm::isPowerOf2_64(op.getAlign()))
    return op.emitOpError("alignment must be a power of 2");
  return success();
}

LogicalResult AllocaOp::verify() { return verifyAlloc(*this); }
LogicalResult MallocOp::verify() { return verifyAlloc(*this); }

// sea.global has no verifier of its own (the program's verifier checks
// that the uses of a name agree, over seaimp.global too)
LogicalResult GlobalOp::verify() {
  if (failed(verifyAccess(*this, getVar())))
    return failure();
  return verifyObjectPtr(*this, getVar(), getResult().getType());
}

//===----------------------------------------------------------------------===//
// Procedures (docs/design/Procedures.md)
//===----------------------------------------------------------------------===//

ParseResult ProcOp::parse(OpAsmParser &parser, OperationState &result) {
  auto buildFuncType =
      [](Builder &b, ArrayRef<Type> args, ArrayRef<Type> results,
         function_interface_impl::VariadicFlag,
         std::string &) { return b.getFunctionType(args, results); };
  return function_interface_impl::parseFunctionOp(
      parser, result, /*allowVariadic=*/false,
      getFunctionTypeAttrName(result.name), buildFuncType,
      getArgAttrsAttrName(result.name), getResAttrsAttrName(result.name));
}

void ProcOp::print(OpAsmPrinter &p) {
  function_interface_impl::printFunctionOp(
      p, *this, /*isVariadic=*/false, getFunctionTypeAttrName(),
      getArgAttrsAttrName(), getResAttrsAttrName());
}

/// The kind and the reason when \p op may not stand in a procedure body
/// (the first version, docs/design/Procedures.md, section 2), or an empty
/// kind. sea.apply passes: its own verifier refuses it there
/// (lemma.apply-place).
static std::pair<StringRef, std::string> procBodyRefusal(Operation *op) {
  auto isMem = [](Type t) { return isa<sea::MemType>(t); };
  auto isMemVar = [](Type t) {
    auto v = dyn_cast<VarType>(t);
    return v && isa<sea::MemType>(v.getValueType());
  };
  if (isa<CallOp>(op))
    return {"proc.nested-call",
            "a seaimp.call in a procedure: the first version has leaf "
            "procedures only"};
  if (isa<sea::HaltOp>(op))
    return {"proc.halt", "sea.halt belongs to programs; a procedure "
                         "returns with seaimp.return"};
  if (isa<sea::UnreachableOp>(op))
    return {"proc.unreachable",
            "sea.unreachable belongs to programs; a path that blocks is "
            "sea.assume of 0 followed by a seaimp.return"};
  if (isa<sea::CoverOp>(op))
    return {"proc.cover", "sea.cover in a procedure is not supported"};
  if (isa<sea::LoopOp>(op))
    return {"proc.loop", "sea.loop (the structured loop) in a procedure is "
                         "not supported: write a CFG loop"};
  if (op->hasAttr(sea::kBlockIdsAttr) || op->hasAttr(sea::kLoopNameAttr))
    return {"proc.block-ids",
            "sea.block_ids / sea.loop_name in a procedure: two copies of a "
            "procedure would repeat its ids"};
  if (auto site = dyn_cast<sea::NondetSiteOpInterface>(op);
      site && site.getCtxAttr())
    return {"proc.site-context",
            "a site with a context in a procedure: contexts come from "
            "unrolling, which runs after inlining"};
  // the body's ops are not verified yet: no cast on their types
  if (isa<VarOp>(op) && llvm::any_of(op->getResultTypes(), isMemVar))
    return {"proc.memory-var",
            "a memory variable (a region) in a procedure is not supported"};
  if (isa<sea::AllocaOp, sea::MallocOp, sea::GlobalOp, sea::FreeOp,
          sea::SegmentOp, AllocaOp, MallocOp, GlobalOp>(op))
    return {"proc.alloc", "an allocation (or a global, a free) in a "
                          "procedure is not supported"};
  if (auto p = dyn_cast<sea::PrintOp>(op); p && p.getRef())
    return {"proc.weak-print",
            "a weak print (by name) in a procedure: its names are strings no "
            "copy renames; print the value as an operand"};
  if (auto p = dyn_cast<sea::PrintMemOp>(op); p && !p.isStrong())
    return {"proc.weak-print",
            "a weak print (by name) in a procedure: its names are strings no "
            "copy renames"};
  if (llvm::any_of(op->getOperandTypes(), isMem) ||
      llvm::any_of(op->getResultTypes(), isMem) ||
      llvm::any_of(op->getOperandTypes(), isMemVar) ||
      isa<sea::TrackingOnOp, sea::TrackingOffOp>(op))
    return {"proc.memory",
            "a memory op in a procedure is not supported (no memory "
            "arguments, variables or ops in the first version)"};
  // admitted: the pure sea ops, nondet values, assume / assert, strong
  // prints, macro and sea.uf calls, sea.box.all, register variables, the
  // CFG terminators and seaimp.return
  if (isa<sea::NondetOp, sea::PtrNondetOp, sea::StructNondetOp, sea::AssumeOp,
          sea::AssertOp, sea::PrintOp, sea::PrintMemOp, sea::PrintScopeOp,
          sea::PrintEndOp, sea::BoxAllOp, sea::ApplyOp, VarOp, GetOp, SetOp,
          ReturnOp>(op))
    return {};
  if (isa_and_nonnull<sea::SeaDialect>(op->getDialect()) && isPure(op))
    return {};
  return {"proc.op", "'" + op->getName().getStringRef().str() +
                         "' is not allowed in a procedure body"};
}

LogicalResult ProcOp::verify() {
  // arguments and results: registers (integers, floats, pointers)
  auto check = [&](ArrayRef<Type> ts, StringRef what) -> LogicalResult {
    for (Type t : ts) {
      if (t.isSignlessInteger() || sea::isSeaFloat(t) || isa<sea::PtrType>(t))
        continue;
      if (isa<sea::MemType>(t))
        return emitOpError("@")
               << getSymName() << ": a memory " << what
               << " is not supported in the first version (proc.memory-arg)";
      return emitOpError("@")
             << getSymName() << ": " << what << " type " << t
             << " is not a signless integer, a float (f64, f32, f16, bf16) "
                "or a !sea.ptr (proc.signature)";
    }
    return success();
  };
  if (failed(check(getArgumentTypes(), "argument")) ||
      failed(check(getResultTypes(), "result")))
    return failure();
  if (isExternal())
    return emitOpError("@") << getSymName()
                            << " has no body: a procedure is defined where "
                               "it is declared (proc.body)";
  // the body's ops, before their own verifiers (a sea.halt's parent check
  // would otherwise speak first): each refusal its own kind
  Operation *bad = nullptr;
  std::pair<StringRef, std::string> why;
  getBody().walk<WalkOrder::PreOrder>([&](Operation *op) {
    why = procBodyRefusal(op);
    if (why.first.empty())
      return WalkResult::advance();
    bad = op;
    return WalkResult::interrupt();
  });
  if (bad)
    return bad->emitOpError()
           << "in seaimp.proc @" << getSymName() << ": " << why.second << " ("
           << why.first << "; docs/design/Procedures.md)";
  return success();
}

LogicalResult ProcOp::verifyRegions() {
  // a procedure's sites are its own namespace; each inlined copy gets
  // fresh program sites
  return sea::verifyUniqueSites(getBody());
}

LogicalResult ReturnOp::verify() {
  auto proc = cast<ProcOp>((*this)->getParentOp());
  if (getValues().getTypes() != proc.getResultTypes())
    return emitOpError("operand types must be the result types of @")
           << proc.getSymName() << " (proc.return-types)";
  return success();
}

/// The first op of \p program carrying block ids or a loop name (on a
/// block's terminator), or null.
static Operation *findBlockIds(sea::ProgramOp program) {
  Operation *found = nullptr;
  program.walk([&](Block *b) {
    if (b->empty())
      return WalkResult::advance();
    Operation *t = &b->back();
    if (!t->hasAttr(sea::kBlockIdsAttr) && !t->hasAttr(sea::kLoopNameAttr))
      return WalkResult::advance();
    found = t;
    return WalkResult::interrupt();
  });
  return found;
}

LogicalResult CallOp::verify() {
  Operation *parent = (*this)->getParentOp();
  if (isa<ProcOp>(parent))
    return emitOpError("a seaimp.call in a procedure: the first version has "
                       "leaf procedures only (proc.nested-call)");
  auto program = dyn_cast<sea::ProgramOp>(parent);
  if (!program)
    return emitOpError("must be in a block of a sea.program (not in ")
           << parent->getName()
           << "; proc.call-place; docs/design/Procedures.md)";
  // the split at a call moves a terminator's ids to the continuation, and
  // two copies of a procedure would repeat its ids: sea-unroll stamps fresh
  // ids on the inlined program instead. Cost: the program's blocks per call.
  if (Operation *t = findBlockIds(program)) {
    InFlightDiagnostic diag = emitOpError(
        "a seaimp.call in a program with sea.block_ids / sea.loop_name: "
        "remove them (proc.block-ids; docs/design/Procedures.md)");
    diag.attachNote(t->getLoc()) << "ids here";
    return diag;
  }
  return success();
}

LogicalResult CallOp::verifySymbolUses(SymbolTableCollection &symbolTable) {
  Operation *sym = symbolTable.lookupNearestSymbolFrom(*this, getCalleeAttr());
  if (!sym)
    return emitOpError("no seaimp.proc named ")
           << getCalleeAttr() << " (proc.undefined)";
  auto proc = dyn_cast<ProcOp>(sym);
  if (!proc)
    return emitOpError() << getCalleeAttr() << " is a " << sym->getName()
                         << ", not a seaimp.proc (proc.callee)";
  if (getOperandTypes() != proc.getArgumentTypes() ||
      getResultTypes() != proc.getResultTypes())
    return emitOpError("operand and result types must be the signature of ")
           << getCalleeAttr() << " (proc.call-types)";
  return success();
}
