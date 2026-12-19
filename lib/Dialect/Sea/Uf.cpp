// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- Uf.cpp - uninterpreted function applications in the IR -------------===//

#include "sea/Dialect/Sea/Uf.h"

#include "sea/Dialect/Sea/FpOps.h"
#include "sea/Dialect/Sea/SeaOps.h"

#include "mlir/IR/SymbolTable.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/Support/raw_ostream.h"

using namespace mlir;

namespace sea {

std::optional<UfApplication> ufApplication(Operation *op) {
  UfApplication a;
  a.op = op;
  if (isFpMathUf(op) || ufCallee(op))
    a.fn = ufNameOf(op);
  else if (FuncOp f = ufOverriddenCallee(op))
    a.fn = f.getSymName().str();
  else
    return std::nullopt;
  return a;
}

std::string fpOpUnsupportedMessage(Operation *op) {
  return "add --fp-math=uf to verify " + op->getName().getStringRef().str() +
         (fpUlpOf(op) ? " (with a declared bound, ulp)" : "") +
         " as an uninterpreted function; without it only sea-run computes "
         "this op (docs/design/FpMath.md)";
}

std::string lemmaUfMessage(StringRef lemmaName, Operation *e) {
  const std::string what =
      isFpMathUf(e) ? e->getName().getStringRef().str() +
                          " (a math op, uninterpreted under --fp-math=uf)"
                    : "@" + ufNameOf(e) + " (a sea.uf declaration)";
  return "lemma @" + lemmaName.str() + " mentions " + what +
         " (in its regions or a macro they call), and a theorem is proved, "
         "which it cannot be with that function uninterpreted. Mark the "
         "lemma `axiom` (assumed, not proved) if the fact is to be assumed";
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

Operation *
findUfApplication(Operation *root,
                  llvm::function_ref<bool(const UfApplication &)> pred) {
  SmallVector<Operation *> work{root};
  llvm::DenseSet<Operation *> seen{root};
  while (!work.empty()) {
    Operation *op = work.pop_back_val();
    Operation *found = nullptr;
    op->walk([&](Operation *o) {
      if (std::optional<UfApplication> a = ufApplication(o); a && pred(*a)) {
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

Operation *firstUfApplication(Operation *root, bool math) {
  return findUfApplication(root, [&](const UfApplication &a) {
    return isFpMathUf(a.op) ? math : bool(ufCallee(a.op));
  });
}

std::pair<LemmaOp, Operation *> overriddenAxiom(Operation *module) {
  for (Region &r : module->getRegions())
    for (Block &b : r)
      for (auto l : b.getOps<LemmaOp>())
        if (l.isAxiom())
          if (Operation *a = findUfApplication(l, [](const UfApplication &a) {
                return bool(ufOverriddenCallee(a.op));
              }))
            return {l, a};
  return {LemmaOp(), nullptr};
}

std::optional<UfApplication> triggerOf(LemmaOp axiom) {
  std::optional<UfApplication> found;
  bool ambiguous = false;
  for (Region *r : axiom.getFormulaRegions()) {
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
