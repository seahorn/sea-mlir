# Floating-point math ops and declared error bounds (proposal)

Status: accepted, decisions **M1** to **M15** (section 10) as
recommended. Implemented: steps 1 to 3 of section 11 (`sea.fp.sqrt`,
`sea.fp.reciprocal`, the vendored LLVM libc headers, `sea.fp.log`,
`sea.fp.rsqrt`), step 4 (the `ulp` attribute, `fp.ulp`, no folding, the
bound check, the table rows of sea-run in the row syntax of user UFs;
"As implemented" at the end of 6.2), step 5 (`--fp-math=refuse|uf`, run
B with the bound, the `uf.value` fields, the `fnval:` rows and the
`table=` mark of a confirmed sat; end of 7.3) and step 6 without the f32
rsqrt driver (the `--exhaustive-fp` batches of the four ops). Validation is
narrower than section 8: rsqrt is checked against `decimal` only (no z3
bracket over reals); the step helper's unit test counts APFloat `next`
steps from a sample of f16 values (every f16 pair within 8 steps of
every 37th encoding) and the edges, and M2's conversion hypothesis is
unchecked; no bounded op is in check-semantics.py's NO_FOLD list (the
no-fold property is a lit test, test/Interp/float/ulp-bound.mlir, for
each of the five ops with `ulp 1`). It extends docs/design/FloatingPoint.md (D24, `sea.fp.exp`)
and docs/design/UninterpretedFunctions.md (sections 5 and 6; first `--fp-exp=uf`, now `--fp-math=uf`),
and changes two accepted decisions of the latter (UF D1 and D4; M10 and
M14 say why).

## 1. Goal and scope

- New ops for sea-run: `sea.fp.log`, `sea.fp.sqrt`, `sea.fp.rsqrt`
  (`1 / sqrt(x)`), `sea.fp.reciprocal` (`1 / x`), f16, bf16, f32 and f64.
- A declared error bound per op, `ulp n`, on these four and on the
  existing `sea.fp.exp`. An accelerator computes `exp` or `rsqrt` from a
  lookup table and an interpolation, not correctly rounded: the program
  states how far its result may be from the correctly rounded one.
- sea-run is the priority: programs that compute with these functions run
  as their own reference, replacing hand-written f64 references in the
  host language. sea-vc's aim is to not refuse such programs, not to model
  the functions well: what has no exact SMT encoding becomes an
  uninterpreted function (UF) under one switch. A later FP abstraction (or
  a user's own UFs) is expected to replace most of this before the VC.

Out of scope: other functions (`exp2`, `log2`, `tanh`, ...; the same
pattern applies, section 11), FP abstraction passes, and the SMT encoding of the
bound itself (an open item, O-M3).

## 2. Primer

For readers who know IEEE 754 at the level of FloatingPoint.md, section 2.

### 2.1 ulp and steps

An **ulp** (unit in the last place) of a float `y` is the gap between `y`
and the next representable value of larger magnitude. It is not a fixed
size: it doubles at each power of two, and it is constant over the
subnormals. In f32, ulp(1.0) is 2^-23 and ulp(2^100) is 2^77.

Two common ways to say "within n ulps":

1. **Real-valued error.** `|y - f(x)| / ulp(f(x)) <= n`, with `f(x)` the
   exact real result. libm accuracy tables use this (LLVM libc's tables
   report "max ULP" this way). A correctly rounded result has error at most
   0.5 under to nearest. It needs the exact real value to check, so it is
   checkable only with a high-precision reference, and it is awkward at a
   power of two, where the ulp below is half the ulp above.
2. **Steps in the encoding.** For two non-NaN floats of the same sign, the
   IEEE encodings without the sign bit are integers in the order of the
   magnitudes, consecutive values differing by 1: +0 is 0, the smallest
   subnormal 1, ..., the largest finite `0x7F7FFFFF` (f32), +inf
   `0x7F800000`. The number of **steps** between `y` and `c` is the
   difference of those integers. "Within n steps of the correctly rounded
   value c" is a bit-vector test on `y` and `c`, the same in sea-run and in
   SMT, and needs no real number once `c` is known.

Steps and real-valued error differ by a factor of up to 2 where the
values straddle a power of two (the ulp halves below it): a result n
steps from the correctly rounded value has a real-valued error of at
most n + 0.5 ulps away from powers of two, and up to about 2n + 0.5 next
to one (hypothesis for the exact constants; the design does not depend on
them).

### 2.2 Correctly rounded references

A correctly rounded function has one right answer per input and rounding
mode (FloatingPoint.md, 2.4). IEEE 754 requires it for `sqrt` and division
(so `reciprocal(x) = 1 / x`); it recommends it for `exp`, `log` and
`rSqrt`, without requiring it. A correctly rounded reference makes the
bound a definition: the set of allowed results is fixed by the input, the
op and `n`, independently of any library.

For `sqrt` and `rsqrt` no input is a tie: a midpoint between two floats
of precision p has p + 1 significant bits ending in 1; its square has more
than p significant bits (and its inverse square is not a dyadic rational),
so neither is a float input. For `exp` and `log` a tie is impossible as
well (the results are transcendental, except `exp(0)` and `log(1)`).
Ties then do not need a rule, and a reference with enough precision rounds
right.

### 2.3 Special values per op

IEEE 754-2019 (9.2.1 for `log` and `rSqrt`, 5.4.1 for `sqrt` and
division) and z3's `fp.sqrt` / `fp.div` (z3 5.5.0) agree on these. NaN
results are the environment's canonical NaN (`nan = canonical`).

| input | exp | log | sqrt | rsqrt | reciprocal |
| --- | --- | --- | --- | --- | --- |
| NaN | NaN | NaN | NaN | NaN | NaN |
| +inf | +inf | +inf | +inf | +0 | +0 |
| -inf | +0 | NaN | NaN | NaN | -0 |
| +0 | 1 | -inf | +0 | +inf | +inf |
| -0 | 1 | -inf | -0 | -inf | -inf |
| x < 0 finite | `e^x` | NaN | NaN | NaN | `1 / x` |
| x > 0 finite | `e^x` | `ln x` | `sqrt x` | `1 / sqrt x` | `1 / x` |

`rsqrt(-0)` is -inf, not +inf: IEEE gives `rSqrt(+-0) = +-inf`, and LLVM
libc's `rsqrtf` does the same.

### 2.4 Lookup tables in hardware

An accelerator's `exp` is typically a table of a few hundred entries plus
a polynomial: a deterministic function of the input bits, accurate to a
few ulps in the common range, and with its own treatment of the edges
(saturation near overflow, flushing near underflow). Two calls with the
same input give the same output. Section 5 models exactly that: an
unknown deterministic function within the declared bound of the correctly
rounded one.

## 3. The proposal in short

- Four new ops with the shape of `sea.fp.exp`: one float operand, a
  rounding mode, a result of the same type. `sqrt` and `reciprocal` take
  all five rounding modes; `exp`, `log` and `rsqrt` only `to_nearest_even`
  (M6).
- An optional attribute `ulp` on the five ops: absent means correctly
  rounded; `ulp n`, n >= 1, means the result is some value within n
  steps of the correctly rounded value, same sign, for every input that is
  not special; special inputs (NaN, +-inf, +-0, and the negative inputs
  of `log` / `sqrt` / `rsqrt`) keep their exact result (M2 to M4).
- A bounded op is an unknown deterministic function of its argument bits,
  one per (op, type, mode, n) (M5): the table of the hardware.
- sea-run: the value is the correctly rounded one by default; the table can
  be pinned per argument from the inputs (`fn.<name>@<arg>=<value>`,
  checked against the bound, M14), so a counterexample replays with the
  hardware's values.
- sea-run references (M7, M8): `sqrt` and `rsqrt` exact with `APInt`
  integer arithmetic (every format; `sqrt` every mode); `reciprocal` with
  APFloat's `divide`; `log` with LLVM libc's correctly rounded `log` /
  `logf`, vendored as header-only sources, f16 and bf16 through f64 as for
  exp.
- Folders: an op without `ulp` folds a constant through `evalPureOp`; an
  op with `ulp` never folds (M9).
- sea-vc: `sqrt` and `reciprocal` without `ulp` are exact (`fp.sqrt`,
  `fp.div 1 x`) and need no switch. Everything else is a UF under one
  switch `--fp-math=refuse|uf`, which replaces `--fp-exp` before it is
  released (M10, M11). Run B, the confirmation run, uses the model's table
  where it is within the bound and the correctly rounded value elsewhere
  (M13).

## 4. Ops

```mlir
%l = sea.fp.log to_nearest_even %x : f32
%s = sea.fp.sqrt toward_zero %x : f64
%r = sea.fp.rsqrt to_nearest_even %x ulp 2 : bf16
%q = sea.fp.reciprocal to_nearest_even %x ulp 1 : f16
%e = sea.fp.exp to_nearest_even %x ulp 3 : f32
```

`R(v)` is the correctly rounded value of the real or special `v` under the
op's mode, NaN replaced by the environment's pattern (FloatingPoint.md,
5.2).

| op | value without `ulp` | modes | standard counterparts |
| --- | --- | --- | --- |
| `sea.fp.log` | `R(ln F(a))` | `to_nearest_even` | `math.log`, `llvm.log` (accuracy unspecified) |
| `sea.fp.sqrt` | `R(sqrt F(a))` | all five | `math.sqrt`, `llvm.sqrt` (correctly rounded), constrained `sqrt`; SMT-LIB `fp.sqrt` |
| `sea.fp.rsqrt` | `R(1 / sqrt F(a))`, one rounding | `to_nearest_even` | `math.rsqrt`; LLVM has no intrinsic (targets lower `1 / sqrt` with fast-math) |
| `sea.fp.reciprocal` | `R(1 / F(a))` = `sea.fp.div rm 1.0, a` | all five | none (`arith.divf` of 1.0); hardware `rcp` instructions are approximations |
| `sea.fp.exp` | `R(e^F(a))` (D24, unchanged) | `to_nearest_even` | as today |

`sea.fp.rsqrt` is not `div(1, sqrt(x))`: that rounds twice. `reciprocal`
without `ulp` is the same value as `div`; it exists to carry a bound
(hardware reciprocal units are approximate) and to keep the front end's
operation visible.

All five ops are `Pure`, carry `FpEnvDependent` as the other `sea.fp` ops
(the environment's NaN), and count in the runs' and the VC's
`assume.fp-nan-bits` when they produce a NaN, as `sea.fp.exp` does.

## 5. The declared bound

### 5.1 Definition

For an op with `ulp n` and input `x` of type T, let `c` be the value
of the op without `ulp` (section 4). The op's result is `t(x)`, where `t`
is a function from T's bits to T's bits (5.2) such that, for every `x`:

1. If `x` is special for the op (2.3: NaN, +-inf, +-0, a negative value
   for `log` / `sqrt` / `rsqrt`), `t(x) = c`.
2. Otherwise `t(x)` is not a NaN, has the sign of `c` (a zero's sign
   included), and `|mag(t(x)) - mag(c)| <= n`, where `mag` is the encoding
   without its sign bit.

Consequences, each a direct reading of rule 2 (no extra rule):

- **Overflow at the edge.** `c` the largest finite: `t(x)` may be +inf
  (one step). `c = +inf` by overflow (`exp(100)` in f32): `t(x)` may be the
  largest finite or below it, n - 1 steps down. A table that saturates is
  allowed, one that overflows early too, both within n.
- **Underflow.** `c = +0` by underflow (`exp(-200)` in f32): `t(x)` is +0
  or one of the n smallest positive subnormals; never -0.
- **Results near zero that change sign.** `log(1 + 2^-23)` is positive;
  rule 2 keeps it positive (or +0). `log(1) = +0` is not special (rule 1
  lists inputs, and 1 is not one), so `t(1)` is +0 or a positive
  subnormal within n.
- **Subnormals** are steps like any value (`denormal = ieee`). An engine
  that flushes them is the environment's business (FloatingPoint.md O4,
  O5), not the bound's.
- **Formats.** Steps are in the op's format: an f16 op computed through
  f32 by the hardware is still bounded in f16 steps.
- **n = 0** would be the correctly rounded op; it is spelled by omitting
  the attribute (M15).

### 5.2 A function, not a choice per execution

The op is one unknown function per **(op, type, rounding mode, n)**
across the module: every `sea.fp.exp to_nearest_even ... ulp 2 : f32`
in every program of the module computes the same `t`. Two calls with equal
argument bits give equal results.

That is what a table in hardware does (2.4); it is what the UF encoding
already is (one `fn.sea.fp.exp.<type>`, Ackermann pairs between
applications); and it keys values by argument, which works inside loops,
where sea-run gives a site one value per (site, context) and so cannot
name the executions of one op in successive iterations without new
machinery. The alternative, a fresh value per execution, allows more
behaviours (sound for verification, never seen in hardware) and needs that
machinery. Sites with different `n` are different functions: a module
that declares `exp` within 1 at one site and within 4 at another states
two engines or two claims, and is not forced to reconcile them.

## 6. sea-run

### 6.1 Reference values (the op without `ulp`)

`evalPureOp` returns the correctly rounded value for every op, with or
without `ulp`; the bound only affects where a value may come from (6.2)
and folding (M9).

| op | f32 | f64 | f16, bf16 | source |
| --- | --- | --- | --- | --- |
| `sqrt` | exact | exact | exact | integer square root of the scaled significand with `APInt` and its remainder (round and sticky bits), rounded by the mode; no host FP, no library |
| `rsqrt` | exact | exact | exact | the same integer method for `2^k / sqrt(M)` (an integer division, then an integer square root; inexact unless both are exact), rounded to nearest even |
| `reciprocal` | APFloat `divide(1, x)` | the same | the same | as `sea.fp.div` |
| `log` | LLVM libc `logf` | LLVM libc `log` | through the f64 result, rounded once more | vendored LLVM libc headers (M8) |
| `exp` | unchanged (D24) | | | |

Facts behind the table:

- APFloat has no `sqrt`, `log` or `rsqrt` at the pin; `llvm::exp` is its
  only elementary function (`llvm/include/llvm/ADT/APFloat.h`). LLVMSupport
  compiles LLVM libc's header-only `shared/math` for `exp` only, and the
  installed LLVM ships no libc headers.
- LLVM libc at the pin has, header-only: `log`, `logf`, `logf16`,
  `log_bf16`, `sqrt`, `sqrtf`, `sqrtf16`, `sqrtbf16`, `rsqrtf`,
  `rsqrtf16`; no `rsqrt` for f64. Its accuracy table lists `logf` as
  tested exhaustively and `log` on random inputs against MPFR, both
  correctly rounded by design, as `exp`.
- `rsqrtf` computes `1.0 / sqrt((double)x)` and rounds to f32. It is
  correctly rounded on every positive finite f32 input: checked for all
  2^31 - 2^23 - 1 of them with an exact integer test (the rounding interval
  of the result, `m_lo^2 * x < 1 < m_hi^2 * x` over 128-bit integers), no
  failure and no tie. So it serves as a cross-check of the exact method,
  not as the reference (it has no f64 form).
- Through f64 for f16 and bf16 `log`: the same argument as for `exp`
  (D24), to be checked exhaustively before relying on it (the gate below);
  if an input fails, those formats use `logf16` / `log_bf16` instead.

Every reference ignores the host's FP state: the integer methods use no
FP at all, and the libc code runs under the host's default mode, as
`llvm::exp` does today (sea-run never changes the FP environment of the
process).

### 6.2 The table of a bounded op

- **Default.** With no input for an argument, the value is the reference
  (`origin=real`). A run that never pins a value is one valid execution,
  the one where the hardware is correctly rounded.
- **Inputs.** `--input` and `--input-file` take a row of a function:
  `fn.sea.fp.exp.f32.rne.ulp2@0x3F800000=0x402DF855`, the function's VC
  name (7.2), `@`, the argument bits, `=`, the value bits (the shape of
  the memory-cell syntax `<site>@<addr>=<v>`). The syntax is the one of
  a user's uninterpreted function's rows (`sea.uf`),
  `fn.<name>@<arg>[,<arg>...]=<value>`, bits in unsigned decimal or 0x
  hex, read by the same parser; the bounded op adds the bound check
  when a row becomes a value. A value within
  the bound is a behaviour the op declares (a hardware table may give it),
  not an approximation of the reference. A row outside the bound is the
  error `interp.fp-bound` (with the reference and the step count), not a
  clamp; a row for an op without `ulp` is the error `interp.fp-exact`
  (its only value is the reference); a row for a function the program has
  no op of is the error `interp.fn-unknown`, as an unknown site is; a
  second row for one argument `interp.input-duplicate`; a row whose bits
  do not fit the type `interp.fn-row`.
- **Output.** One `fnval: fn=<f> arg=<bits> value=<bits> origin=input`
  line per pinned row used, in the `nondet:` style and the format of the
  user UFs' rows (`fn=` the bare name, without `fn.`:
  `fn=sea.fp.exp.f32.rne.ulp2`), so a saved run replays; one
  `fp.table: fn=<f> rows=<n> input=<k>`
  line per bounded function executed (also with k = 0): n distinct
  arguments, k of them from rows, so every run says how many values it
  took from the reference. jsonl records `fnval` and `fp.table`.
- **Fuzzing** varies no table values yet (O-M2).

As implemented (rows):

- Rows are the sea.uf rows of `--input` / `--input-file` / fuzz seeds
  (one parser, `parseUfRow`); a name starting with `sea.fp.` names a math
  op's function (a sea.uf symbol cannot start with `sea.`), checked when
  the input is read (`ufRowWidth`): a name no op of the module has, a
  second argument, an argument or value wider than the type are
  `interp.input-fn` (not the separate `interp.fn-unknown` /
  `interp.fn-row` above: one kind for every malformed row); the value
  outside the bound `interp.fp-bound` (`checkFpMathRow`: the reference and
  the distance); an op without `ulp` `interp.fp-exact`; a second row
  `interp.input-duplicate`.
- Without a row: the reference, also under `--missing=error` and
  `--missing=zero` (a bounded op always has one); under
  `--missing=random` a value drawn within the bound
  (`fpMathDrawWithin`: k encodings from the reference, k uniform in
  [-n, n], clamped at +-0 and +-inf, the reference at a special input).
  The run's table keeps one value per argument (`origin=random`).
- Fuzzing draws too (a change of the decision above, O-M2): a fresh or
  mutated value outside the bound is moved into it by its low bits
  (`fpMathDrawWithin`) and kept as the trial's input, so a corpus file
  holds rows within the bound; a target reached after a value other than
  the reference is `uf=model` under `sea-vc --reach-fuzz`, as after a
  sea.uf value.
- `fnval:` lines: the values other than the reference only (a
  reference value is no row a replay needs); `fp.table:` adds
  `random=<r>`, the values drawn by `--missing=random`.

## 7. sea-vc

### 7.1 Exact encodings

- `sea.fp.sqrt rm` without `ulp`: a new Expr node `FP_SQRT` (z3 `fp.sqrt`,
  Bitwuzla `FP_SQRT`), result bits as every FP op
  (`ite(isNaN r, canonical, to_ieee_bv r)`), counted in
  `assume.fp-nan-bits`. No switch: it is as exact as `fp.div`.
- `sea.fp.reciprocal rm` without `ulp`: `FP_DIV(rm, 1.0, a)`, the
  existing node.

### 7.2 Uninterpreted functions

- `--fp-math=refuse|uf` (default `refuse`: `vc.fp-op-unsupported`, as
  today for exp) replaces `--fp-exp` (M10). Under `uf`, every op of this
  note that 7.1 does not encode is a UF application of its argument bits:
  `exp`, `log`, `rsqrt` always, `sqrt` and `reciprocal` with `ulp`.
- Names (M12): `fn.sea.fp.<op>.<type>` for an op without `ulp`
  (`fn.sea.fp.exp.f32`, as today) and `fn.sea.fp.<op>.<type>.<mode>.ulp<n>`
  with one (`fn.sea.fp.exp.f32.rne.ulp2`; the mode short name as in
  SMT-LIB, lower case). One name per function of 5.2, so applications of
  one function share Ackermann pairs and applications of two never do.
- Everything else of UninterpretedFunctions.md sections 5 and 6 carries
  over per function: eager lowering, premise-free pair deciders,
  `vc.uf-binder`, `vc.uf-arena`, `lemma.uf`, the `vc.ackermann-uf` and
  `vc.uf-model` counters, the reserved prefix `fn.`.
- An unsat holds for every function, so for every table within the bound
  and for the reference: no new assumption, no ledger line. The bound is
  not encoded (O-M3); the special values are not either (as for exp):
  a program that needs them states them with a wrapper (O-M4).

### 7.3 Counterexamples: run B with the bound

Before the bounds run B used the reference exp. With bounds, the declared
semantics is a set of tables.
Proposed run B (M13): at each application, the model's value if it is
within the bound of the reference (5.1; for an op without `ulp`, equal to
it), else the reference. That table is a valid function: rows keyed by
argument, each in the bound. So run B is an execution of the program's
declared semantics.

- Every model value in the bound: run B is run A (same values), so the
  sat is confirmed with `path=same`; the table pins the hardware values
  of the counterexample.
- Some are not: run B replaces them; it fails the assert (confirmed,
  `path=same|diverged`) or not (unconfirmed, status 10).
- Output: `uf.value: <op>(<arg>) = <model> real=<ref> type=<t>` keeps its
  form for values outside the bound, with ` ulp=<n> steps=<d>` added when
  the op has a bound (`d` = steps from the reference, absent when the
  signs differ or a NaN is involved); the jsonl record `uf-value` gains
  `fn` = the op name (today always `exp`), `ulp`, `steps`. On a confirmed
  sat, the rows run B took from the model print as `fnval:` lines
  (`origin=model`), which `sea-run --input-file` reads.
- For ops without `ulp` this is exactly today's run B: the only value in
  the bound is the reference.
- `--reach` and `--unroll-check-cuts`: `uf=real` keeps its name and now
  means "reached by run B with the reference values"; a target reached
  after a value other than the reference is `uf=model` (as implemented,
  below).
- A model-only function (a future user UF with no body) has no run B, as
  section 6 of UninterpretedFunctions.md says; nothing here changes that.

As implemented: run B records its reads (`replayReal`); on a confirmed
sat, the values run B took that are not the reference (bounded ops only,
within their bounds) print as `fnval:` lines (`origin=model`, before the
`uf-cex:` line) and the line ends with ` table=<f,...>` (jsonl `table`),
the functions whose table the counterexample depends on: no side is
taken on which table the hardware has, as for `model-only=` of sea.uf
functions. The cut check and the `--check-inb` / `--split-asserts`
parts read `table` as `model_only`: the cut or part is `uf=model`.
Under `--reach`, a target run B reaches after the first value of a
bounded op that is not the reference is `uf=model`, the rule of sea.uf
values (per target, after the first such value; `ModelSource::
tableDependent`); a target run B reaches before any such value stays
`uf=real`. The test is test/VC/fp/math-uf-jobs.test (reach, cut check,
`--split-asserts` and `--check-inb` parts).

### 7.4 Folding and the abstraction

Folding a bounded op would replace it by the reference value, and an
unsat would then hold only for tables that agree with the reference at
the folded arguments. So bounded ops never fold (M9). Ops without `ulp`
fold as `sea.fp.exp` does today; the unsat of `--fp-math=uf` then holds
for every function that agrees with the reference at the folded
arguments, which includes the reference.

## 8. Validation

- `utils/check-semantics.py` (the protected oracle), for each new op on
  the edge values, the special inputs of 2.3, the overflow and underflow
  thresholds, values around 1 (for log) and random values, in every
  format, sea-run and `--fold`:
  - `sqrt`, every mode, and `reciprocal`, every mode: z3 `fp.sqrt` /
    `fp.div` simplified to bits (as the other ops); also the VC encoding
    with `--sea-expr-eval` (z3, and Bitwuzla for f16 / f32 / f64).
  - `rsqrt`: z3 over reals: the result's rounding interval brackets the
    exact value, `m_lo^2 * x < 1 < m_hi^2 * x` (no FP theory needed), plus
    the special values; and Python `decimal` at 60 digits as for exp.
  - `log`: Python `decimal`'s `ln` at 60 digits rounded once, the method
    and the midpoint guard of exp.
  - `ulp`: a bounded op does not fold (in the oracle's NO_FOLD list); its
    `evalPureOp` value is the reference.
- The step-distance helper (one function shared by sea-run's input check
  and run B): a unit test against a definition by counting `next` steps
  with APFloat, every f16 pair within 8 steps of a sample of values, the
  edges (largest finite and +inf, +0 and the smallest subnormal, the
  powers of two).
- Gate (`--exhaustive-fp`, `just fp-exhaustive`): every f16 and bf16 input
  of `log`, `sqrt` (five modes), `rsqrt`, `reciprocal` (five modes); 2^16
  random inputs of f32 and f64 for each; and every positive f32 input of
  `rsqrt` against LLVM libc's `rsqrtf` (a C++ driver, about a minute on
  one core).
- Interpreter and roundtrip tests per op; verifier tests (`ulp` = 0 or
  negative, a mode other than `to_nearest_even` for `exp` / `log` /
  `rsqrt`); sea-run tests of the table inputs (in bound, out of bound,
  for an exact op) and the `fnval:` / `fp.table:` lines; VC tests: a
  `sqrt` lemma (`sqrt(x) * sqrt(x)` vs `x` is sat, replayed), a
  `reciprocal` one, a UF sat confirmed with a model table within the
  bound (`path=same`, `fnval:` lines replayed by sea-run), and one
  unconfirmed with a value outside it.

## 9. What is sea-run only, what is sea-vc

| op | sea-run | sea-vc, default | sea-vc, `--fp-math=uf` |
| --- | --- | --- | --- |
| `sqrt`, `reciprocal` without `ulp` | reference | exact | exact |
| `sqrt`, `reciprocal` with `ulp` | reference or pinned rows | `vc.fp-op-unsupported` | UF |
| `exp`, `log`, `rsqrt`, with or without `ulp` | reference or pinned rows (with `ulp`) | `vc.fp-op-unsupported` | UF |

## 10. Decisions

### M1. Where the bound lives

| option | for | against |
| --- | --- | --- |
| (a) attribute `ulp` on each op | per-site claims (a kernel mixing a hardware table and a host value); the front end writes what it knows next to the op; no environment change | the same number repeated on every op of a kernel |
| (b) a `sea.fp_env` key per op kind (`ulp = {exp = 2}`) | one place; an engine property, as `nan` and `denormal` are | one engine per module; a per-site difference needs a new mechanism |
| (c) both, the op's attribute winning | most flexible | two sources for one fact |

Recommendation, accepted: **(a)**, as asked. (b) stays possible later as a default
the verifier copies onto ops.

### M2. What "within n ulps" measures

| option | for | against |
| --- | --- | --- |
| (a) steps in the encoding from the correctly rounded value, same sign (5.1) | a bit-vector test, identical in sea-run, run B and a later SMT encoding; no real numbers; one rule covers subnormals, overflow and underflow | not the libm convention: a front end converts a vendor's figure (below) |
| (b) real error over `ulp(exact result)` (libm) | matches vendor documentation | needs a high-precision reference to check every value; awkward at binade edges; no SMT form |
| (c) real error over `ulp(correctly rounded result)` | between the two | same checking cost as (b) |

Recommendation, accepted: **(a)**. A vendor's "max error e ulps" (real-valued, (b))
converts to `n = ceil(e + 0.5)` steps away from powers of two and up to
`ceil(2e + 1)` next to one; `ceil(2e + 1)` is safe everywhere (hypothesis,
2.1, to check with the step helper's tests).

### M3. Which inputs are special (exact under any bound)

| option | for | against |
| --- | --- | --- |
| (a) NaN, +-inf, +-0, and the negative inputs of log / sqrt / rsqrt (2.3) | the IEEE special-case lists; the classes a table never stores (hardware handles them by comparisons); keeps NaN out of bounded results | `log(1) = +0` and `exp` at tiny inputs (`= 1`) are bounded like other values |
| (b) (a) plus exact results (`log(1)`, `sqrt` of a perfect square, `reciprocal` of a power of two) | tighter | hardware tables do not promise exact results; more cases to define and test |
| (c) none: the bound everywhere, NaN included | simplest rule | a NaN in place of a number, or a number for `log(-1)`, is not an approximation |

Recommendation, accepted: **(a)**.

### M4. Edges of the bound

| option | for | against |
| --- | --- | --- |
| (a) the uniform rule of 5.1: infinity is one step past the largest finite, zero one step below the smallest subnormal, the sign fixed | no extra rule; allows saturating and early-overflowing tables alike | allows a finite input to give +inf (when `c` is within n of the largest finite) |
| (b) finite stays finite, infinite stays infinite | closer to "approximation of a real" | two more rules, a different set for each, and it forbids real saturating tables (a finite result for an overflowing input) |

Recommendation, accepted: **(a)**.

### M5. A bounded op is a function or a choice per execution

Section 5.2. Recommendation, accepted: **a function per (op, type, mode, n)**.

### M6. Rounding modes

| option | for | against |
| --- | --- | --- |
| (a) `sqrt` and `reciprocal` all five, `exp` / `log` / `rsqrt` `to_nearest_even` only | the IEEE-required ops take modes as `div` does (exact references exist for every mode, `fp.sqrt` / `fp.div` take one); libc's `log` answers to nearest only, as `exp` | `rsqrt` could take all five with the integer method |
| (b) `to_nearest_even` only for all five | fewest tests | `sqrt` under a directed mode is a normal IEEE operation the encoding has |
| (c) all five for all, other modes refused at run time | uniform syntax | a verifier that accepts what no tool computes |

Recommendation, accepted: **(a)**; `rsqrt` under other modes when a use appears.

### M7. sea-run references for sqrt and rsqrt

| option | for | against |
| --- | --- | --- |
| (a) exact integer methods with `APInt`, every format | one path for four formats; `sqrt` in every mode; no host FP; f64 `rsqrt` covered | about 100 lines of new arithmetic, validated by z3 and the exhaustive gate |
| (b) LLVM libc (`sqrt*`, `rsqrtf`, `rsqrtf16`) | existing, tested code | no f64 `rsqrt`; libc's `sqrt` takes the mode from the host's FP environment, so modes other than nearest need `fesetround` around each call |
| (c) host `std::sqrt` | trivial | the host FP state and only one mode; rejected for the other ops already (D17) |

Recommendation, accepted: **(a)**, with `rsqrtf` as a cross-check in the gate.

### M8. Getting LLVM libc's log into sea-mlir

| option | for | against |
| --- | --- | --- |
| (a) vendor the header closure at the pin into `third_party/llvm-libc` (about 135 headers, 0.5 MB for `log`, `logf`, `rsqrtf`; Apache-2.0 WITH LLVM-exception, the project's license) with a script that copies it from an LLVM checkout | self-contained; the Docker build and the dev package need nothing new; refreshed with a pin bump | a copy of third-party code in the tree; REUSE entries |
| (b) a CMake path to the LLVM source's `libc/` (`SEA_LLVM_LIBC_DIR`) | no copy | the Docker image deletes the LLVM source after the install; every build needs the source checkout |
| (c) an `llvm::log` in APFloat upstream, then a pin bump | the cleanest end state | an LLVM change and a pin bump before sea-run gets `log` |
| (d) MPFR | any function, any mode | a new LGPL dependency for one function |

Recommendation, accepted: **(a)** now, (c) as a follow-up that lets (a) shrink.
As implemented: 203 headers, 1.6 MB, the closure of `log` and `logf`
only (rsqrt is computed with integer arithmetic, so `rsqrtf` is not
vendored).

### M9. Folding

| option | for | against |
| --- | --- | --- |
| (a) fold without `ulp`, never with | an unsat under `--fp-math=uf` holds for every table within the bound (7.4) | constants under a bounded op stay ops (sccp sees no constant there) |
| (b) fold to the reference always | more folding | picks the correctly rounded table: the VC no longer covers the hardware |

Recommendation, accepted: **(a)**.

### M10. One switch for the VC

| option | for | against |
| --- | --- | --- |
| (a) `--fp-math=refuse|uf` replacing `--fp-exp`, no alias | one switch for "do not refuse FP math", what is asked; `--fp-exp` is in no release yet (CHANGELOG, Unreleased), so a rename costs one CHANGELOG entry | overturns UF D1 (a switch per op) |
| (b) `--fp-math`, `--fp-exp` kept as an alias | no edit to the unreleased entry | two names for one thing from the first release on |
| (c) a switch per op (`--fp-exp`, `--fp-log`, ...) as UF D1 | per-op control | five switches, all set together in practice |

Recommendation, accepted: **(a)**. UF D1 chose per-op switches while exp was the
only use; the maintainer's direction since is that the VC should not
refuse these programs and that a UF is the default answer where no exact
encoding exists. A per-op selection can come back as a list value
(`--fp-math=uf:exp,log`) when a use asks for it.

### M11. What becomes a UF

| option | for | against |
| --- | --- | --- |
| (a) section 9's table: exact where an exact encoding exists (sqrt / reciprocal without `ulp`), UF elsewhere | uses the exact encodings the solvers have | sqrt / reciprocal with `ulp` lose information they could keep (O-M3) |
| (b) also encode the bound of sqrt / reciprocal with `ulp`: a UF application plus `steps(y, fp.sqrt(x)) <= n` per application | exact for the declared semantics, cheap (bit-vector arithmetic) | a new kind of side constraint per application; not asked |
| (c) UF for all five whatever the bound | one rule | throws away the exact sqrt and division |

Recommendation, accepted: **(a)**; (b) is O-M3.

### M12. UF names

One function per (op, type, mode, n): `fn.sea.fp.<op>.<type>` without
`ulp` (unchanged for exp), `fn.sea.fp.<op>.<type>.<mode>.ulp<n>` with one.
Alternative: one name per (op, type) with the bound checked per site; it
makes two sites with different bounds share a table, which 5.2 rejects.
Recommendation, accepted: **as stated**.

### M13. Run B

| option | for | against |
| --- | --- | --- |
| (a) the model's value where within the bound, else the reference (7.3) | confirms every sat whose table is a possible hardware table; equals today's run B for ops without `ulp` | the confirmed counterexample may depend on non-reference values (printed as `fnval:` rows) |
| (b) the reference everywhere (today's run B) | no change | rejects counterexamples the declared semantics allows: unconfirmed answers where the program fails |
| (c) only check that run A's values are within the bound | cheapest | no fallback when one value is outside |

Recommendation, accepted: **(a)**.

### M14. Table inputs in sea-run

UF D4 says "no `--uf-value` inputs": a body-less user UF has no
reference, so a row could not be checked and a run from rows would prove
nothing about the function. Here every row is checked against the
reference and the bound, and the rows are the op's semantics, so the
reason does not apply. Options: (a) rows in `--input` / `--input-file`
(6.2); (b) a separate `--fp-table=<file>`; (c) no inputs, only the
reference in sea-run. Recommendation, accepted: **(a)**: one input path, and a sat
of sea-vc replays in sea-run with the same file. D4 stays as it is for
user UFs.

### M15. Attribute details

`ulp` is an optional `I64Attr`, written after the operand as `align` is
on memory ops (`sea.fp.exp to_nearest_even %x ulp 2 : f32`; the generic
form `{ulp = 2}` the proposal had is not available under the dialect's
strict properties), 1 <= n < 2^31;
0, a negative value or a larger one is the verifier error `fp.ulp`. Zero
is refused so that "correctly rounded" has one spelling (absent);
relaxing it later is cheap. The upper limit only keeps the step
arithmetic in 64 bits; no bound on n is meaningful beyond the format's
size. Recommendation, accepted: **as stated**.

## 11. Implementation plan

Each step is a commit (or a small PR of the stack) with its tests, and
leaves the tools working; days for one implementer.

| # | commit | content | tool | days |
| --- | --- | --- | --- | --- |
| 1 | `feat(dialect): sea.fp.sqrt and sea.fp.reciprocal` | ODS, verifiers, the APInt square root, `evalFpOp` cases, folders, check-semantics.py (z3 reference, every mode), roundtrip / interpreter / invalid tests; Expr `FP_SQRT` (z3, Bitwuzla) and the reciprocal as `FP_DIV`, VC lemma tests; FloatingPoint.md 5.2 / 5.3 / 8 rows, CHANGELOG | sea-run, sea-vc (exact) | 1.5 |
| 2 | `build: vendor LLVM libc math headers` | `third_party/llvm-libc` with the copy script and REUSE entries; a smoke unit test calling `log` / `logf` | build | 0.5 |
| 3 | `feat(dialect): sea.fp.log and sea.fp.rsqrt` | ODS (`to_nearest_even` only), the APInt rsqrt, libc `log`, f16 / bf16 through f64, check-semantics.py (decimal for both, z3 reals for rsqrt), tests; sea-vc refuses both (`vc.fp-op-unsupported`) | sea-run | 1.5 |
| 4 | `feat(dialect): declared error bounds on sea.fp math ops` | `ulp` on the five ops, `fp.ulp`, no folding with `ulp`, the step helper and its unit test, sea-run table rows (`fn.<name>@<arg>=<v>`, `interp.fp-bound`, `interp.fp-exact`), `fnval:` / `fp.table:` lines and records, agent guide and output docs; sea-vc refuses a bounded op (`vc.fp-op-unsupported`) | sea-run | 2 |
| 5 | `feat(vc)!: --fp-math=refuse|uf replaces --fp-exp` | the switch, UF names per (op, type, mode, n), the generalized OpSem / Replay / Interpreter paths (today keyed on `FpExpOp`), run B with the bound, `uf.value` fields, `fnval:` rows on a confirmed sat, `--reach` / cut-check marks, `lemma.uf` for every UF op, tests, the CHANGELOG entry of `--fp-exp` rewritten | sea-vc | 2 to 3 |
| 6 | `test: exhaustive gate for the new FP ops` | `--exhaustive-fp` batches for the four ops, the f32 rsqrt driver; docs/agents/gates.md | gate | 1 |

Steps 1 to 4 give sea-run everything asked (about 5.5 days); step 5 the
VC. Step 1 and steps 2-3 are independent; 4 needs 1 and 3; 5 needs 4 and
the `--fp-exp` branch; 6 can run beside 4 and 5. Per step: `check-sea`
and `check-semantics.py` (default cases); `just fp-exhaustive` once at
the top of the stack (FP stays out of the dev loop beyond small cases).
The sea-bed counterpart (its `FPInterp` gains the four ops, unconstrained)
is for that repository's owner.

## 12. Open items

- O-M1 `fp-more-math`: `exp2`, `log2`, `tanh`, `sin` / `cos`, `pow`,
  `erf` on the same pattern (an op, a reference, the bound, a UF), each
  when a use needs it; LLVM libc has most of them header-only, so each is
  a few lines once M8 is in.
- O-M2 `fp-table-fuzz`: `sea-run --fuzz` drawing table rows within the
  bound, so a campaign explores hardware tables, not only the reference.
- O-M3 `fp-bound-vc`: the bound in the VC: for `sqrt` / `reciprocal` with
  `ulp` the exact relational form of M11 (b); for the others, the bound
  against a lemma-supplied enclosure (UninterpretedFunctions.md, section 9).
- O-M4 `fp-special-in-uf`: closed by a pattern, not by the
  encoding. A program that needs a special value of 2.3 wraps the op in
  a `sea.func` whose body selects the exact value at the special inputs
  and applies the op (the UF under `--fp-math=uf`) otherwise; the VC
  stays a bare UF per (op, type, mode, n). Worked example and test:
  docs/agents/sea-vc/uf.md, "Special values and known cases: a wrapper",
  test/Docs/uf.test. UninterpretedFunctions.md, section 8, had the same
  item for exp.
- O-M5 `fp-ulp-env`: a module-wide default bound per op kind (M1 (b)).
- O-M6 `fp-abstraction`: an FP abstraction ahead of the VC; this note's
  UFs are what the VC does until then. (Float state in
  sea-summarize-loops is supported; `summarize.float-value` is gone.)
