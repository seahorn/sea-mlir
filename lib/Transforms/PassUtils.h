// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- PassUtils.h - helpers shared by the sea passes -----------*- C++ -*-===//
//
// Checked postconditions: each pass checks its postcondition at the end; a
// violation is a bug in the pass (an internal error), reported as
// `<pass>.postcondition`. Index arithmetic shared by the memory passes.
//
//===----------------------------------------------------------------------===//

#ifndef SEA_TRANSFORMS_PASSUTILS_H
#define SEA_TRANSFORMS_PASSUTILS_H

#include "sea/Dialect/Sea/SeaOps.h"

#include "mlir/IR/Builders.h"

namespace sea {

/// The value of `v` if it is computed from constants by pure ops only, by
/// the op folders (which evaluate by evalPureOp); the IR is not changed.
/// In the VC lowering sccp has folded these already; this keeps the passes
/// right when run alone.
std::optional<llvm::APInt> foldConstant(mlir::Value v);

/// May pointer `p` be the null pointer? No only if every source (through
/// ptr.add / ptr.index bases, select and block arguments) is an object: an
/// allocation, a global, a function address. Shared by
/// sea-guard-null-memhavoc and sea-check-inb.
bool mayBeNullPointer(mlir::Value p);

/// The index `base` plus `off` units (an address, a pointer or a shadow
/// key; `off` has the index width). A shadow key's step must be provably
/// free of carry into its base; else error shadow.key-step, the program is
/// marked and keyStepRefused tells the calling pass to fail.
mlir::Value offsetIndex(mlir::OpBuilder &b, mlir::Location loc,
                        mlir::Value base, mlir::Value off);
/// The index `base` plus the constant `i` units.
mlir::Value offsetIndex(mlir::OpBuilder &b, mlir::Location loc,
                        mlir::Value base, uint64_t i);
/// Do the cells of a sea.box.set on a shadow key (`key + 2^a * t`, t below
/// the count `count` and the clamp) provably stay in the key's w + 1 offset
/// bits? `key` must be a sea.shadow.key; bounds as offsetIndex's.
bool keyRunBounded(mlir::Value key, mlir::Value count, unsigned a);
/// Did offsetIndex refuse a key step in `program` since the last call
/// (clears the mark)?
bool keyStepRefused(mlir::Operation *program);
inline constexpr llvm::StringLiteral kKeyStepRefusedAttr =
    "sea.key_step_refused";

/// The offset of a sea.ptr.index as plain arithmetic (n bits, modular):
/// sext(i_1)*s_1 + ... + c (docs/design/PtrIndex.md). No flags.
mlir::Value ptrIndexOffsetValue(mlir::OpBuilder &b, PtrIndexOp p);

/// The first op of `program` (its own entry included, for block arguments)
/// with a result or block argument whose type satisfies `bad`, or null.
mlir::Operation *findValueOfType(ProgramOp program,
                                 llvm::function_ref<bool(mlir::Type)> bad);

/// Reports a violated postcondition of `pass` at `at` and returns failure.
mlir::LogicalResult postconditionFailed(llvm::StringRef pass,
                                        const llvm::Twine &what,
                                        mlir::Operation *at);

/// A component a generated sea.func declaration takes (the summaries of
/// sea-summarize-loops{generate} and the loop rules' functions): an integer
/// or a float (docs/design/FloatingPoint.md, 7.1 item 8). Memories,
/// pointers, addresses and structs are left out (the manifest's `omitted`).
bool isDeclArgType(mlir::Type t);

/// Passes not audited for float-typed values (docs/design/FloatingPoint.md,
/// 7.1 item 8) call this at their start: the first value of type f64, f32, f16
/// or bf16 under `root` (an operand, a result or a block argument; nested
/// regions included) is error `<kind>.float-value`, naming `pass`, and the
/// result is failure. Success if there is none.
mlir::LogicalResult refuseFloatValues(mlir::Operation *root,
                                      llvm::StringRef kind,
                                      llvm::StringRef pass);

} // namespace sea

#endif // SEA_TRANSFORMS_PASSUTILS_H
