// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- Semantics.h - concrete semantics of sea ops --------------*- C++ -*-===//
//
// The golden semantics of the pure sea ops: total functions over APInt that
// follow SMT-LIB bit-vector semantics. The interpreter and the op folders
// (SeaOps.cpp, used by sccp / canonicalize) use nothing else to compute
// values, so this file is the one place to check against SMT-LIB. It lives
// in the dialect library so that the folders can call it.
//
//===----------------------------------------------------------------------===//

#ifndef SEA_DIALECT_SEA_SEMANTICS_H
#define SEA_DIALECT_SEA_SEMANTICS_H

#include "mlir/IR/Operation.h"
#include "mlir/Support/LLVM.h"
#include "llvm/ADT/APFloat.h"
#include "llvm/ADT/APInt.h"

#include <optional>

namespace sea {

/// SMT-LIB `bvudiv`: x / 0 is all ones.
llvm::APInt bvUDiv(const llvm::APInt &x, const llvm::APInt &y);
/// SMT-LIB `bvurem`: x % 0 is x.
llvm::APInt bvURem(const llvm::APInt &x, const llvm::APInt &y);
/// SMT-LIB `bvsdiv`, defined from `bvudiv` by the signs of the operands.
llvm::APInt bvSDiv(const llvm::APInt &x, const llvm::APInt &y);
/// SMT-LIB `bvsrem`: the sign follows the dividend; x % 0 is x.
llvm::APInt bvSRem(const llvm::APInt &x, const llvm::APInt &y);
/// SMT-LIB shifts: a shift amount of at least the width gives 0 (shl, lshr)
/// or the sign fill (ashr).
llvm::APInt bvShl(const llvm::APInt &x, const llvm::APInt &y);
llvm::APInt bvLShr(const llvm::APInt &x, const llvm::APInt &y);
llvm::APInt bvAShr(const llvm::APInt &x, const llvm::APInt &y);

class ConstOp;
/// The value of a `sea.const`: its integer, or the bits of its float
/// (FloatAttr, docs/design/FloatingPoint.md, 5.1).
llvm::APInt constBits(ConstOp c);

/// Evaluates a pure value op (`sea.const`, bit-vector ops, `sea.icmp`,
/// `sea.select`, casts, address ops, intrinsics) on concrete operands.
/// Returns std::nullopt if `op` is not one of them. Control ops compute no
/// value and are not here: `sea.br`, `sea.cond_br`, `sea.box.all` and
/// `sea.loop` with `sea.loop.next` / `sea.loop.exit` (docs/design/
/// PureLoops.md), which the interpreter runs; sea.loop's oracle is the
/// differential test against its CFG form (test/Transforms/
/// inline-loops-random.test).
std::optional<llvm::APInt> evalPureOp(mlir::Operation *op,
                                      llvm::ArrayRef<llvm::APInt> operands);

/// The value of a sea.fp op (docs/design/FloatingPoint.md, 7.2): its bits,
/// and for an op that rounds (add, sub, mul, fma, the conversions)
/// APFloat's status, whether the result is a NaN (before the environment
/// replaced it by the canonical pattern) and, for to_si / to_ui, whether
/// the conversion saturated (a NaN or an integral value out of the range:
/// APFloat's opInvalidOp). Computed with APFloat on the operands' bits,
/// under the op's rounding mode; a NaN result is the canonical NaN of the
/// format (`nan = canonical`), a saturated conversion gives 0 for a NaN
/// and else the nearest bound (`fp_to_int = saturate`), the values a
/// verified `sea.fp_env` has. The folders read `nan` (no fold to a NaN) and
/// `saturated` (no fold unless the op is `saturating`), the interpreter
/// both (its warning and the ledger's uses); evalPureOp returns `bits`.
struct FpResult {
  llvm::APInt bits;
  llvm::APFloat::opStatus status = llvm::APFloat::opOK;
  bool nan = false;
  bool saturated = false;
};
/// std::nullopt if `op` is not a sea.fp op.
std::optional<FpResult> evalFpOp(mlir::Operation *op,
                                 llvm::ArrayRef<llvm::APInt> operands);

/// The outcomes in the predicate's set of the sea.fp.cmp \p cmp
/// (FloatingPoint.md, 5.2): bit 0 less, 1 equal, 2 greater, 3 unordered.
/// One table for evalFpOp and the VC's encoding (expr::op::fp::cmpBits).
unsigned fcmpOutcomeSet(mlir::Operation *cmp);

/// The no-wrap promise (`nsw` / `nuw`) of add / sub / mul / shl, or the
/// `nsw` of abs (the input is not the minimal signed value), that the
/// concrete operands break, if any. The op's value is the wrapped one
/// regardless.
std::optional<llvm::StringRef>
brokenWrapPromise(mlir::Operation *op, llvm::ArrayRef<llvm::APInt> operands);

/// The offset of a `sea.ptr.index` (n bits, modular: sum sext(i_k)*s_k + c)
/// from its index values (docs/design/PtrIndex.md).
llvm::APInt ptrIndexOffset(mlir::Operation *op,
                           llvm::ArrayRef<llvm::APInt> indices);

/// The part of a `sea.ptr.index` promise (P1 products, P2 total offset, P3
/// base + offset; nusw or nuw) that the concrete values break, if any. P3
/// is checked only with the base's value (\p base: an address; an abstract
/// pointer has none). The op's value is the wrapped one regardless.
std::optional<llvm::StringRef>
brokenPtrIndexPromise(mlir::Operation *op, std::optional<llvm::APInt> base,
                      llvm::ArrayRef<llvm::APInt> indices);

/// The value of a `sea.load` of the cells \p cells (all of one width), read
/// from its address on: little-endian, the first cell holds the low bits.
/// The interpreter assembles every integer load with it; the load folder
/// (a load of a `sea.mem.const`) too.
llvm::APInt loadCells(llvm::ArrayRef<llvm::APInt> cells);

/// The trip count of one dimension of a `sea.box.all` (docs/design/BoxAll.md):
/// the number of indices lo, lo + step, ... below ub, unsigned: 0 if
/// ub <=u lo, else (ub - lo - 1) /u step + 1 (no wrap; step >= 1). All
/// three have the index width.
llvm::APInt boxTripCount(const llvm::APInt &lo, const llvm::APInt &step,
                         const llvm::APInt &ub);

/// The number of cells a `sea.box.set` writes (docs/design/BoxSet.md): the
/// clamp min(n, 2^(w - a)) for n cells of stride 2^a in a w-bit index
/// space (the cells with stride * t < 2^w), as a 64-bit count (saturated
/// at 2^64 - 1, which no run reaches).
uint64_t boxSetCells(const llvm::APInt &n, unsigned a, unsigned w);

} // namespace sea

#endif // SEA_DIALECT_SEA_SEMANTICS_H
