// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- Link.cpp - link side files of sea.func macros ----------------------===//
//
// sea::linkFile / linkFiles and the sea-link pass (include/sea/Transforms/
// Link.h; docs/design/PureFunctions.md, section 4).
//
// Contract.
//   Accepts: a module (verified or not) and side files of sea.func ops.
//   Produces: the module with every side file's macros appended, in file
//     order; a declaration (a sea.func without a body) met by a definition
//     of its name, in the module or a side file, is erased (the definition
//     stays where it is); two declarations of one name become one (the
//     first); nothing else changes. linkFiles verifies the result.
//   FP environment (docs/design/FloatingPoint.md, section 6): the module
//     keeps its own `sea.fp_env`. A side file's environment must be the
//     module's: a side file with an environment the module does not have
//     (another one, or one where the module has none), or with an op that
//     depends on the environment (the sea.fp ops) but no environment of
//     its own, is refused.
//   Other module attributes: the module keeps its own. A side file's
//     discardable module attribute must be the module's (the same name
//     with an equal value); one the module lacks or has with another
//     value is refused, never carried: a module attribute holds for every
//     program of the merged module. The side module's inherent attributes,
//     its name and visibility, are not linked.
//   Errors: link.side-op (a side file's top-level op other than sea.func),
//     link.fp-env-mismatch (the FP environment rule above),
//     link.module-attr-mismatch (the module attribute rule above),
//     link.symbol-clash (a symbol defined twice), link.signature-mismatch
//     (a declaration and a definition, or two declarations, of one name
//     with different signatures), link.uf-defined (a definition of a name
//     declared `sea.uf`, an uninterpreted function, or a
//     sea.uf declaration of a defined name; docs/design/
//     UninterpretedFunctions.md, section 7; with overrideUf the definition
//     replaces the declaration instead, warning link.uf-overridden),
//     link.uf-mismatch (two
//     declarations of one name, one with sea.uf); parse and verifier
//     errors as MLIR reports them (call.recursive across files among
//     them).
//
//===----------------------------------------------------------------------===//

#include "sea/Transforms/Link.h"
#include "sea/Dialect/Sea/FloatingPoint.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Interp/Interpreter.h"
#include "sea/Interp/ParseInput.h"
#include "sea/Support/Diag.h"

#include "mlir/IR/SymbolTable.h"
#include "mlir/IR/Verifier.h"
#include "llvm/ADT/StringMap.h"

using namespace mlir;

namespace sea {

static StringAttr symbolNameOf(Operation &op) {
  return op.getAttrOfType<StringAttr>(SymbolTable::getSymbolAttrName());
}

FailureOr<unsigned> linkFile(ModuleOp dst, StringRef file, bool overrideUf) {
  OwningOpRef<ModuleOp> side =
      parseInputFile(file, dst.getContext(), nullptr, /*verify=*/false);
  if (!side)
    return failure();
  bool ok = true;
  for (Operation &op : *side->getBody())
    if (!isa<FuncOp>(op)) {
      diag::error("link.side-op",
                  "'" + op.getName().getStringRef() + "' in side file '" +
                      file + "': a side file holds sea.func ops only",
                  op.getLoc());
      ok = false;
    }
  if (!ok)
    return failure();
  // an attribute's text, "none" for a missing one
  auto attrText = [](Attribute a) {
    if (!a)
      return std::string("none");
    std::string t;
    llvm::raw_string_ostream os(t);
    a.print(os);
    return t;
  };
  // the FP environment: the module's; a side file states the same one or,
  // without FP ops, none
  Attribute env = dst->getAttr(kFpEnvAttrName);
  Attribute sideEnv = (*side)->getAttr(kFpEnvAttrName);
  if (sideEnv && sideEnv != env) {
    diag::error("link.fp-env-mismatch",
                "side file '" + file + "' has the FP environment " +
                    attrText(sideEnv) + ", the module " + attrText(env) +
                    " (a side file states the module's sea.fp_env or none; "
                    "docs/design/FloatingPoint.md, section 6)",
                side->getLoc());
    return failure();
  }
  if (!sideEnv) {
    Operation *fp = nullptr;
    side->walk([&](Operation *op) {
      if (!dependsOnFpEnv(op))
        return WalkResult::advance();
      fp = op;
      return WalkResult::interrupt();
    });
    if (fp) {
      diag::error(
          "link.fp-env-mismatch",
          "'" + fp->getName().getStringRef() + "' in side file '" + file +
              "' depends on the FP environment, and the side "
              "file has no sea.fp_env (the module's: " +
              attrText(env) + "; docs/design/FloatingPoint.md, section 6)",
          fp->getLoc());
      return failure();
    }
  }
  // the other module attributes (discardable ones; the side module's name
  // and visibility are its own and stay behind): each must be the
  // module's, as the FP environment, since a module attribute holds for
  // every program of the merged module
  for (NamedAttribute a : (*side)->getDiscardableAttrs()) {
    if (a.getName() == kFpEnvAttrName)
      continue;
    Attribute mine = dst->getDiscardableAttr(a.getName());
    if (mine == a.getValue())
      continue;
    diag::error("link.module-attr-mismatch",
                "side file '" + file + "' has the module attribute " +
                    a.getName().getValue() + " = " + attrText(a.getValue()) +
                    ", the module " + attrText(mine) +
                    " (a side file states the module's attributes or "
                    "none; docs/design/PureFunctions.md, section 4)",
                side->getLoc());
    ok = false;
  }
  if (!ok)
    return failure();
  // the symbols defined so far: the module's (programs included), then
  // the side file's own, in order
  llvm::StringMap<Operation *> defined;
  for (Operation &op : *dst.getBody())
    if (StringAttr name = symbolNameOf(op))
      defined.try_emplace(name.getValue(), &op);
  // declarations resolved by a definition (or a first declaration)
  SmallVector<Operation *> resolved;
  for (Operation &op : *side->getBody()) {
    StringAttr name = symbolNameOf(op);
    if (!name) // the verifier's, after linking
      continue;
    auto [it, fresh] = defined.try_emplace(name.getValue(), &op);
    if (fresh)
      continue;
    auto prev = dyn_cast<FuncOp>(it->second);
    auto cur = cast<FuncOp>(op);
    if (prev && (prev.isExternal() || cur.isExternal())) {
      if (prev.getFunctionType() != cur.getFunctionType()) {
        // both signatures, the one found and the one it must have
        auto text = [](FuncOp f) {
          std::string t;
          llvm::raw_string_ostream os(t);
          f.getFunctionType().print(os);
          return t;
        };
        diag::error("link.signature-mismatch",
                    "@" + name.getValue() + " of side file '" + file +
                        "' has the signature " + text(cur) + ", expected " +
                        text(prev) + " as the " +
                        (prev.isExternal() ? "declaration" : "definition") +
                        " at " + formatLoc(prev.getLoc()) +
                        " (a declaration and its definition must agree in "
                        "arguments and results)",
                    op.getLoc());
        ok = false;
        continue;
      }
      // an uninterpreted function (sea.uf): a definition replaces it only
      // with overrideUf, and a declaration of one name is one or the other
      // (docs/design/UninterpretedFunctions.md, section 7)
      if (isUfDecl(prev) || isUfDecl(cur)) {
        const bool bothDecls = prev.isExternal() && cur.isExternal();
        if (!bothDecls && overrideUf) {
          // the definition replaces the sea.uf declaration (the same
          // signature, checked above): the attribute goes with it
          FuncOp def = prev.isExternal() ? cur : prev;
          FuncOp decl = prev.isExternal() ? prev : cur;
          // the axioms over the declaration keep their function
          // (kUfOverriddenAttrName: sea-run checks them on the body)
          def->setAttr(kUfOverriddenAttrName, UnitAttr::get(def.getContext()));
          diag::warn("link.uf-overridden",
                     "@" + name.getValue() + ": the definition at " +
                         formatLoc(def.getLoc()) +
                         " replaces the sea.uf declaration at " +
                         formatLoc(decl.getLoc()) +
                         " (--link-override-uf): the run computes it by "
                         "its body",
                     def.getLoc());
        } else if (!bothDecls || isUfDecl(prev) != isUfDecl(cur)) {
          diag::error(bothDecls ? "link.uf-mismatch" : "link.uf-defined",
                      "@" + name.getValue() + " of side file '" + file + "' " +
                          (bothDecls
                               ? std::string("is declared with and without "
                                             "sea.uf (here and at ") +
                                     formatLoc(prev.getLoc()) + ")"
                               : std::string("and the ") +
                                     (prev.isExternal() ? "declaration"
                                                        : "definition") +
                                     " at " + formatLoc(prev.getLoc()) +
                                     ": a definition replaces a sea.uf "
                                     "declaration only with "
                                     "--link-override-uf") +
                          " (docs/design/UninterpretedFunctions.md, section 7)",
                      op.getLoc());
          ok = false;
          continue;
        }
      }
      if (cur.isExternal()) {
        resolved.push_back(cur);
      } else {
        resolved.push_back(prev);
        it->second = cur;
      }
      continue;
    }
    diag::error("link.symbol-clash",
                "@" + name.getValue() + " of side file '" + file +
                    "' is defined already, at " +
                    formatLoc(it->second->getLoc()) +
                    " (no override: rename one)",
                op.getLoc());
    ok = false;
  }
  if (!ok)
    return failure();
  for (Operation *op : resolved)
    op->erase();
  unsigned n = 0;
  Block *body = dst.getBody();
  for (Operation &op : llvm::make_early_inc_range(*side->getBody())) {
    op.remove();
    body->push_back(&op);
    ++n;
  }
  return n;
}

FailureOr<unsigned> linkFiles(ModuleOp dst, ArrayRef<std::string> files,
                              bool overrideUf) {
  unsigned n = 0;
  for (const std::string &f : files) {
    FailureOr<unsigned> k = linkFile(dst, f, overrideUf);
    if (failed(k))
      return failure();
    n += *k;
  }
  // once, after every file: a call may name a macro of any file
  if (failed(verify(dst)) || failed(checkTopLevelOps(dst)))
    return failure();
  return n;
}

namespace {
class LinkPass : public PassWrapper<LinkPass, OperationPass<ModuleOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(LinkPass)

  LinkPass() = default;
  LinkPass(const LinkPass &other) : PassWrapper(other) {}

  StringRef getArgument() const final { return "sea-link"; }
  StringRef getDescription() const final {
    return "Link side files of sea.func macros into the module "
           "(docs/design/PureFunctions.md, section 4)";
  }
  ListOption<std::string> files{
      *this, "files",
      llvm::cl::desc("the side files, linked in order (sea.func ops only)")};
  Option<bool> overrideUf{
      *this, "override-uf",
      llvm::cl::desc("a definition replaces a sea.uf declaration of its name "
                     "(the attribute dropped); default false: "
                     "link.uf-defined"),
      llvm::cl::init(false)};

  void runOnOperation() override {
    if (failed(linkFiles(getOperation(), files, overrideUf)))
      signalPassFailure();
  }
};
} // namespace

std::unique_ptr<Pass> createLinkPass() { return std::make_unique<LinkPass>(); }

} // namespace sea
