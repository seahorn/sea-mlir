// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- MemoryOptions.h - sea-vc's memory options ----------------*- C++ -*-===//
//
// The encodings of memory and of pointers. The cl::opt objects of the help
// page `memory`: they register themselves, so --help and --help-page list
// them.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_MEMORYOPTIONS_H
#define SEA_VC_TOOL_MEMORYOPTIONS_H

#include "RunMode.h"
#include "sea/Support/HelpPages.h"
#include "sea/Transforms/Passes.h"

#include "llvm/Support/CommandLine.h"

namespace sea::vcrun {

/// --mem
enum class MemEncoding { Array, Lambda };
/// --ptr-mode
enum class PtrMode { Auto, Opaque, Address };
/// --lambda-simplify
enum class LambdaSimplify { Z3, None };

struct MemoryOptions {
  /// the help category (and page) of the options below
  llvm::cl::OptionCategory &category;

  llvm::cl::opt<MemEncoding> encoding{
      "mem", llvm::cl::desc("Memory encoding: array (default) or lambda"),
      llvm::cl::values(
          clEnumValN(MemEncoding::Array, "array",
                     "SMT arrays (default; --seam rewrites them)"),
          clEnumValN(
              MemEncoding::Lambda, "lambda",
              "SeaHorn's lambda encoding (z3 only; docs/design/Lambda.md)")),
      llvm::cl::init(MemEncoding::Array), llvm::cl::cat(category)};

  llvm::cl::opt<PtrMode> ptrMode{
      "ptr-mode", llvm::cl::desc("Pointer model; default auto"),
      llvm::cl::values(
          clEnumValN(
              PtrMode::Auto, "auto",
              "address mode iff the program has an int-to-ptr (default)"),
          clEnumValN(PtrMode::Opaque, "opaque",
                     "opaque pointers; an int-to-ptr is the error "
                     "vc.int-to-ptr"),
          clEnumValN(PtrMode::Address, "address", "address mode")),
      llvm::cl::init(PtrMode::Auto), llvm::cl::cat(category)};

  llvm::cl::opt<CompanionMode> ptrCompanion{
      "ptr-companion",
      llvm::cl::desc("With --seam, opaque pointers: pointer companion memory; "
                     "default off"),
      llvm::cl::values(
          clEnumValN(CompanionMode::Off, "off", "no companion (default)"),
          clEnumValN(CompanionMode::Exact, "exact",
                     "split pointer loads read the companion (value-exact)"),
          clEnumValN(CompanionMode::Check, "check",
                     "the discharge job of A-PTRINT"),
          clEnumValN(CompanionMode::Assume, "assume",
                     "assume A-PTRINT (reported as seam.ptrint)")),
      llvm::cl::init(CompanionMode::Off), llvm::cl::cat(category)};

  llvm::cl::opt<sea::PtrMetaAddr> ptrMetaAddr{
      "ptr-meta-addr",
      llvm::cl::desc(
          "With --lower: address companion of pointer metadata; default off"),
      llvm::cl::values(
          clEnumValN(sea::PtrMetaAddr::Off, "off",
                     "no address companion (default): the queries of a pointer "
                     "loaded from memory rest on the named assumption "
                     "ptr-meta-intact (the cell holds the bytes of the pointer "
                     "whose metadata it holds; an integer store or a partial "
                     "pointer store over a pointer leaves the old metadata, "
                     "with --ptr-meta-root=free a cell no pointer was stored "
                     "to has free metadata), "
                     "`assume.ptr-meta-intact: unchecked=<n> loads=<n>`, and "
                     "--check-inb lists it in under="),
          clEnumValN(sea::PtrMetaAddr::Check, "check",
                     "a third companion, the address the metadata belongs "
                     "to, stored and copied with the others; every bounds "
                     "check of --check-inb also requires that the pointer's "
                     "address is that one (a stale metadata fails the check); "
                     "the checks rest on ptr-int-copy-inb (pointer bytes that "
                     "reach another pointer's cell other than whole come from "
                     "pointers in their object or one past their end) when "
                     "the program has an integer load and an integer write of "
                     "a pointer-holding memory, or a pointer store / memmove "
                     "into one that may cover part of a stored pointer (no "
                     "align or align below the pointer's size, or a memmove "
                     "length that is not a constant multiple of it), "
                     "`assume.ptr-int-copy-inb: checked=<n> int-loads=<n> "
                     "partial-ptr-writes=<n>`")),
      llvm::cl::init(sea::PtrMetaAddr::Off),
      llvm::cl::cat(category),
      sea::helpPageOnly};

  llvm::cl::opt<sea::PtrMetaRoot> ptrMetaRoot{
      "ptr-meta-root",
      llvm::cl::desc("With --lower: metadata of never-written pointer cells; "
                     "default zero"),
      llvm::cl::values(
          clEnumValN(sea::PtrMetaRoot::Zero, "zero",
                     "constant 0 (default), the metadata of a pointer made "
                     "from an integer: a pointer loaded from a never-written "
                     "cell has size 0 and is not dereferenceable (an assume "
                     "that it is blocks; warning fat.ptr-load-unwritten); "
                     "without integer writes and partial pointer writes into "
                     "a pointer-holding memory, the queries of loaded "
                     "pointers need no ptr-meta-intact"),
          clEnumValN(sea::PtrMetaRoot::Free, "free",
                     "unconstrained: the program's own assumes about such a "
                     "pointer constrain them, and the queries of loaded "
                     "pointers rest on ptr-meta-intact")),
      llvm::cl::init(sea::PtrMetaRoot::Zero),
      llvm::cl::cat(category),
      sea::helpPageOnly};

  // --mem=lambda

  llvm::cl::opt<LambdaSimplify> lambdaSimplify{
      "lambda-simplify",
      llvm::cl::desc("--mem=lambda: simplifier of written values; default z3"),
      llvm::cl::values(
          clEnumValN(LambdaSimplify::Z3, "z3",
                     "z3's simplifier, one cache per VC (SeaHorn's "
                     "--horn-bv2-simplify; default)"),
          clEnumValN(LambdaSimplify::None, "none", "none")),
      llvm::cl::init(LambdaSimplify::Z3),
      llvm::cl::cat(category),
      sea::helpPageOnly};

  llvm::cl::opt<unsigned> lambdaSimplifyEvery{
      "lambda-simplify-every",
      llvm::cl::desc("--mem=lambda: simplify every k-th write; default 1"),
      llvm::cl::init(1), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<bool> lambdaCheckScopes{
      "lambda-check-scopes",
      llvm::cl::desc("--mem=lambda: check written values for free "
                     "bound variables; default off"),
      llvm::cl::init(false), llvm::cl::cat(category), llvm::cl::Hidden};

  llvm::cl::opt<bool> lambdaFinalSimplify{
      "lambda-final-simplify",
      llvm::cl::desc(
          "--mem=lambda: also simplify the whole query with z3; default off"),
      llvm::cl::init(false), llvm::cl::cat(category), sea::helpPageOnly};

  bool lambda() const { return encoding == MemEncoding::Lambda; }
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_MEMORYOPTIONS_H
