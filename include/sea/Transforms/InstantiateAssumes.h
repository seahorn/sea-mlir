// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- InstantiateAssumes.h - box.all assumptions -> instances --*- C++ -*-===//
//
// sea-instantiate-assumes (docs/design/LoopWriteRules.md, section 5;
// lib/Transforms/InstantiateAssumes.cpp): a sea.box.all assumption over a
// root input memory replaced by its instances at the cells the program
// reads, with a manifest that labels each assumption complete or
// incomplete.
//
//===----------------------------------------------------------------------===//

#ifndef SEA_TRANSFORMS_INSTANTIATEASSUMES_H
#define SEA_TRANSFORMS_INSTANTIATEASSUMES_H

#include "sea/Dialect/Sea/SeaOps.h"

#include "mlir/IR/BuiltinOps.h"
#include "mlir/Pass/Pass.h"
#include "llvm/Support/JSON.h"

namespace sea {

/// The version of the instances manifest this build writes.
inline constexpr int64_t kInstancesManifestVersion = 1;

/// What sea-instantiate-assumes did to a program.
struct InstantiateCounts {
  /// assumptions replaced by their instances
  uint64_t taken = 0;
  /// box.all assumptions left in place (a warning instances.<why> each)
  uint64_t refused = 0;
  /// of the taken ones, labelled complete
  uint64_t complete = 0;
  /// instance branches made (one per term, or per ordered pair of terms)
  uint64_t instances = 0;
  /// fresh sites made (prophecy indices and witness indices)
  uint64_t sites = 0;
};

struct InstantiateOptions {
  /// the module that holds the witness functions (@<p>.pre.<name>.witness);
  /// null: no witness is looked up
  mlir::ModuleOp module;
  /// when set: one manifest entry per sea.box.all assumption of the
  /// program, taken or refused, appended
  llvm::json::Array *manifestEntries = nullptr;
};

/// Replaces each sea.box.all assumption of `program` that has the
/// precondition shape (LoopWriteRules.md, 5.5) by its instances; warns
/// (instances.<why>) for the others, which stay. Fails on an error
/// (instances.witness-signature) and on a postcondition violation.
///
/// The instantiation reads the program as it is: run on an obligation
/// program of sea-summarize-loops{strip-markers} it gives the loads of the
/// summarized iteration (moved into the program's region, run once) their
/// terms, which covers a precondition on a summarized loop's `ins` memory.
mlir::FailureOr<InstantiateCounts>
instantiateAssumes(ProgramOp program, const InstantiateOptions &opts = {});

/// The manifest file: `{"format": "sea-instances-manifest", "version": 1,
/// "programs": {<name>: {"assumptions": [...]}}}`.
llvm::json::Value instancesManifest(llvm::json::Object programs);

/// The pass (a module pass; option manifest=<file>, required).
std::unique_ptr<mlir::Pass> createInstantiateAssumesPass();

} // namespace sea

#endif // SEA_TRANSFORMS_INSTANTIATEASSUMES_H
