# Expr (ported from SeaHorn)

SeaHorn's Expr library (hash-consed terms) and its z3 / Yices backends,
ported from SeaHorn `dev18` at 0cb925cd (`include/seahorn/Expr`,
`lib/seahorn/Smt`, `lib/Support/{SeaLog,SeaDebug,BoostException}.cc`;
SeaDebug's `LOG` is replaced by `sea/Support/Log.h`).
Namespace stays `expr` so changes can be ported back.

sea-mlir uses Expr for SMT terms only. Changes from SeaHorn:

- `ExprLlvm.hh` → `ExprAPInt.hh`: no `llvm::Value` / `BasicBlock` /
  `Function` terminals (and their terminal sorts and `TerminalKind`s); keeps
  `raw_ostream` printing and APInt <-> mpz.
- Not ported: `ExprMemMap`, `HexDump` (memory models, later),
  `ExprOpFiniteMap` (SeaHorn's finite-map transform), `ExprAig.hh`,
  `EvalModel.hh`, `Evaluate.hh`, `EvalUtils.hh`, `ExprCache.hh`,
  `Smt/ZExprConverter.hh` (unused in SeaHorn and do not compile there).
- `namespace seahorn` → `namespace sea` in the SMT and support code.
- `std::unary_function` / `std::binary_function` bases removed (empty,
  deprecated).
- `boost::throw_exception` reports the error and aborts instead of exiting
  silently with status 1.
- Yices is optional (`SEA_ENABLE_YICES`, defines `WITH_YICES2`; the
  backend's sources are empty without it). Yices has no const-array, and
  no lambda is passed to it (a context neither asserts nor evaluates one;
  SeaHorn encoded a const-array as a lambda): every term assumed or
  evaluated in a model passes `yices_solver_impl::to_solver_term`, which
  expands each select over a const-array skeleton into an ite cascade;
  add() applies the same rewrite after d_defs.add. The marshaller refuses
  a const-array that is left.
- New (not in SeaHorn): a Bitwuzla backend (`Smt/*Bitwuzla*`, enabled with
  `BITWUZLA_ROOT` as `WITH_BITWUZLA`; see `docs/design/Bitwuzla.md`), and
  `Smt/ConstArrayDefs.hh`, the const-array definition inlining moved out of
  the Yices backend and shared with it.
- New: `Smt/SolverFactory.h`, where the tools make every solver (backend,
  limits: timeout, rlimit, memory; Yices configuration; the seam-check z3
  setup). A backend not built is an error and a null solver; a nonzero limit the
  backend cannot apply is a warning.
- `ExprToZ.def`: a failed conversion to z3 exits after reporting (SeaHorn
  only asserted, so release builds continued with a null term).
- Argument counts at the solver boundary (`ExprArity.hh`, new): z3, Yices
  and Bitwuzla accept an associative operator (and, or, xor, +, *, bvadd,
  bvmul, bvand, bvor, bvxor, concat) of one or more arguments (one: the
  argument; Boolean xor of more: their parity), MINUS of two or more, and
  every other Boolean, comparison, numeric, bit-vector and array operator
  at its sort rule's arity only; another count is `expr.arity`
  (SeaHorn's ExprToZ read the first two arguments of xor, `=>`, iff, `=`,
  bvsub, bvnand / bvnor / bvxnor and div / mod / rem). The sort rules of
  bvnand / bvnor / bvxnor and div / idiv / mod / rem are binary, unary
  minus unary. The z3 unmarshallers read z3's `=`, iff and `<`, `<=`,
  `>`, `>=` of more arguments as SMT-LIB chains, `=>` as right folds and
  div as left folds (`/` and `div` are left-assoc); mod / rem are binary,
  and `distinct` is pairwise `!=` (true for one argument). SeaHorn had no
  case for `distinct` (`llvm_unreachable`); a z3 operator without a case
  is `smt.unsupported`.
- Experimental: the operator `cases(c0, v0, ..., ck, vk, vdefault)`
  (`ExprOpBool.hh`, `op::cases`): flat, odd arity >= 3, the default last;
  the value of the first `vi` whose `ci` holds, else `vdefault` (the ite
  chain). `cases::make` checks the arity, Boolean conditions and one sort for
  the values; `cases::expand` gives the `boolop::lite` chain. Only `sea-vc
  --vc-join-cases` (a prototype, off by default) builds it, at the joins,
  and expands it at once (`sea/VC/JoinCases.h`): no rewriter, solver,
  backend or evaluator knows it.
- Boolean construction: `boolop::land` / `lor` also take a range and the
  factory (`land(r, efac)`: empty is true); binary `lor(x, x)` is `x`. The
  folds of each helper are documented in `ExprOpBool.hh`.
- Sorts: `TypeChecker` is the only inference (`bind::typeOf` / `sortOf`
  are gone). `bind::declaredSort(c)` reads a constant's declared sort
  (structural). `TypeChecker::check(e)` returns the sort or the failure
  (culprit, why) and the checker prints nothing (no `ERRORBINDER`,
  no `getErrorExp`); inference is iterative; `reset()` drops its cache.
  Function application compares each argument with the declared domain,
  and a lambda is typed `FUNCTIONAL_TY(bound sorts..., body sort)`, the
  form of an `FDECL`'s type (SeaHorn wrapped each bound sort in its own
  `FUNCTIONAL_TY`). A bit-vector sort of width 0 and a narrowing
  `zext` / `sext` are ill-sorted.

`ScopedMarks.hh` (new in sea-mlir): transient node sets without a hash
table. `ENode` has 64 mark bits (the node stays 64 bytes, one chunk of the
factory's small pool; a static_assert keeps it there); `ScopedExprSet`
leases one bit from the factory and `ScopedUseCount` two (0, 1 or more
than one use) for their lifetime, so nested scopes are independent. A
scope holds a reference to every node it marked and clears its bits on
them before it releases them. 64 live leases on one factory is
`expr.marks-exhausted`, a hard failure that lists the live leases (no
fallback: it would hide a leaked scope). Single-threaded, like the factory.
Users: `dagSize`, `sea-vc --dag-stats`, `CanonicalSums` (its walk, and
the use counts of `--vc-canonical-sums-eq=unshared` / `-inner=shared-leaf`)
(`unittests/ExprCore`, `test/Expr/expr-core.test`).

`ExprRewriter.hh` / `ExprRewriteRules.hh` (new in sea-mlir, not part of the
SeaHorn dev18 port): the multi-step rewriter of SeaHorn's branch seam-dev14
and a minimal rule set; see the comments at the top of `ExprRewriter.hh`
for what differs from the branch and from z3. Tested by
`unittests/ExprRewriter` (`test/Expr/rewriter.test`).
`BaseRegistry.hh`: the objects of a SeaM VC (`PTR_SEGMENT(<name>, <base>)`
terms, `ExprOpPtr.hh`, docs/design/PtrSegment.md; their erased twins
`obj.<name>` as aliases) with allocation order, size and kind; filled by `SeaOpSem` (`--seam`), read
by the rewriter's rules.
`ExprOpFp.hh`: the floating-point family `FpOp` (sorts, rounding modes,
`fp.to_fp` of bits, `fp.to_ieee_bv`, arithmetic, conversions, compares
for the conversion bounds) and `op::fp`, the builders of the sea.fp
encodings over bit-vectors; marshalled to z3 and to Bitwuzla (f64 / f32 / f16;
`FP_TO_BITS` as fresh bits with a side constraint, `bz_fp_bits` in
`Smt/MarshalBitwuzla.hh`; docs/design/FloatingPoint.md, 7.3).
`SeaMRules.hh`: the SeaM rewrite rules (pointer normalization, object-aware
compare, read over store / ite, ite and Boolean rules) as one config
(`SeaMRewriteConfig`) and the per-VC driver `SeaMRewriter` (cache +
counters). Each rule's comment names its thesis figure, its assumptions
(`uses: A-SEP` / `A-NULL` / `A-NOWRAP`; only the compares of a ROW step,
access addresses and the commutes of two stores use them) and why its RW_n
suffices. Tests: `unittests/SeaMRules`
(`test/Expr/seam-rules.test`), `test/VC/seam/`.

`Ackermann.hh`: the Ackermann lowering of read-only arrays of a query
(fresh constants per read, functional-consistency constraints, pair
reductions by linear forms) and `AckermannModel`, a `solver::Model` that
rebuilds the arrays from a model of the lowered query
(`docs/design/Ackermann.md`; tests `unittests/Ackermann`).

`ArithShape.hh`: the arithmetic nodes of a VC (`arithKind`, `isArith`) and
the value tree of their operands (through ite, concat, extract, extensions,
bvneg, bvnot; `ValueTrees`), shared by `sea-vc --arith-stats`,
`--split-candidates`, `--ite-stats` and the origin table
(`sea/VC/Origins.h`).

Many headers are not self-contained (they compile only through
`sea/Expr/Expr.hh`), as in SeaHorn. Include `Expr.hh`.

Checked by `utils/check-semantics.py --sea-expr-eval` (via
`tools/sea-expr-eval`): every bit-vector op built as Expr and solved with z3
and with Yices (and Bitwuzla, `--bitwuzla`) agrees with z3's own SMT-LIB
evaluation.
