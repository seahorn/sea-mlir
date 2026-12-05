// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

/// Arrays
#pragma once
#include "sea/Expr/ExprApi.hh"
#include "sea/Expr/ExprCore.hh"
#include "sea/Expr/ExprOpBool.hh"
#include "sea/Expr/ExprOpCore.hh"
#include "sea/Expr/TypeCheckerMapUtils.hh"

namespace expr {

namespace op {
enum class ArrayOpKind {
  SELECT,
  STORE,
  CONST_ARRAY,
  ARRAY_MAP,
  ARRAY_DEFAULT,
  AS_ARRAY,
  STORE_MAP,
  SMAP_CONS,
  SMAP_NIL,
  MEM_COPY,
  MEM_SET,
  MEM_HAVOC,
  MEM_FILL,
  MEM_GEN,
  W_STORE,
  W_SELECT
};

namespace typeCheck {
namespace arrayType {

static inline bool checkArray(const Expr &exp, TypeChecker &tc,
                              unsigned numChildren) {
  return exp->arity() == numChildren &&
         correctTypeAny<ARRAY_TY>(exp->first(), tc);
}

static inline void getArrayTypes(const Expr &exp, TypeChecker &tc, Expr &mapTy,
                                 Expr &indexTy, Expr &valTy) {
  mapTy = tc.typeOf(exp->left());
  indexTy = sort::arrayIndexTy(mapTy);
  valTy = sort::arrayValTy(mapTy);
}

/// ensures that the expression's key type matches the arrays's key type
///  checks for the following children (in order): map, index
///  \return the array's value type
struct Select : public TypeCheckBase {
  inline Expr inferType(Expr exp, TypeChecker &tc) override {
    return typeCheck::mapType::select<ARRAY_TY>(exp, tc, getArrayTypes);
  }
};

/// ensures that the index type and value type match the array's index and value
/// types checks for the following children (in order): array, index, value
/// \return ARRAY_TY
struct Store : public TypeCheckBase {
  inline Expr inferType(Expr exp, TypeChecker &tc) override {
    return typeCheck::mapType::store<ARRAY_TY>(exp, tc, getArrayTypes);
  }
};

/// Expected Children types(in order): TYPE_TY, anything
/// \return: ARRAY_TY
struct Const : public TypeCheckBase {
  inline Expr inferType(Expr exp, TypeChecker &tc) override {
    if (exp->arity() != 2)
      return sort::errorTy(exp->efac());

    Expr domain = exp->left();
    Expr value = exp->right();

    if (isOp<TYPE_TY>(tc.typeOf(domain)))
      return sort::arrayTy(domain, tc.typeOf(value));

    return sort::errorTy(exp->efac());
  }
};

/// Expected Children type: ARRAY_TY
/// \return: ARRAY_TY
struct Default : public TypeCheckBase {
  inline Expr inferType(Expr exp, TypeChecker &tc) override {

    if (!checkArray(exp, tc, 1))
      return sort::errorTy(exp->efac());

    Expr array = exp->first();

    return sort::arrayValTy(tc.typeOf(array));
  }
};

/// store-map(arr, base, ocl) (SeaM, thesis Ch. 6, Fig. 6.3): the array
/// `arr` with one cell written for every (offset, value) entry of the
/// offset-value cons list `ocl`, at address base + offset. \return the sort
/// of `arr` (an array). Only the shape of the first two kids and the head
/// of the list are checked: the list is built by op::array::storeMap /
/// smapCons, and walking it here would make every type query linear.
struct StoreMap : public TypeCheckBase {
  /// defined below, after the operators of the list
  inline Expr inferType(Expr exp, TypeChecker &tc) override;
};

/// A memory-operation term (SeaM, docs/design/SeaM-memops.md; MemOps.hh):
/// mcopy(Md, Ms, d, s, n), mset(M, d, n, v), mhavoc(M, H, d, n),
/// mfill(M, d, n, data). \return the
/// sort of the first kid (the memory written), an array. Only the arity and
/// the sort of the memory are checked.
template <unsigned Arity>
struct MemOp : public TypeCheckBase {
  inline Expr inferType(Expr exp, TypeChecker &tc) override {
    if (exp->arity() != Arity || !correctTypeAny<ARRAY_TY>(exp->first(), tc))
      return sort::errorTy(exp->efac());
    return tc.typeOf(exp->first());
  }
};
/// wselect(M, a, S): the sort S (a bit-vector sort of 8r bits) is the
/// result sort; only the arity and the memory are checked.
struct WSelect : public TypeCheckBase {
  inline Expr inferType(Expr exp, TypeChecker &tc) override {
    if (exp->arity() != 4 || !correctTypeAny<ARRAY_TY>(exp->first(), tc))
      return sort::errorTy(exp->efac());
    return exp->arg(2);
  }
};
} // namespace arrayType
} // namespace typeCheck

/// Array operators
NOP_BASE(ArrayOp)

NOP(SELECT, "select", FUNCTIONAL, ArrayOp, typeCheck::arrayType::Select)
NOP(STORE, "store", FUNCTIONAL, ArrayOp, typeCheck::arrayType::Store)
NOP(CONST_ARRAY, "const-array", FUNCTIONAL, ArrayOp,
    typeCheck::arrayType::Const)
NOP(ARRAY_MAP, "array-map", FUNCTIONAL, ArrayOp, typeCheck::Any)
NOP(ARRAY_DEFAULT, "array-default", FUNCTIONAL, ArrayOp,
    typeCheck::arrayType::Default)
NOP(AS_ARRAY, "as-array", FUNCTIONAL, ArrayOp, typeCheck::Any)
/// store-map(arr, base, ocl): see typeCheck::arrayType::StoreMap. Not an
/// SMT-LIB operator: the solvers do not know it, a term that reaches one has
/// to go through expr::expandStoreMaps (include/sea/Expr/StoreMap.hh) first.
NOP(STORE_MAP, "store-map", FUNCTIONAL, ArrayOp, typeCheck::arrayType::StoreMap)
/// The offset-value cons list of a store-map (thesis Fig. 7.2):
/// smap-cons(offset, value, rest), ending in smap-nil. Insertion ordered:
/// the head is the latest insertion; an older entry for the same offset is
/// shadowed by the first one met. Not typed (never a term of its own).
NOP(SMAP_CONS, "smap-cons", FUNCTIONAL, ArrayOp, typeCheck::Any)
NOP(SMAP_NIL, "smap-nil", FUNCTIONAL, ArrayOp, typeCheck::Any)
/// Memory-operation terms (docs/design/SeaM-memops.md, include/sea/Expr/
/// MemOps.hh). Cell j of the result, with in(j, d, n) := (j - d) <u n:
///   mcopy(Md, Ms, d, s, n):  in(j, d, n) ? Ms[s + (j - d)] : Md[j]
///   mset(M, d, n, v):        in(j, d, n) ? v : M[j]
///   mhavoc(M, H, d, n):      in(j, d, n) ? H[j] : M[j]
/// Not SMT-LIB operators: a term that reaches a solver goes through the
/// boundary translation (MemOpTranslator, MemOps.hh) first.
NOP(MEM_COPY, "mcopy", FUNCTIONAL, ArrayOp, typeCheck::arrayType::MemOp<5>)
NOP(MEM_SET, "mset", FUNCTIONAL, ArrayOp, typeCheck::arrayType::MemOp<4>)
NOP(MEM_HAVOC, "mhavoc", FUNCTIONAL, ArrayOp, typeCheck::arrayType::MemOp<4>)
/// mfill(M, d, n, data) (docs/design/MemFill.md): the constant bytes of
/// `data` (a FillData terminal, n = its length as a numeral at the index
/// width, 0 < n < 2^w) written from d:
///   mfill(M, d, n, data):    in(j, d, n) ? data[j - d] : M[j]
/// (seam-lean `rangeFill`). Byte memories only.
NOP(MEM_FILL, "mfill", FUNCTIONAL, ArrayOp, typeCheck::arrayType::MemOp<4>)
/// mgen(M, d, n, a, tv, body) (docs/design/BoxSet.md, "SeaM"): sea.box.set,
/// cell p + 2^a * t := body[tv := t] for t < n, the rest of M. With w the
/// index width, k = j - d (mod 2^w), idx = k >>u a:
///   mgen(M, d, n, a, tv, body):  (k[a-1:0] = 0 and idx <u n) ? body[tv :=
///                                idx] : M[j]
/// n is the i64 count of cells (compared in max(w, 64) bits; the clamp of
/// the definition), a the stride's log2 (an unsigned terminal), tv the
/// body's index (a 64-bit constant unique to the op, free in body only),
/// body a term of the cell sort over tv and outer values. Not SMT-LIB: the
/// boundary translates a read by its read equation (MemOps.hh).
NOP(MEM_GEN, "mgen", FUNCTIONAL, ArrayOp, typeCheck::arrayType::MemOp<6>)
/// Width terms of byte memories (docs/design/SeaM-mixed-width.md):
///   wstore(M, a, v):  the w = bits(v) / 8 bytes of v, little endian, at
///                     a, a + 1, ..., a + w - 1 (bits [8k, 8k + 8) at a + k)
///   wselect(M, a, S): the r bytes at a .. a + r - 1 as one value of sort S
///                     (8r bits), little endian
/// with addresses modulo the index width and 0 < w, r <= 2^n (one access
/// does not revisit an address). Not SMT-LIB operators: the boundary expands
/// them into byte stores / selects (WideExpander, MemOps.hh).
NOP(W_STORE, "wstore", FUNCTIONAL, ArrayOp, typeCheck::arrayType::MemOp<4>)
NOP(W_SELECT, "wselect", FUNCTIONAL, ArrayOp, typeCheck::arrayType::WSelect)

namespace typeCheck {
namespace arrayType {
inline Expr StoreMap::inferType(Expr exp, TypeChecker &tc) {
  if (exp->arity() != 3 || !correctTypeAny<ARRAY_TY>(exp->first(), tc))
    return sort::errorTy(exp->efac());
  Expr ocl = exp->arg(2);
  if (!isOpX<SMAP_CONS>(ocl) && !isOpX<SMAP_NIL>(ocl))
    return sort::errorTy(exp->efac());
  return tc.typeOf(exp->first());
}
} // namespace arrayType
} // namespace typeCheck
} // namespace op

namespace op {
namespace array {
/// The constant bytes of an mfill term: shared, so that a copy of the
/// terminal's value (Terminal::get) does not copy the data.
struct FillData {
  std::shared_ptr<const std::vector<uint8_t>> bytes;
  const std::vector<uint8_t> &get() const { return *bytes; }
  size_t size() const { return bytes->size(); }
};
} // namespace array
} // namespace op

/// \brief Terminal traits for the bytes of an mfill term: printed as
/// `bytes<n>:` and the bytes in hex, compared by content
template <>
struct TerminalTrait<op::array::FillData> {
  static inline void print(std::ostream &OS, const op::array::FillData &d,
                           int depth, bool brkt) {
    static const char hex[] = "0123456789abcdef";
    OS << "bytes" << d.size() << ":";
    for (uint8_t b : d.get())
      OS << hex[b >> 4] << hex[b & 15];
  }
  static inline bool less(const op::array::FillData &a,
                          const op::array::FillData &b) {
    return a.get() < b.get();
  }
  static inline bool equal_to(const op::array::FillData &a,
                              const op::array::FillData &b) {
    return a.bytes == b.bytes || a.get() == b.get();
  }
  static inline size_t hash(const op::array::FillData &d) {
    size_t seed = d.size();
    for (uint8_t b : d.get())
      boost::hash_combine(seed, b);
    return seed;
  }
  static TerminalKind getKind() { return TerminalKind::FILL_DATA; }
  static std::string name() { return "fill-data"; }
  // never a term of its own (a kid of mfill only): the string terminal sort
  static inline Expr inferType(Expr exp, TypeChecker &tc) {
    return op::sort::stringTerminalTy(exp->efac());
  }
};

namespace op {
namespace array {
inline Expr select(const Expr &a, const Expr &idx) {
  return mk<SELECT>(a, idx);
}
inline Expr store(const Expr &a, const Expr &idx, const Expr &v) {
  return mk<STORE>(a, idx, v);
}
inline Expr constArray(const Expr &domain, const Expr &v) {
  return mk<CONST_ARRAY>(domain, v);
}
inline Expr aDefault(const Expr &a) { return mk<ARRAY_DEFAULT>(a); }

/// The empty offset-value list.
inline Expr smapNil(ExprFactory &efac) { return mk<SMAP_NIL>(efac); }
/// The list `rest` with the entry (offset, value) inserted in front.
inline Expr smapCons(const Expr &offset, const Expr &value, const Expr &rest) {
  return mk<SMAP_CONS>(offset, value, rest);
}
/// store-map(a, base, ocl) (thesis Fig. 6.3 / 7.2).
inline Expr storeMap(const Expr &a, const Expr &base, const Expr &ocl) {
  assert(isOpX<SMAP_CONS>(ocl) || isOpX<SMAP_NIL>(ocl));
  return mk<STORE_MAP>(a, base, ocl);
}
/// mcopy(Md, Ms, d, s, n): Md with [d, d + n) copied from Ms at s (Ms is the
/// source as it was before the copy).
inline Expr memCopy(const Expr &md, const Expr &ms, const Expr &d,
                    const Expr &s, const Expr &n) {
  ExprVector args{md, ms, d, s, n};
  return mknary<MEM_COPY>(args.begin(), args.end());
}
/// mset(M, d, n, v): M with [d, d + n) set to the cell value v.
inline Expr memSet(const Expr &m, const Expr &d, const Expr &n, const Expr &v) {
  ExprVector args{m, d, n, v};
  return mknary<MEM_SET>(args.begin(), args.end());
}
/// mhavoc(M, H, d, n): M with [d, d + n) taken from the array H.
inline Expr memHavoc(const Expr &m, const Expr &h, const Expr &d,
                     const Expr &n) {
  ExprVector args{m, h, d, n};
  return mknary<MEM_HAVOC>(args.begin(), args.end());
}
/// The data terminal of an mfill term.
inline Expr fillData(const std::vector<uint8_t> &bytes, ExprFactory &ef) {
  return mkTerm<FillData>(
      FillData{std::make_shared<const std::vector<uint8_t>>(bytes)}, ef);
}
/// mfill(M, d, n, data): M with the constant bytes of \p data (a fillData
/// terminal) at d, d + 1, ...; \p n is the number of bytes, a numeral at the
/// index width.
inline Expr memFill(const Expr &m, const Expr &d, const Expr &n,
                    const Expr &data) {
  ExprVector args{m, d, n, data};
  return mknary<MEM_FILL>(args.begin(), args.end());
}
/// mgen(M, d, n, a, tv, body): M with cell d + 2^a * t set to body[tv := t]
/// for t < n (clamped: 2^a * t < 2^w); \p a is the stride's log2.
inline Expr memGen(const Expr &m, const Expr &d, const Expr &n, unsigned a,
                   const Expr &tv, const Expr &body) {
  ExprVector args{m, d, n, mkTerm<unsigned>(a, m->efac()), tv, body};
  return mknary<MEM_GEN>(args.begin(), args.end());
}
/// The stride log2, the index constant and the body of an mgen term.
inline unsigned genStrideLog2(const Expr &t) {
  return getTerm<unsigned>(t->arg(3));
}
inline Expr genIndexVar(const Expr &t) { return t->arg(4); }
inline Expr genBody(const Expr &t) { return t->arg(5); }
/// The bytes of an mfill term \p t.
inline const std::vector<uint8_t> &fillBytes(const Expr &t) {
  return getTerm<FillData>(t->arg(3)).get();
}
/// The promised alignment argument of a width term (SeaM-mixed-width.md
/// rev 5, A-ALIGN): the access's `align` in bytes, 1 if none / unknown.
inline Expr alignArg(ExprFactory &ef, uint64_t align) {
  return mkTerm<unsigned>(unsigned(align ? align : 1), ef);
}
/// wstore(M, a, v, al): the bytes of v at a .. (little endian); al is the
/// access's promised alignment (meaning: not part of the value).
inline Expr wstore(const Expr &m, const Expr &a, const Expr &v,
                   uint64_t align = 1) {
  ExprVector args{m, a, v, alignArg(m->efac(), align)};
  return mknary<W_STORE>(args.begin(), args.end());
}
/// wselect(M, a, S, al): the bytes at a .. as one value of the bit-vector
/// sort S; al the access's promised alignment.
inline Expr wselect(const Expr &m, const Expr &a, const Expr &resultSort,
                    uint64_t align = 1) {
  ExprVector args{m, a, resultSort, alignArg(m->efac(), align)};
  return mknary<W_SELECT>(args.begin(), args.end());
}
/// The promised alignment of a width term (1 for anything else).
inline uint64_t promisedAlign(const Expr &t) {
  if ((isOpX<W_SELECT>(t) || isOpX<W_STORE>(t)) && t->arity() == 4)
    return getTerm<unsigned>(t->arg(3));
  return 1;
}
} // namespace array
} // namespace op
} // namespace expr
