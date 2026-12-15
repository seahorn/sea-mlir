// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- MemChain.cpp - linearity of a Mem-SSA chain ------------------------===//
//
// include/sea/Transforms/MemChain.h. Moved from sea-erase-mem-ssa, which
// checks its one memory with it; sea-promote-allocas checks each memory
// class that holds a candidate object.
//
//===----------------------------------------------------------------------===//

#include "sea/Transforms/MemChain.h"

#include "mlir/IR/Block.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SetVector.h"

using namespace mlir;

namespace sea {

bool isMemRoot(Operation *op) { return isa<MemNondetOp, MemConstOp>(op); }

Value consumedMemOf(Operation *op) {
  if (auto s = dyn_cast<StoreOp>(op))
    return s.getMem();
  if (auto s = dyn_cast<MemSetOp>(op))
    return s.getMem();
  if (auto s = dyn_cast<MemMoveOp>(op))
    return s.getMem();
  if (auto s = dyn_cast<MemHavocOp>(op))
    return s.getMem();
  if (auto s = dyn_cast<MemFillOp>(op))
    return s.getMem();
  if (auto s = dyn_cast<BoxSetOp>(op))
    return s.getMem();
  if (auto s = dyn_cast<ResetModifiedOp>(op))
    return s.getMem();
  return {};
}

namespace {

bool isMem(Value v) { return isa<MemType>(v.getType()); }

/// The current memory version at a point.
struct State {
  enum Kind { Unset, None, Version, Conflict } kind = Unset;
  Value version;
  static State none() { return {None, {}}; }
  static State of(Value v) { return {Version, v}; }
  bool operator==(const State &o) const {
    return kind == o.kind && version == o.version;
  }
  bool operator!=(const State &o) const { return !(*this == o); }
  State join(const State &o) const {
    if (kind == Unset)
      return o;
    if (o.kind == Unset || *this == o)
      return *this;
    return {Conflict, {}};
  }
};

/// The memory values of the class that `op` and the ops nested in it read,
/// in operand order (duplicates once). For an update, its consumed operand
/// is included.
llvm::SetVector<Value> memUses(Operation *op,
                               llvm::function_ref<bool(Value)> inClass) {
  llvm::SetVector<Value> uses;
  op->walk([&](Operation *inner) {
    for (Value v : inner->getOperands())
      if (isMem(v) && v.getParentRegion() == op->getParentRegion() &&
          inClass(v))
        uses.insert(v);
  });
  return uses;
}

class Checker {
public:
  Checker(Region &body, llvm::function_ref<bool(Value)> inClass)
      : body(body), inClass(inClass) {}
  std::optional<MemChainViolation> run();

private:
  BlockArgument memArg(Block *b) {
    for (BlockArgument a : b->getArguments())
      if (isMem(a) && inClass(a))
        return a;
    return {};
  }
  State transfer(Block *b, State cur, bool check);

  Region &body;
  llvm::function_ref<bool(Value)> inClass;
  DenseMap<Block *, State> in, out;
  std::optional<MemChainViolation> violation;
};

State Checker::transfer(Block *b, State cur, bool check) {
  auto require = [&](Operation *op, Value v) {
    if (!check || violation || cur == State::of(v))
      return;
    violation = MemChainViolation{
        op, (op->getName().getStringRef() +
             " uses a memory version that is not the current one (the "
             "memory SSA is not one linear chain: an earlier version read, "
             "or a version consumed twice)")
                .str()};
  };
  for (Operation &op : *b) {
    if (isMemRoot(&op) && inClass(op.getResult(0))) {
      cur = State::of(op.getResult(0));
      continue;
    }
    for (Value v : memUses(&op, inClass))
      require(&op, v);
    if (consumedMemOf(&op) && inClass(op.getResult(0)))
      cur = State::of(op.getResult(0));
  }
  return cur;
}

std::optional<MemChainViolation> Checker::run() {
  for (Block &b : body)
    if (llvm::count_if(b.getArguments(), [&](BlockArgument a) {
          return isMem(a) && inClass(a);
        }) > 1)
      return MemChainViolation{&b.front(),
                               "a block has two memory arguments (two "
                               "versions of one memory live at once)"};

  // the current version: iterate to the fixpoint
  bool changed = true;
  while (changed) {
    changed = false;
    for (Block &b : body) {
      State s;
      if (b.isEntryBlock())
        s = State::none();
      else if (BlockArgument a = memArg(&b))
        s = State::of(a);
      else
        for (Block *p : b.getPredecessors())
          s = s.join(out.lookup(p));
      if (s.kind == State::Unset)
        continue; // not reached (yet)
      State o = transfer(&b, s, /*check=*/false);
      if (in.lookup(&b) != s || out.lookup(&b) != o) {
        in[&b] = s;
        out[&b] = o;
        changed = true;
      }
    }
  }
  for (Block &b : body) {
    auto it = in.find(&b);
    if (it == in.end())
      continue; // unreachable
    (void)transfer(&b, it->second, /*check=*/true);
    if (violation)
      return violation;
  }
  return std::nullopt;
}

} // namespace

std::optional<MemChainViolation>
checkMemChainLinear(Region &body, llvm::function_ref<bool(Value)> inClass) {
  return Checker(body, inClass).run();
}

} // namespace sea
