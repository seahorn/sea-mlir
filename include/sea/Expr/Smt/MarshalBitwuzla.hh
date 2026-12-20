// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#ifdef WITH_BITWUZLA
#pragma once

#include "sea/Expr/ExprAPInt.hh"
#include <bitwuzla/cpp/bitwuzla.h>

#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace sea {
namespace solver {

using bzcache_t = std::map<expr::Expr, bitwuzla::Term>;

/// Thrown for an Expr (or a Bitwuzla value) the backend cannot translate.
/// The solver / model entry points report it through sea::diag.
struct bitwuzla_unsupported : std::runtime_error {
  using std::runtime_error::runtime_error;
};

/// FP_TO_BITS in fresh-bits form (docs/design/FloatingPoint.md, 7.3).
/// Bitwuzla has no fp.to_ieee_bv: the encoding of FP_TO_BITS(r) is a fresh
/// bit-vector constant b, with the side constraint `to_fp(b) = r`. Every FP
/// value has an encoding, so for every value of the other symbols some b
/// satisfies it (one b for a non-NaN r, since `=` tells +0 from -0; every
/// NaN encoding for a NaN r, whose bits op::fp::resultBits never reads):
/// asserted in any context, the constraint changes no answer about the
/// other symbols and fixes b where it is read. The solver asserts every
/// one before each check (bitwuzla_solver_impl::assert_fp_bits). A model
/// completes a b whose constraint the check never saw by the bits of r's
/// value (bitwuzla_model_impl::complete): b is in no checked formula and
/// those bits satisfy its constraint, so the extended model is a model.
struct bz_fp_bits {
  struct Def {
    expr::Expr node;     ///< the FP_TO_BITS node
    bitwuzla::Term bits; ///< b, its encoding (also in the cache)
    bitwuzla::Term def;  ///< to_fp(b) = r
  };
  /// in creation order; never shrinks (the cache keeps b)
  std::vector<Def> defs;
  /// FP_TO_BITS node -> its index in defs
  std::map<expr::Expr, size_t> byNode;
};

/// Expr <-> Bitwuzla (C++ API). Bool, bit-vectors, arrays (select / store /
/// const-array), uninterpreted functions and the FP nodes of ExprOpFp.hh
/// (formats Float16 / Float32 / Float64 / Float128: the others are
/// experimental in Bitwuzla and refused); integers and reals are
/// unsupported (bitwuzla_unsupported).
class marshal_bitwuzla {

public:
  /// the symbol of a constant (or declaration): its name as a string
  static std::string name_of(expr::Expr e);

  static bitwuzla::Sort encode_type(expr::Expr exp, bitwuzla::TermManager &tm);

  /// The cache maps every encoded Expr to its term; it must be shared by
  /// everything that talks about the same constants (a constant is a fresh
  /// Bitwuzla term per mk_const). An FP_TO_BITS node not in the cache gets
  /// its fresh bits and side constraint in \p fpBits (bz_fp_bits; the
  /// caller asserts it); without \p fpBits it is unsupported.
  static bitwuzla::Term encode_term(expr::Expr exp, bitwuzla::TermManager &tm,
                                    bzcache_t &cache,
                                    bz_fp_bits *fpBits = nullptr);

  /// Value of `expr` in the current model of `bzla` (the last check_sat must
  /// have returned sat). Constants without a value get their sort's default
  /// (0 / false / const array of the default): the `complete` semantics of
  /// z3's model completion, which Bitwuzla applies unconditionally. A value
  /// of FP or rounding-mode sort is not read back (as z3's, Z3.hh
  /// z3HasFpTerm): `expr` itself, or NONDET when \p complete. An
  /// FP_TO_BITS node not in the cache is unsupported: the caller replaces
  /// every one whose constraint was not asserted by its completed bits
  /// first (bitwuzla_model_impl::eval).
  static expr::Expr eval(expr::Expr expr, expr::ExprFactory &efac,
                         bitwuzla::TermManager &tm, bzcache_t &cache,
                         bool complete, bitwuzla::Bitwuzla &bzla);

  static expr::Expr decode_type(const bitwuzla::Sort &sort,
                                expr::ExprFactory &efac);

  /// A Bitwuzla value term (Bool, bit-vector, array of values) as Expr.
  static expr::Expr decode_value(const bitwuzla::Term &val,
                                 expr::ExprFactory &efac);
};
} // namespace solver
} // namespace sea
#endif
