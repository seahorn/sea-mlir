// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- Uf.cpp - uninterpreted function applications in the IR -------------===//

#include "sea/Dialect/Sea/Uf.h"

#include "sea/Dialect/Sea/SeaOps.h"

#include "mlir/IR/SymbolTable.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/Support/raw_ostream.h"

using namespace mlir;

namespace sea {

std::optional<UfApplication> ufApplication(Operation *op) {
  if (!isa<FpExpOp>(op) && !ufCallee(op))
    return std::nullopt;
  UfApplication a;
  a.op = op;
  a.fn = ufNameOf(op);
  return a;
}

StringAttr axiomInstanceOf(Operation *op) {
  auto name = op->getAttrOfType<StringAttr>(kAxiomInstanceAttr);
  if (!name || !isa<AssumeOp>(op))
    return {};
  auto p = op->getParentOfType<ProgramOp>();
  auto listed = p ? p->getAttrOfType<ArrayAttr>(kAxiomsAttr) : ArrayAttr();
  if (!listed || !llvm::is_contained(listed.getValue(), Attribute(name)))
    return {};
  return name;
}

Operation *forgedAxiomInstance(Operation *root) {
  Operation *forged = nullptr;
  root->walk([&](Operation *op) {
    if (op->hasAttr(kAxiomInstanceAttr) && !axiomInstanceOf(op)) {
      forged = op;
      return WalkResult::interrupt();
    }
    return WalkResult::advance();
  });
  return forged;
}

Operation *firstUfApplication(Operation *root, bool exp) {
  SmallVector<Operation *> work{root};
  llvm::DenseSet<Operation *> seen{root};
  while (!work.empty()) {
    Operation *op = work.pop_back_val();
    Operation *found = nullptr;
    op->walk([&](Operation *o) {
      if ((exp && isa<FpExpOp>(o)) || ufCallee(o)) {
        found = o;
        return WalkResult::interrupt();
      }
      if (auto call = dyn_cast<CallOp>(o))
        if (Operation *f =
                SymbolTable::lookupNearestSymbolFrom(o, call.getCalleeAttr()))
          if (seen.insert(f).second)
            work.push_back(f);
      return WalkResult::advance();
    });
    if (found)
      return found;
  }
  return nullptr;
}

std::optional<UfApplication> triggerOf(LemmaOp axiom) {
  std::optional<UfApplication> found;
  bool ambiguous = false;
  for (Region *r : {&axiom.getPre(), &axiom.getPost()}) {
    Block &b = r->front();
    for (Operation &op : b.without_terminator()) {
      std::optional<UfApplication> a = ufApplication(&op);
      if (!a || !llvm::equal(a->args(), b.getArguments()))
        continue;
      if (found && found->fn != a->fn)
        ambiguous = true;
      if (!found)
        found = a;
    }
  }
  if (ambiguous || !found ||
      found->args().size() != axiom.getArgumentTypes().size())
    return std::nullopt;
  return found;
}

} // namespace sea
