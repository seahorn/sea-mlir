// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- Link.h - link side files of sea.func macros -------------*- C++ -*-===//
//
// Linking (docs/design/PureFunctions.md, section 4, (L1)): a side file of
// sea.func macros is parsed into the module's context and its macros are
// moved into the module, before anything else sees the module (sea-vc and
// sea-run --link, the sea-link pass of sea-opt). Rules:
//   - a side file holds sea.func ops only (error link.side-op), so it
//     cannot add or replace a program;
//   - a symbol defined twice (in the module and a side file, in two side
//     files, or twice in one) is an error (link.symbol-clash, naming both
//     positions); no override, no renaming;
//   - a sea.uf declaration (an uninterpreted function) and a definition
//     of its name are an error (link.uf-defined) unless \p overrideUf
//     (sea-vc / sea-run --link-override-uf, sea-link{override-uf=true}):
//     then the definition replaces the declaration, of the same signature,
//     and the attribute goes with it (warning link.uf-overridden per
//     function: the run computes the function by its body);
//   - a side file states the module's sea.fp_env or none; with none it has
//     no FP op (error link.fp-env-mismatch);
//   - every other module attribute of a side file is the module's, same
//     name, equal value (error link.module-attr-mismatch): none is carried
//     into the module; the side module's name and visibility are not
//     linked;
//   - the ops keep their positions in the side file (parseInputFile), so
//     a report of an inlined macro names the side file with inlined-at=
//     the call;
//   - the merged module is verified once, after every file: calls are
//     resolved across files and recursion across files is refused
//     (call.recursive).
//
//===----------------------------------------------------------------------===//

#ifndef SEA_TRANSFORMS_LINK_H
#define SEA_TRANSFORMS_LINK_H

#include "mlir/IR/BuiltinOps.h"
#include "mlir/Pass/Pass.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/StringRef.h"

#include <string>

namespace sea {

/// Parses `file` (parseInputFile in dst's context, not verified alone: its
/// macros may call macros of the module or of a file linked later) and
/// moves its sea.func ops to the end of `dst`'s body. Returns the number
/// of macros moved, or failure with an error (a parse error, link.side-op,
/// link.symbol-clash, link.fp-env-mismatch, link.module-attr-mismatch;
/// nothing is moved then). Does not verify `dst`.
/// \p overrideUf: a definition replaces a sea.uf declaration (above).
mlir::FailureOr<unsigned> linkFile(mlir::ModuleOp dst, llvm::StringRef file,
                                   bool overrideUf = false);

/// linkFile of each of `files` in order, then the verifier and the
/// top-level check (checkTopLevelOps) on `dst`. Returns the number of
/// macros moved, or failure with an error.
mlir::FailureOr<unsigned> linkFiles(mlir::ModuleOp dst,
                                    llvm::ArrayRef<std::string> files,
                                    bool overrideUf = false);

/// sea-link{files=a.mlir,b.mlir override-uf=false}: linkFiles as a module
/// pass.
std::unique_ptr<mlir::Pass> createLinkPass();

} // namespace sea

#endif // SEA_TRANSFORMS_LINK_H
