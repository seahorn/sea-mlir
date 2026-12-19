# Floating-point support

Status: S1a implemented (float types in moves, `sea.bitcast`, `sea.fp_env`,
prints and inputs, the refusals); S1b implemented (`sea.fp.add` / `sub` /
`mul` / `fma` / `cmp` / `class` in sea-run and the folders); S2 implemented (`sea.fp.convert`,
`from_si` / `from_ui`, `to_si` / `to_ui` with `saturating` in sea-run and
the folders, the warning `interp.fp-to-int-saturated`, the runs' counts
`assume.fp-nan-bits: uses=<n>` and `assume.fp-to-int-in-range: uses=<n>`);
S3 implemented (float struct leaves and sea-scalarize-structs, seaimp float
variables, float arguments and values in `sea.func` / `sea.call`,
`sea.lemma` / `sea.apply` and the `sea.box.*` bodies, `sea-link`
environments, the `lib/Transforms` audit and the
`<pass>.float-value` refusal of the passes not audited; `sea.loop` state
was refused until the passes stage; deviations in 10.1); S4 implemented (sea-vc encodes every
`sea.fp` op with z3's FP theory, the compares and classes over bits for
every solver; refusals and deviations in 7.3, "As implemented"); S5
implemented (sea-vc with Bitwuzla on f32 and f16 FP terms, bf16 refused;
7.3, "As implemented (S5)"); S6 implemented (the exhaustive f16 / bf16
gate job and the proofs of the compare and class encodings, `just
fp-exhaustive`; the agent guides and output docs; 9, "As implemented
(S6)"); O17 implemented (FP terms under `--seam` / `--simplify`, opaque to
the rewriter; `--check-inb` parts with FP terms run with z3 when Yices is
the parts' default; 7.3, "As implemented (O17)"); runtime numerics implemented (float `sea.loop` state, f64, `sea.fp.div`,
the IEEE 754-2019 max / min, a correctly rounded `sea.fp.exp` in sea-run;
"As implemented (numerics)"); passes implemented (every pass outside the
VC lowering audited for floats, the `<pass>.float-value` refusals gone;
"As implemented (passes)"); O13 done in sea-bed; O19 done (an engine
per lemma, docs/design/LemmaJobs.md);
S7 dropped (10); done: `sea.fp.log` / `sqrt` / `rsqrt` / `reciprocal`
and a declared error bound per math op (docs/design/FpMath.md). An experiment: the first stages aim at a usable sea-run
on f32, f16 and bf16 in the fewest days, in a form that later stages
extend without rework. Every hard case refuses, aborts, is over-defined,
or rests on a named assumption whose discharge job is designed later.

## Why

Programs that verification users bring to sea-mlir compute with small
floating-point formats (f32, bf16, f16), and the lemmas they need are about
a few operations: an addition that does not overflow, a conversion that
rounds the way the code expects, a comparison that holds for every
non-NaN input. sea has no floating-point values or ops today: values are
bit-vectors, and an exported program with float arithmetic cannot be
written in the dialect at all.

## 1. Requirements

From the users:

- Req1. Types f32, bf16, f16.
- Req2. add, sub, mul, fma, compare, and conversions, each with an explicit
  rounding mode.
- Req3. Classify ops: isnan, isinf, issubnormal.
- Req4. sea-run first (software floating point or host arithmetic).
- Req5. sea-vc encodes to SMT-LIB FloatingPoint, meant for small lemmas.
- Req6. Engine-specific behaviour is a named parameter, not baked in.
- Req7. Take the standard MLIR dialects (arith, math, llvm, smt) into
  account: align names, attributes and semantics where useful, and say
  where and why sea differs.

From the maintainer, for this experiment:

- Req8. The fastest workable prototype that evolves easily. A hard case may
  refuse (an error kind), abort, be over-defined (a fixed total result, as
  sea defines `bvudiv x 0 = ~0`), or rest on a named assumption that a
  later job discharges (as the memory encoding rests on A-INB / A-SEP and
  `--check-inb` discharges it).
- Req9. Few parameters, each with only the values that are easy in both
  sea-run (APFloat) and SMT FP; other values are refused and listed as open
  items.
- Req10. Float values are typed in the IR (decision D1): the verifier tells
  an f16 from a bf16, and analyses (for example a later FP range or
  rounding-error abstract interpretation) see the types without
  reconstructing them.

## 2. Primer

This section is for readers who know bit-vectors and SMT but not IEEE 754.
Every claim marked (z3) was checked with z3 5.5.0 on concrete terms.

### 2.1 Formats

A binary floating-point format has an exponent field of `e` bits and a
significand of `p` bits of precision, of which `p - 1` are stored (the
leading bit is implicit). SMT-LIB writes the sort `(_ FloatingPoint e p)`,
so the second number counts the implicit bit. A value is stored as
`sign (1 bit) | exponent (e bits) | trailing significand (p - 1 bits)`,
most significant bit first.

| format | (e, p) | bits | bias | largest finite | smallest normal | smallest subnormal | canonical quiet NaN |
| --- | --- | --- | --- | --- | --- | --- | --- |
| f32 (IEEE binary32) | (8, 24) | 32 | 127 | about 3.40e38 | 2^-126 | 2^-149 | `0x7FC00000` |
| f16 (IEEE binary16) | (5, 11) | 16 | 15 | 65504 (z3) | 2^-14 | 2^-24 | `0x7E00` |
| bf16 (brain float) | (8, 8) | 16 | 127 | about 3.39e38 (z3) | 2^-126 | 2^-133 | `0x7FC0` |
| f64 (IEEE binary64) | (11, 53) | 64 | 1023 | about 1.80e308 | 2^-1022 | 2^-1074 | `0x7FF8000000000000` |

bf16 is f32 with the low 16 bits dropped: the same exponent range, much
less precision. It is not an IEEE 754 interchange format; LLVM's LangRef
lists only half, float, double and fp128 as the IEEE types whose core
operations it defines (`llvm/docs/LangRef.md:4442`). This design defines
bf16 arithmetic by the same IEEE rules applied to the (8, 8) format, which
is what APFloat (`semBFloat`, `llvm/lib/Support/APFloat.cpp:118`) and the
SMT sort `(_ FloatingPoint 8 8)` do.

### 2.2 Classes of values

The exponent field decides the class:

- exponent all zeros, significand zero: **zero**. There are two, +0 and
  -0. They compare equal (`fp.eq` is true) but are different values
  (SMT-LIB `=` is false; z3). The sign of a zero result follows rules:
  `+0 + -0` is +0 under every rounding mode except toward negative, where
  it is -0 (z3).
- exponent all zeros, significand non-zero: **subnormal** (also called
  denormal). Values below the smallest normal, with fewer significant bits:
  they make underflow gradual. Hardware often offers to replace them by
  zero (section 2.6).
- exponent neither all zeros nor all ones: **normal**.
- exponent all ones, significand zero: **infinity**, +inf and -inf.
- exponent all ones, significand non-zero: **NaN** (not a number), the
  result of invalid operations such as `inf - inf` or `0 * inf`. The top
  bit of the trailing significand is the **quiet bit** in IEEE 754-2008:
  1 is a quiet NaN (qNaN), 0 a signalling NaN (sNaN). The other bits are
  the **payload**, and the sign bit is free too. f32 has 2^24 - 2 NaN bit
  patterns. A NaN compares unordered with everything, itself included:
  `fp.eq NaN NaN` is false, `fp.lt NaN x` is false (z3).

SMT-LIB's FloatingPoint theory has exactly **one** NaN: no sign, no
payload, no quiet bit. `(_ to_fp e p)` applied to a bit-vector maps every
NaN pattern to that one NaN (z3: `((_ to_fp 8 24) #xFFC00001)` is `(_ NaN
8 24)`). The bits of the NaN are not defined: `fp.to_ieee_bv` is a z3
extension, not standard, and for a NaN z3 picks a pattern that a model may
choose (z3 answered `sat` for "NaN whose `fp.to_ieee_bv` is not
`0x7FC00000`", with `0x7F800001`). Bitwuzla has no `fp.to_ieee_bv` at all
(`include/bitwuzla/enums.h` lists no such kind).

### 2.3 Rounding modes

Most real results are not representable; the operation then rounds. IEEE
754 has five rounding modes:

| IEEE 754 name | meaning | SMT-LIB | arith `roundingmode` | APFloat / LLVM |
| --- | --- | --- | --- | --- |
| roundTiesToEven | nearest; on a tie, the even significand | RNE | `to_nearest_even` | `rmNearestTiesToEven` / `round.tonearest` |
| roundTiesToAway | nearest; on a tie, away from zero | RNA | `to_nearest_away` | `rmNearestTiesToAway` / `round.tonearestaway` |
| roundTowardPositive | the next value up | RTP | `upward` | `rmTowardPositive` / `round.upward` |
| roundTowardNegative | the next value down | RTN | `downward` | `rmTowardNegative` / `round.downward` |
| roundTowardZero | truncate | RTZ | `toward_zero` | `rmTowardZero` / `round.towardzero` |

Example (z3): 16777217 = 2^24 + 1 lies halfway between the f32 values
2^24 and 2^24 + 2. RNE gives 2^24 (even significand), RNA and RTP give
2^24 + 2. Overflow depends on the mode as well: f32 65536.0 converted to
f16 is +inf under RNE and 65504 (the largest finite f16) under RTZ (z3).

C and LLVM IR use RNE unless the program changes the mode at run time
(`fesetround`, which LLVM sees only through `strictfp` and the constrained
intrinsics with `round.dynamic`).

### 2.4 Correctly rounded

An operation is **correctly rounded** when its result is the exact real
result (computed with infinite precision) rounded once, by the rounding
mode, to the format. IEEE 754 requires it for add, sub, mul, div, fma,
sqrt and the conversions. Correctly rounded results are unique, so two
conforming implementations give bit-identical results on non-NaN outputs;
LLVM promises this for its core operations (`llvm/docs/LangRef.md:4442`
onward). It is what makes a reference implementation (APFloat) and a
reference theory (SMT-LIB FP) comparable bit for bit.

### 2.5 Why fma is not mul followed by add

`fma(a, b, c)` computes `a * b + c` exactly and rounds once. `mul` then
`add` rounds twice: the product is rounded to the format before the
addition. Example in f32 (z3): `x = 1 + 2^-12`, `c = -(1 + 2^-11)`. Then
`x * x = 1 + 2^-11 + 2^-24` exactly; rounded to f32 (RNE, a tie) it is
`1 + 2^-11`, so `add(mul(x, x), c)` is +0, while `fma(x, x, c)` is
`2^-24`. A program compiled with contraction may use either; LLVM's
`llvm.fmuladd` leaves the choice to the code generator (open item O9).
`sea.fp.fma` is always fused: it is not a choice.

### 2.6 What IEEE 754 leaves to the implementation

Some results are not fixed by IEEE 754 or by LLVM. These are the places
where engines (CPUs, accelerators, compilers, solvers) differ:

1. **NaN results**: their sign, payload and, for the result of a NaN
   input, which input's payload is kept. IEEE says the result "should be"
   one of the input NaNs, without saying which; x86 SSE returns the first
   operand's NaN, quieted, and a negative quiet NaN `0xFFC00000` (the
   "indefinite") for an invalid operation; RISC-V and Arm in default-NaN
   mode return the positive canonical NaN `0x7FC00000`. LLVM makes the
   sign and payload nondeterministic (`llvm/docs/LangRef.md`, "Behavior of
   Floating-Point NaN values"). APFloat keeps the first NaN operand's
   payload, quieted, and makes a positive quiet NaN with payload 0 for an
   invalid operation (`APFloat.cpp:2071` addOrSubtractSpecials, `:2216`
   multiplySpecials, `:1237` makeNaN). Moves are not operations: LLVM
   keeps a NaN's bits through load, store, phi and select.
2. **Signalling NaN inputs**: they raise the invalid flag and give a quiet
   NaN. Without flags only the quieting is visible.
3. **Subnormals**: many engines flush subnormal results to zero (FTZ) or
   read subnormal inputs as zero (DAZ). This is not IEEE conforming, but it
   is common (x86 MXCSR.FTZ / DAZ, Arm FPCR.FZ, most accelerators for bf16).
   LLVM models it with the `denormal_fpenv` attribute, output mode and input
   mode each `ieee`, `preservesign`, `positivezero` or `dynamic`
   (`llvm/docs/LangRef.md:2897`; MLIR `DenormalModeKind`,
   `mlir/include/mlir/Dialect/LLVMIR/LLVMEnums.td:814`).
4. **Tininess**: underflow is detected before or after rounding, the
   implementation's choice. Without flags it matters only together with FTZ
   (which results get flushed).
5. **Float to integer out of range or NaN**: IEEE signals invalid and
   leaves the value open. LLVM's `fptosi` / `fptoui` give poison
   (`llvm/docs/LangRef.md:13448`), C has undefined behaviour, x86
   `cvttss2si` returns `0x80000000`, Arm `fcvtzs` saturates (NaN to 0), and
   LLVM's `llvm.fptosi.sat` saturates (NaN to 0) by definition
   (`llvm/docs/LangRef.md:22250`). APFloat's `convertToInteger` saturates
   (NaN to 0) and returns `opInvalidOp` (`APFloat.cpp:3101`). SMT-LIB
   leaves `fp.to_sbv` / `fp.to_ubv` unspecified out of range: z3 picks a
   value per term (z3: `fp.to_sbv 8` of 1000.0 and of 2000.0 can differ).
6. **Exceptions and status flags**: inexact, underflow, overflow, divide by
   zero, invalid. IEEE requires flags; LLVM's default environment makes them
   unobservable (`llvm/docs/LangRef.md:4358`).
7. **Quiet bit polarity**: legacy MIPS uses the opposite polarity. LLVM
   does not support it either.
8. **Excess precision**: x87 computes in 80 bits and rounds later, which is
   double rounding. A front-end matter (C's `FLT_EVAL_METHOD`); not modelled.
9. **The path to bf16**: many engines have no bf16 arithmetic and compute
   bf16 through f32. For add, sub and mul this changes nothing: rounding
   the f32 result again to bf16 gives the directly rounded result under
   each of the five modes (z3). For fma it does not: `a = 0xEBC0`, `b = 0xB59B`,
   `c = 0x0C7F` give different bf16 results (z3). Integer to bf16 differs
   too: a direct conversion rounds once, a conversion through f32 rounds
   twice; `i = 2^30 + 2^22 + 1` under RNE gives `0x4E81` directly and
   `0x4E80` through f32 (z3). Which path a program takes is the engine's
   (and the compiler's) choice.

## 3. The design in short

- **Typed SSA, bits underneath.** Float values have the builtin types
  `f32`, `f16`, `bf16`. sea-run holds them as `APInt` bit patterns, the VC
  as bit-vectors of the format's width. FP-sort terms exist only inside an
  op's encoding: `to_fp` of the operand bits, the FP operation, and back to
  bits. Memory cells stay integers; `sea.bitcast` converts between `iN` and
  the float type of the same width at loads and stores.
- Ops: `sea.fp.add` / `sub` / `mul` / `fma`, `sea.fp.cmp` (the 16 predicates
  of `arith.cmpf`), `sea.fp.class` (one op with a class mask, the bits of
  `llvm.is.fpclass`), `sea.fp.convert` (format to format),
  `sea.fp.from_si` / `from_ui`, `sea.fp.to_si` / `to_ui` (with a unit
  attribute `saturating` for the sources that saturate by definition), and
  `sea.bitcast`. Every op that can round has a **required** rounding mode,
  spelled as arith spells it. Negation, absolute value and copysign are
  integer ops on the bits between two bitcasts.
- Constants are `sea.const` with a `FloatAttr` (`sea.const 1.5 : f32`);
  nondets, selects, block arguments and prints take float types.
- Engine-specific behaviour is the **FP environment**, a dictionary
  attribute `sea.fp_env`, required on a module with FP ops, with three
  keys, each with one supported value today: `nan = canonical`,
  `denormal = ieee`, `fp_to_int = saturate`. The tools print it
  (`fp.env:` line). Other values are refused (`fp.env-unsupported`) and
  listed as open items.
- All three over-define: every NaN result is the format's canonical quiet
  NaN; subnormals are IEEE; float to integer saturates (NaN to 0). Where an
  over-definition is narrower than LLVM, the VC counts the ops that rest on
  it in the assumption ledger (`assume.fp-nan-bits: vc ops=<n>`,
  `assume.fp-to-int-in-range: vc ops=<n>`), and sea-run warns when a run
  saturates an over-defined conversion (`interp.fp-to-int-saturated`).
  The discharge jobs come later (open items).
- sea-run computes with `llvm::APFloat`, then applies the environment
  (canonical NaN). Folders get their values from `evalPureOp` as today and
  fold neither a NaN result nor an invalid conversion.
- sea-vc encodes each arithmetic or conversion op as an SMT FP term over
  `to_fp` of its operand bits, and the result's bits as `ite(fp.isNaN r,
  <canonical bits>, fp.to_ieee_bv r)`: exact, since the environment fixes
  the NaN bits. `sea.fp.cmp` and `sea.fp.class` are bit-vector logic on the
  fields, so programs with only compares, classes, bitcasts, selects and
  sign-bit ops need no FP theory: they run on every backend. z3 first;
  Bitwuzla next, before other backend work (no `fp.to_ieee_bv`: a fresh
  bit-vector with `to_fp b = r` instead; bf16 refused); Yices, the arena
  backend and `--terms` refuse FP nodes (`vc.fp-solver`).
- Validation: `utils/check-semantics.py` gains the FP ops, z3 being the
  reference and host f32 arithmetic a third oracle; exhaustive over all
  2^16 inputs of the unary f16 / bf16 ops as a gate job.

## 4. Decision table

Columns: the options considered; the decision (the easy one that evolves,
Req8); how the hard cases are handled (refuse / abort / over-define /
assume); the reason; and the standard-dialect counterpart and where sea
differs.

| # | Decision | Options | Decision | Hard cases | Reason | Standard dialects |
| --- | --- | --- | --- | --- | --- | --- |
| D1 | Value types | (A) builtin `f32` / `f16` / `bf16` as sea value types; (B) FP ops over `iN` carriers with a format attribute, formats inferred later; (C) builtin float types admitted everywhere a bit-vector is | **A, typed SSA** | an op or pass not yet audited for float types refuses them with a kind (7.1) | the verifier distinguishes f16 from bf16, and analyses (a later FP range or rounding-error abstract interpretation) see the types without reconstruction. B gives up both: an f16 fed to a bf16 op is not caught, and an analysis must infer formats along def-use chains (a pass of its own, with ambiguous cases at bitcasts and memory). A costs a one-time audit of the places that assume `IntegerType` (7.1) and nothing at run time: values stay bits underneath (D18). arith-level MLIR FP optimizations stay unused: sea folds FP ops on constants only | arith uses float types, as sea now does; sea's ops differ in semantics (5.3) |
| D2 | Formats | f32, f16, bf16 only; also f64 and others | **f32, f16, bf16**, and **f64** since the numerics stage; anything else is a verifier error | refuse | Req1. f64 is cheap with APFloat and SMT FP (O1, done: a reference format for runs) | builtin `Float64Type`, `Float32Type`, `Float16Type`, `BFloat16Type` |
| D3 | Rounding mode attribute | required on every op that can round; optional with a default (arith); a rounding-mode operand (dynamic) | **required** attribute, arith spelling; also on conversions that are always exact (f16 or bf16 to f32, i8 to f32), where it is ignored | `round.dynamic` refuses (exporter) | Req2 asks for explicit modes; arith's default ("RNE for folding, target-defined at run time", `ArithBase.td:35`) is an implicit choice sea must not make. One syntax for every conversion keeps the exporter and the verifier simple. LLVM code without constrained intrinsics is RNE (`LangRef.md:4358`): the exporter writes `to_nearest_even` | arith `RoundingModeAttr` names and order (`ArithBase.td:176`); sea defines its own enum with the same spelling to avoid a dependency on the arith dialect |
| D4 | Binary ops | add, sub, mul; also div, rem, sqrt, min / max | **add, sub, mul, fma**; **div** and the min / max of D23 since the numerics stage | sqrt, rem: not offered (O2); `llvm.maxnum` / `minnum` (IEEE 754-2008) have no op | Req2; div is as easy as mul (APFloat `divide`, SMT `fp.div`) and was asked for with the runtime numerics | `arith.addf` / `subf` / `mulf` / `divf`, `math.fma` |
| D5 | fma | fused only; a parameter (fused or not) | **always fused** | none | fma is the single-rounding operation by definition (2.5). Whether a front end contracts `a*b+c` into an fma is the front end's choice (`llvm.fmuladd`, open O9), not an op parameter | `math.fma`, `llvm.fma` |
| D6 | Compare predicates | the 16 of `arith.cmpf`; a minimal set (oeq, olt, ole, uno) | **all 16** | none | free: APFloat's `compare` returns one of four outcomes (less, equal, greater, unordered), and each predicate is a set of outcomes, so one table serves the interpreter, the folders and the VC. A minimal set would make the exporter lower 12 predicates instead | `arith.cmpf` predicate names and order (`ArithBase.td:49`), LLVM `fcmp` |
| D7 | Classify | three ops (isnan, isinf, issubnormal); one op with a class mask | **one op `sea.fp.class` with a mask**, the 10 classes of `llvm.is.fpclass` | none | one op, one table, and every class test is bit-vector logic on the exponent and significand fields (no FP theory, exact in every solver). Covers Req3 and also `math.isfinite` / `isnormal` and `llvm.is.fpclass` 1:1 | `llvm.is.fpclass` bit order (`LangRef.md`, is.fpclass); `math.isnan` / `isinf` / `isfinite` / `isnormal` map to masks |
| D8 | FP to FP conversion | one op for every pair; arith's three (extf, truncf, convertf) | **one op `sea.fp.convert`**, rounding mode always required | none | the formats are three; one op with a required mode is the smallest surface. Widening (f16 or bf16 to f32) is exact and ignores the mode | `arith.extf` / `truncf` / `convertf` (`ArithOps.td:1483`, `:1623`, `:1658`) |
| D9 | Int to FP | signed and unsigned ops with a required mode | **`sea.fp.from_si` / `from_ui`**, mode required; the result is the one rounding of the integer to the target format | engine-specific path to bf16 (2.6 item 9): the exporter writes what the engine does (`from_si` to f32, then `convert` to bf16, for an engine that goes through f32) | integer to FP never fails (overflow gives inf or the largest finite, by the mode). A direct op is the IEEE definition; the two-step path is expressible with the ops already there | `arith.sitofp` / `uitofp` (no mode attribute; sea requires one), `llvm.experimental.constrained.sitofp` |
| D10 | FP to int, value out of range or NaN | refuse; abort; over-define (saturate, NaN to 0); over-define (x86 indefinite); assume in range and leave the value free | **over-define: saturate, NaN to 0** (`fp_to_int = saturate`); a unit attribute `saturating` marks a source that saturates by definition (`llvm.fptosi.sat`); without it (plain `fptosi`) sea-run warns `interp.fp-to-int-saturated` and the VC counts `assume.fp-to-int-in-range: vc ops=<n>` | over-define, counted as an assumption for plain conversions | APFloat's `convertToInteger` already saturates (NaN to 0, `APFloat.cpp:3101`); in SMT it is an `ite` around `fp.to_sbv` (section 7.3). A free value would need a fresh value per op in the VC; saturation is total and simpler. The values of both forms are identical; the attribute decides only the warning and the count | `arith.fptosi` / `fptoui` (poison out of range, the folder refuses `opInvalidOp`, `ArithOps.cpp:2403`), `llvm.fptosi.sat` (the same values as sea) |
| D11 | NaN results | over-define one canonical pattern per format; propagate payloads (x86, APFloat); nondeterministic (LLVM); refuse | **over-define: canonical** (`nan = canonical`): sign 0, quiet bit 1, payload 0; the VC counts the ops that can produce a NaN, `assume.fp-nan-bits: vc ops=<n>` | over-define, counted | easy in both engines: APFloat result, then replace any NaN by the pattern; in SMT, `ite(fp.isNaN r, pattern, fp.to_ieee_bv r)` is exact. It matches RISC-V and Arm default-NaN mode, not x86. Propagation is expressible over bits too, but per-engine rules (which operand, quieting, sNaN priority) are work for later (O3). LLVM's nondeterminism would need fresh values per op | arith / LLVM: nondeterministic sign and payload; sea picks LLVM's "preferred NaN" case, one of the outcomes LLVM allows |
| D12 | Signalling NaN inputs | quiet them; treat like quiet NaNs; refuse | **no distinction** in arithmetic (the result is canonical either way); `sea.fp.class` tells them apart | over-define | follows from D11 | LLVM: ops may treat sNaN as qNaN |
| D13 | Subnormals | IEEE; FTZ / DAZ values; assume none occur | **IEEE** (`denormal = ieee`); FTZ / DAZ refused | refuse now; assume later | IEEE subnormals are native in APFloat and SMT FP. FTZ needs a tininess choice and has no SMT primitive. A later value `denormal = assume-none` computes as IEEE and rests on "no subnormal input or tiny result" (`assume.fp-no-subnormal`), which makes a verdict hold for every denormal mode; sea-run checks it per op (O4) | LLVM `denormal_fpenv` (`ieee`, `preservesign`, `positivezero`, `dynamic`); sea reuses the names when it adds them |
| D14 | Exceptions, flags, traps | model flags; ignore | **ignored**: no flag state, no traps; ops are pure | over-define | Req8; LLVM's default environment hides them too | constrained intrinsics' `fpExceptionBehavior`: the exporter accepts `ignore` and refuses `strict` / `maytrap` (O8) |
| D15 | Fast-math flags | carry them as promises (like nsw); drop; refuse | **not on sea ops**; the exporter drops `contract`, `reassoc`, `arcp`, `afn` and refuses `nnan`, `ninf`, `nsz` | refuse | the first four license transformations the compiler already made; the last three make results poison or nondeterministic, a case for named promises later (O7) | arith / llvm `fastmath` |
| D16 | Where parameters live | module attribute; command line; per op | **module attribute `sea.fp_env`**, required on a module with FP ops, printed as `fp.env:`; no command-line flag until a key has a second value | refuse a missing environment, unknown keys and values | one source for the interpreter, the folders and the VC; required, so no tool fills in a value the program did not state; a flag that can only repeat the one value is a mechanism without a use | LLVM: function attributes (`denormal_fpenv`) and per-op metadata; sea keeps one environment per module |
| D17 | sea-run arithmetic | `llvm::APFloat`; host `float` with `fesetround`; Berkeley SoftFloat | **APFloat** | none | all five modes per operation without global state, bf16 and f16 natively, deterministic on every host (no x87, no host FTZ, no compiler folding under the wrong mode), exact fma and conversions, already linked. Host f32 arithmetic serves as a third oracle in tests (section 9) | arith's folders use APFloat |
| D18 | Representation underneath | (A) bits: `APInt` in sea-run, bit-vectors of the format's width in the VC, FP terms only inside an op; (B) FP-sort registers: float values are FP-sorted VC terms | **A, bits** | none | exact for moves: LLVM keeps NaN bits through load, store, phi and select, and so do bit-vectors; a nondet f32 that is a NaN keeps its payload through select, memory and bitcast. No solving cost against B (checked with z3 and Bitwuzla). It keeps the `nan` key open for values that propagate payloads (O3). The least VC work: joins, memory, models, split, Ackermann and replay are unchanged. B is rejected: it is exact only if every producer of a float value canonicalizes NaNs (a nondet, a load through a bitcast, a constant with a payload), a deviation from LLVM on moves; it closes the `nan` key to values that keep payloads; and it is extra work, a new sort for every join, memory cell and model value of float type, for no gain in solving time | the MLIR `smt` dialect has no FP (`mlir/include/mlir/Dialect/SMT/IR/` has Bool, Int, BitVector, Array only) |
| D19 | Solvers | z3; Bitwuzla; Yices; arena | **z3 first, Bitwuzla right after**, before other backend work; **Yices, the arena backend and `--terms` refuse FP nodes** (`vc.fp-solver`); Bitwuzla refuses bf16 | refuse | z3 has `fp.to_ieee_bv`, the shortest path to a working VC. Bitwuzla is the stronger FP solver (Bitwuzla 0.11.1 vs z3 5.5.0: f32 fma commutativity 0.00 s vs 12.8 s; f32 add monotone 85 s vs a z3 timeout). Bitwuzla 0.11.1 refuses `(_ FloatingPoint 8 8)` unless built with its `--fpexp` option, which warns of known issues: bf16 under Bitwuzla is refused, z3 handles it. Yices 2 has no FP theory; the arena backend has no FP rules. Compares and classes are bit-vector logic (D22), so they run everywhere | |
| D20 | Floats in memory | (A) integer cells, explicit `sea.bitcast` at loads and stores; (B) typed loads and stores of float type | **A, bitcast** | none | one new op, the identity in sea-run and in the VC. Memory types, cells, SeaM, sea-widen-memory, fat pointers and the memory passes stay as they are. B touches every consumer of a load or store's type | LLVM loads and stores float types directly; the exporter writes an integer load and a bitcast |
| D21 | Negation, absolute value, copysign | (A) integer ops between two bitcasts; (B) small `sea.fp.neg` / `abs` / `copysign` ops with bit semantics | **A, integer ops via bitcast** | none | no new op, no new semantics, folder or VC case: the integer ops exist. It is exactly LLVM's semantics (`fneg`, `fabs`, `copysign` change only the sign bit, NaNs included, `LangRef.md`, NaN section). An FP analysis that needs to see them as float ops gets B later (O15) | `arith.negf`, `math.absf`, `math.copysign`, LLVM `fneg`, `llvm.fabs`, `llvm.copysign` |
| D23 | min / max | IEEE 754-2008 maxNum / minNum (arith `maxnumf` / `minnumf`, LLVM `maxnum` / `minnum`); IEEE 754-2019 maximum / minimum (NaN propagates) and maximumNumber / minimumNumber (NaN loses); z3's `fp.max` / `fp.min` | **the four IEEE 754-2019 operations**, `sea.fp.maximum` / `minimum` / `maximumnum` / `minimumnum` (LLVM's intrinsic names); -0 below +0 in all four; no rounding mode (the result is an operand or the NaN); a NaN result is canonical | none | the 2019 operations are total orders on non-NaN values with -0 < +0, so the result is fixed; 2008's maxNum treats a signalling NaN differently from a quiet one, and SMT-LIB's `fp.max` / `fp.min` leave +0 against -0 open (z3 returns either). APFloat implements exactly these four (`llvm::maximum`, `minimum`, `maximumnum`, `minimumnum`, APFloat.h). The VC encodes them over bits (D22's reason: every solver) | LLVM `llvm.maximum` / `minimum` / `maximumnum` / `minimumnum`; arith `maximumf` / `minimumf` (2019 maximum / minimum); arith `maxnumf` / `minnumf` (2008) have no sea op |
| D24 | exp (and later transcendental functions) | not offered; host libm (`std::exp`); APFloat's `llvm::exp` (LLVM libc's correctly rounded `expf` / `exp`); a vendored CORE-MATH; MPFR | **`sea.fp.exp`, correctly rounded**, `to_nearest_even` only (other modes a verifier error, `fp.exp-rounding-mode`); sea-run and the folders through `llvm::exp`; f16 and bf16 through the f64 result rounded once more (exhaustively checked); **sea-vc refuses it** (`vc.fp-op-unsupported`) | other modes refuse; the VC refuses | correct rounding makes the value a definition, not an engine choice, so no `sea.fp_env` key: every correct implementation gives the same bits. The host libm is not correctly rounded (glibc's `exp` was one ulp off on 5 of 3,000 random doubles against two 60-digit references) and differs by host. `llvm::exp` is already linked (LLVMSupport compiles LLVM libc's header-only `shared/math` into APFloat at the pin; Apache-2.0 WITH LLVM-exception, nothing to vendor); it answers f32 and f64 under to nearest even only, hence the mode restriction. Through f32 instead of f64, two f16 inputs (`0x1F79`, `0x25CF`) would come out one ulp high. SMT-LIB has no exp; a verification use gets an abstraction of the fidelity its property needs, later | `math.exp` (no rounding mode, accuracy unspecified), `llvm.exp` (accuracy unspecified) |
| D22 | VC of compare and classify | FP terms (`fp.lt`, `fp.isNaN`, ...); bit-vector logic on the fields | **bit-vector logic** | none | proved equal to the FP-theory predicates with z3 for all three formats (7.3). Programs with only compares, classes, bitcasts, selects and sign-bit ops then run on Yices, the arena backend and under `--seam` with no FP node | |

## 5. Values and ops

### 5.1 Values

A value of type `f32`, `f16` or `bf16` holds the IEEE encoding of its
format. sea-run stores it as an `APInt` of the format's width, the VC as a
bit-vector of that width. Consequences:

- Memory: cells are integers (D20). A float store is `sea.bitcast` to
  `i32` and an integer store; a load is an integer load and a bitcast.
  Little-endian byte order as for integers.
- Bitcast: `sea.bitcast %x : f32 to i32` and back, between a float type and
  the integer type of the same width; the identity on the bits. Bitcasts
  between float types are a verifier error (f16 and bf16 have the same
  width: a reinterpretation goes through `i16`, visible in the IR).
- Constants: `sea.const 1.5 : f32`, a `FloatAttr`. A NaN with a payload is
  written in MLIR's hex form, `sea.const 0x7FC00001 : f32`, which keeps the
  bits.
- Nondet: `sea.nondet "nondet_float" [3] : f32` gives any f32, NaNs of
  every payload and both signalling and quiet included. A harness that
  wants a finite input assumes `sea.fp.class` of it. sea-run inputs and
  models give the bits (`3=0x7FC00000`).
- Select and block arguments take float types (moves keep the bits).
- Structs: float leaves are leaves of their width; `sea.struct.nondet`
  packs a float leaf as its bits, and `sea-scalarize-structs` makes the
  leaf the `sea.bitcast` of its extract (S3).
- seaimp variables of float type: a read before any set is a float nondet
  `sea.nondet "<name>" [<site>] : f32` (S3).
- `sea.func` / `sea.call` and `sea.lemma` / `sea.apply`: arguments,
  results and body values may be floats; their bodies may use the
  `sea.fp` ops (pure and total, so a call cannot fail). The `sea.box.all`
  and `sea.box.set` bodies may hold float values (S3).
- `fneg`, `fabs`, `copysign` (D21): `sea.bitcast` to the integer, then
  `sea.xor %b, 0x80000000`, `sea.and %b, 0x7FFFFFFF`, or an and / or pair,
  then `sea.bitcast` back.
- Prints: a float value prints as its bits in hex and its value as APFloat
  renders it (`1.5`, `-0`, `inf`, `nan`), so a counterexample shows both.

### 5.2 Ops

Operand and result types are the formats; the verifier checks them. `<rm>`
is one of `to_nearest_even`, `to_nearest_away`, `upward`, `downward`,
`toward_zero`.

```mlir
%s = sea.fp.add to_nearest_even %a, %b : f32
%d = sea.fp.sub toward_zero %a, %b : bf16
%p = sea.fp.mul upward %a, %b : f16
%q = sea.fp.div to_nearest_even %a, %b : f64
%m = sea.fp.maximum %a, %b : f32                       // IEEE 754-2019 maximum
%e = sea.fp.exp to_nearest_even %a : f32               // correctly rounded; sea-run only
%f = sea.fp.fma to_nearest_even %a, %b, %c : f32       // a * b + c, rounded once
%lt = sea.fp.cmp olt, %a, %b : f32                     // i1
%n = sea.fp.class %x [nan, inf] : f16                  // i1
%h = sea.fp.convert to_nearest_even %x : f32 to f16
%y = sea.fp.from_si to_nearest_even %i : i64 to f32
%z = sea.fp.from_ui downward %u : i8 to bf16
%k = sea.fp.to_si toward_zero %x : f32 to i32          // fptosi: over-defined
%q = sea.fp.to_si toward_zero %x saturating : f32 to i32  // fptosi.sat
%m = sea.fp.to_ui toward_zero %x : f16 to i64
%b = sea.bitcast %x : f32 to i32
```

Semantics. `F(v)` is the IEEE value of `v` in its format; `R(x)` is the
correctly rounded value of real or special `x` under the op's mode, with
every NaN replaced by the environment's pattern.

| op | value | notes |
| --- | --- | --- |
| `sea.fp.add` / `sub` / `mul` | `R(F(a) op F(b))` | IEEE specials: `inf - inf`, `0 * inf` give NaN; the sign of an exact zero sum depends on the mode (2.2) |
| `sea.fp.div` | `R(F(a) / F(b))` | `x / 0` is an infinity of the sign of the quotient, `0 / 0` and `inf / inf` NaN |
| `sea.fp.maximum` / `minimum` | the larger / smaller of `F(a)`, `F(b)`, -0 below +0; NaN if either is NaN | exact: an operand's bits or the canonical NaN (D23) |
| `sea.fp.maximumnum` / `minimumnum` | the same, but a NaN operand loses to a number; NaN if both are NaN | exact (D23) |
| `sea.fp.sqrt` | `R(sqrt F(a))` | `sqrt(+-0) = +-0`, a negative input or NaN gives NaN (FpMath.md) |
| `sea.fp.reciprocal` | `R(1 / F(a))` | the value of `div` of 1.0 (FpMath.md) |
| `sea.fp.log` | `R(ln F(a))`, `to_nearest_even` only | `log(+-0) = -inf`, a negative input gives NaN; sea-run only (FpMath.md) |
| `sea.fp.rsqrt` | `R(1 / sqrt F(a))`, `to_nearest_even` only | one rounding; `rsqrt(+-0) = +-inf`; sea-run only (FpMath.md) |
| `sea.fp.exp` | `R(e^F(a))`, `to_nearest_even` only | correctly rounded; `exp(+-0) = 1`, `exp(-inf) = +0`, `exp(+inf) = +inf`; not in the VC (D24) unless `sea-vc --fp-math=uf` (an uninterpreted function) |
| `sea.fp.fma` | `R(F(a) * F(b) + F(c))` | one rounding |
| `sea.fp.cmp p` | 1 if the outcome of comparing `F(a)` with `F(b)` (less, equal, greater, unordered) is in `p`'s set | +0 equals -0; any NaN gives unordered. `o*` predicates are false on unordered, `u*` true; `false` and `true` are constant |
| `sea.fp.class [c...]` | 1 if `a`'s class is one of the listed ones | a bit test, independent of the environment (also of a future DAZ, as `llvm.is.fpclass`) |
| `sea.fp.convert` | `R(F_src(a))` in the target format | NaN in, canonical NaN out; the mode is ignored when widening |
| `sea.fp.from_si` / `from_ui` | `R(a as a signed / unsigned integer)` | large integers round, possibly to inf; the mode is ignored when every integer of the source width is exact in the target |
| `sea.fp.to_si` / `to_ui` | `t = roundToIntegral(F(a), rm)`; NaN gives 0; `t` below the integer range gives its minimum, above gives its maximum; otherwise `t` | `fp_to_int = saturate`; `saturating` changes no value; without it sea-run warns `interp.fp-to-int-saturated` on NaN and saturation, and the VC counts the op in `assume.fp-to-int-in-range` |
| `sea.bitcast` | the same bits | integer of width w to and from the float type of width w |

Class names, with the bit of `llvm.is.fpclass`: `snan` (0), `qnan` (1),
`ninf` (2), `nnormal` (3), `nsubnormal` (4), `nzero` (5), `pzero` (6),
`psubnormal` (7), `pnormal` (8), `pinf` (9), and the unions `nan`, `inf`,
`normal`, `subnormal`, `zero`, `finite`. The attribute stores the 10-bit
mask; an empty mask is a verifier error.

Compare predicates and their outcome sets (L less, E equal, G greater, U
unordered): `false` {}, `oeq` {E}, `ogt` {G}, `oge` {G, E}, `olt` {L},
`ole` {L, E}, `one` {L, G}, `ord` {L, E, G}, `ueq` {U, E}, `ugt` {U, G},
`uge` {U, G, E}, `ult` {U, L}, `ule` {U, L, E}, `une` {U, L, G}, `uno` {U},
`true` {L, E, G, U}.

### 5.3 Mapping to the standard dialects and SMT-LIB

| sea | arith / math | LLVM | SMT-LIB (inside the VC) | APFloat |
| --- | --- | --- | --- | --- |
| `sea.fp.add rm` | `arith.addf` (optional `roundingmode`) | `fadd` (RNE); `constrained.fadd` | `fp.add` | `add(rhs, rm)` |
| `sea.fp.sub rm` | `arith.subf` | `fsub`; `constrained.fsub` | `fp.sub` | `subtract` |
| `sea.fp.mul rm` | `arith.mulf` | `fmul`; `constrained.fmul` | `fp.mul` | `multiply` |
| `sea.fp.div rm` | `arith.divf` | `fdiv`; `constrained.fdiv` | `fp.div` | `divide` |
| `sea.fp.maximum` / `minimum` | `arith.maximumf` / `minimumf` | `llvm.maximum` / `minimum` | bit-vector logic (D23) | `maximum` / `minimum` |
| `sea.fp.maximumnum` / `minimumnum` | none | `llvm.maximumnum` / `minimumnum` | bit-vector logic (D23) | `maximumnum` / `minimumnum` |
| `sea.fp.sqrt rm` | `math.sqrt` | `llvm.sqrt`; `constrained.sqrt` | `fp.sqrt` | none (exact integer square root, FpMath.md) |
| `sea.fp.reciprocal rm` | `arith.divf` of 1.0 | `fdiv` of 1.0 | `fp.div rm 1.0 x` | `divide` |
| `sea.fp.exp to_nearest_even` | `math.exp` | `llvm.exp` | none (refused, D24) | `llvm::exp` |
| `sea.fp.fma rm` | `math.fma` (optional `roundingmode`) | `llvm.fma`; `constrained.fma` | `fp.fma` | `fusedMultiplyAdd` |
| `sea.fp.cmp p` | `arith.cmpf p` | `fcmp p` | bit-vector logic on the fields (7.3) | `compare` |
| `sea.fp.class m` | `math.isnan` / `isinf` / `isfinite` / `isnormal` | `llvm.is.fpclass` | bit-vector tests on fields | `isNaN`, `isSignaling`, `isDenormal`, ... |
| `sea.fp.convert rm` | `arith.extf` / `truncf` / `convertf` | `fpext` / `fptrunc`; constrained forms | `(_ to_fp e p) rm x` | `convert(sem, rm, &loses)` |
| `sea.fp.from_si rm` | `arith.sitofp` | `sitofp`; `constrained.sitofp` | `(_ to_fp e p) rm bv` | `convertFromAPInt(v, true, rm)` |
| `sea.fp.from_ui rm` | `arith.uitofp` | `uitofp`; `constrained.uitofp` | `(_ to_fp_unsigned e p) rm bv` | `convertFromAPInt(v, false, rm)` |
| `sea.fp.to_si rm` | `arith.fptosi` (always RTZ) | `fptosi` (RTZ, poison out of range); `llvm.fptosi.sat` (`saturating`) | `ite` over `fp.isNaN`, `fp.roundToIntegral`, `(_ fp.to_sbv w)` (7.3) | `convertToInteger(.., true, rm, ..)` |
| `sea.fp.to_ui rm` | `arith.fptoui` | `fptoui`; `llvm.fptoui.sat` (`saturating`) | the same with `fp.to_ubv` | `convertToInteger(.., false, rm, ..)` |
| `sea.bitcast` | `arith.bitcast` | `bitcast` | none (identity on bits) | `bitcastToAPInt` |
| bitcast, `sea.xor` / `sea.and` / `sea.or`, bitcast | `arith.negf`, `math.absf`, `math.copysign` | `fneg`, `llvm.fabs`, `llvm.copysign` | `bvxor` / `bvand` / `bvor` | none |

Where sea differs from arith, and why:

- The rounding mode is required (D3), where arith makes it optional and
  leaves the default to the target.
- Ops are total and deterministic: no poison (fptosi saturates), and NaN
  results are one pattern (D10, D11). arith inherits LLVM's poison and
  nondeterministic NaNs.
- No fast-math flags (D15).
- One conversion op for every format pair (D8).
- Sign-bit operations are integer ops between bitcasts (D21).
- No folds beyond constants: arith's FP canonicalization are not used.

## 6. The FP environment

```mlir
module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  ...
}
```

| key | supported value | meaning | values refused today (open item) |
| --- | --- | --- | --- |
| `nan` | `canonical` | every NaN result of an FP op is sign 0, quiet bit 1, payload 0 (f64 `0x7FF8000000000000`, f32 `0x7FC00000`, f16 `0x7E00`, bf16 `0x7FC0`) | `x86` (first NaN operand quieted, invalid gives `0xFFC00000`), `propagate` (APFloat's rule) (O3) |
| `denormal` | `ieee` | subnormal inputs and results as IEEE 754 | `preservesign`, `positivezero` per direction as LLVM (O5); `assume-none` (O4) |
| `fp_to_int` | `saturate` | NaN gives 0, out of range gives the nearest bound | `x86` (`0x80...0` for every invalid case) (O6) |

Rules:

- `sea.fp_env` is required on a module with an op whose value can depend
  on a key of the environment. For one simple rule, that is every op of
  the `sea.fp` family (cmp and class included): the verifier of each such
  op reports `fp.env-missing` when its enclosing module has none. A module
  whose float values are only moved (`sea.const`, `sea.bitcast`,
  `sea.select`, block arguments) needs no environment. All three keys are
  required. A missing key is an error `fp.env-missing`; an attribute that
  is not a dictionary, or one on an op other than a module, is
  `fp.env-key`.
- The SeaHorn exporter always writes the attribute (with the supported
  values, or refuses the program when the engine needs another value).
- An unknown key is an error `fp.env-key`; a known key with an
  unsupported value is an error `fp.env-unsupported`, naming the open item.
- sea-link: the merged module keeps the main module's environment. A side
  file with a different environment, or with FP ops while the main module
  has none, is refused (`link.fp-env-mismatch`). Read strictly (S3): a
  side file states the main module's environment or none, and one with
  none has no FP op (an op with `FpEnvDependent`); a side file with an
  environment the main module lacks is refused even without FP ops.
- sea-run and sea-vc print `fp.env: nan=canonical denormal=ieee
  fp_to_int=saturate` once per run that executes or encodes an FP op
  (and the jsonl record), so every result says which environment it
  holds under.
- The interpreter, the folders (through `evalPureOp`) and the VC read the
  same attribute through one helper, `sea::fpEnvOf(Operation *)`. On an op
  with no enclosing module (detached during a rewrite) it returns none, and
  the folder does not fold.
- No command-line override yet (D16, O11).

## 7. Implementation notes

### 7.1 Dialect and typed SSA

- `include/sea/Dialect/Sea/SeaOps.td`: a `Sea_Float` type constraint
  (`F32`, `F16`, `BF16`) and `Sea_Value = AnyTypeOf<[Sea_BV, Sea_Float]>`
  for the ops that move values; a `Sea_RoundingModeAttr` enum with
  arith's names; a `Sea_FCmpPredicateAttr` with arith's 16 cases; the class
  mask as an `I32Attr` with a custom printer; the ops of 5.2, `Pure` with
  folders; `sea.fp.to_si` / `to_ui` with a `UnitAttr` `saturating`.
- Verifiers: operand and result types; conversions between distinct
  formats; bitcast between equal widths, one side an integer; non-empty
  class mask; the environment (section 6).
- The FP ops do not implement `InferIntRangeInterface`: range analyses
  see unknown values, which is sound.

Typed SSA work items, each with its tests:

1. Float constants. `sea.const` holds an `IntegerAttr` today, and two places
   assume it: `foldByEval` (`lib/Dialect/Sea/SeaOps.cpp:1220`) and the
   `ConstOp` case of `evalPureOp` (`lib/Dialect/Sea/Semantics.cpp:113`).
   Both gain a `FloatAttr` path (`bitcastToAPInt` in, `APFloat(sem, bits)`
   out), the dialect's constant materializer builds a `sea.const` from a
   `FloatAttr`, and `ConstOp::inferResultRanges` skips float results.
2. ODS type lists: `Sea_BV` appears 53 times in `SeaOps.td`. Only the ops
   that move values take `Sea_Value` (const, nondet, select, the struct
   leaf ops, print operands); arithmetic stays integer. Ops with
   `Variadic<AnyType>` operands admit floats already, without an audit
   (`SeaOps.td:104` br, `:119` cond_br, `:206` sea.loop state and `ins`,
   `:250` loop.next, `:269` loop.exit). Branches are moves and need
   nothing. `sea.loop` state and `ins`, `sea.func` / `sea.call`,
   `sea.lemma` and the `sea.box.*` bodies refused float-typed values in
   their verifiers until audited, with `<op>.float-value`. S3 lifted
   `struct.float-value`, `seaimp.float-value`, `func.float-value`,
   `lemma.float-value`, `box-all.float-value` and `box-set.float-value`
   (`sea.call`, `sea.return` and `sea.apply` take `Sea_Value`).
   `loop.float-value` stayed (lifted in the numerics stage), and
   sea-lift-loops left loops carrying floats as CFG (`lift.float-value`):
   the passes over `sea.loop` (sea-summarize-loops with the loop write
   rules, sea::loopWrites, sea-instantiate-assumes, sea-lift-loops) were
   not audited; sea-summarize-loops refused float values
   (`summarize.float-value`, item 8). All audited since, "As implemented
   (passes)". A loop body may hold float values
   that are not state: sea-inline-loops and the interpreter move them as
   any value.
3. Nondet of float type in sea-run (an `APInt` of the width), in inputs
   and in replay names (unchanged: names are per site).
4. Prints: the float rendering of 5.1 in sea-run and in replayed
   counterexamples (Print.md "later" item, done in S1).
5. Struct leaves and `sea-scalarize-structs`; `sea.struct.nondet` packs a
   float leaf as its bits.
6. seaimp: a float variable's read before any set lowers to a float
   nondet.
7. VC sort mapping: a float type maps to `bv(width)`.
8. Audit of `lib/Transforms`: `IntegerType` appears 86 times in 37 files.
   Each pass is audited for float-typed values or refuses them: an
   unaudited pass calls one helper at its start that reports
   `<pass>.float-value` on the first float-typed value, rather than
   asserting in a cast. The audit covers the VC lowering first (S3); the
   standalone passes stay refused until a use needs them (they were
   audited later, "As implemented (passes)": no pass refuses floats
   now, and the helper is gone).
   S3 outcome (the argument: floats are operands of moves and of the
   `sea.fp` ops only, never of a memory, pointer or integer op, by the
   ODS types; no pass casts a value of a move to `IntegerType`; the
   passes that clone or move values keep their types; the range analyses
   (sea-range-fold, `inferResultRanges`) see a float as unknown; the folds
   read `IntegerAttr` constants; the tests run float programs through
   every lowering configuration, `test/Transforms/float/`):

   | pass | outcome |
   | --- | --- |
   | sea-lower-seaimp, sea-verify-shadow, sea-apply-tracking, sea-lower-box-all, sea-merge-witnesses (floats are no witnesses), sea-normalize-bool, sea-expand-box-set, sea-scalarize-structs, sea-check-shadow-start, sea-lower-shadow, sea-drop-fresh-memhavoc, sea-guard-null-memhavoc, sea-lower-tracking, sea-lower-fat-pointers, sea-place-static, sea-check-align, sea-check-ptr-index, sea-widen-memory, sea-expand-mem-fill, sea-expand-small-memmove, sea-expand-memset, sea-assume-fold, sea-merge-asserts, sea-split-wide-access, sea-expand-intrinsics, sea-range-fold, sea-wrap-flags, sea-canonicalize, sea-prune-edges, sea-split-critical-edges, sea-refuse-loops, sea-refuse-calls (the VC lowering, `Passes.cpp`) | audited |
   | sea-inline-calls, sea-lower-lemmas, sea-link, sea-inline-loops, sea-lcssa, sea-unroll, sea-unroll-cut-query, sea-dump-loops, sea-stamp-block-ids, sea-erase-covers, sea-split-covers, sea-recover-asserts, sea-split-asserts, sea-split-assert-failures, sea-split-at-checks, sea-reach-target, sea-sink-assumes, sea-check-inb, sea-ptr-int-idiom, sea-print-strengthen, sea-print-weaken, sea-lower-ptr-index (the passes sea-vc runs around the lowering, and the GEP lowering) | audited |
   | sea-test-insert-prints (test pass) | audited; prints float values too |
   | sea-summarize-loops (with the loop write rules) | audited ("As implemented (passes)"): fresh float state, float arguments of the generated declarations |
   | sea-test-loop-writes (sea::loopWrites) | audited ("As implemented (passes)") |
   | sea-instantiate-assumes | audited ("As implemented (passes)"): float witness arguments |
   | sea-promote-allocas, sea-isolate-allocas, sea-erase-mem-ssa | audited ("As implemented (passes)"): floats reach memory only as integers |
   | sea-lift-loops | audited ("As implemented (passes)"): lifts loops carrying floats |

   The sea-vc jobs that move a program into a module of a part of its own
   (`--split-asserts`, `--check-inb`, the cut queries of `--unroll`) copy
   the module's `sea.fp_env` onto it (`sea::copyFpEnv`); before S3 a part's
   FP ops failed verification (`fp.env-missing`).
9. The dialect library (S1a): the folders, canonicalization patterns and
   `inferResultRanges` (`lib/Dialect/Sea/SeaIntRanges.cpp`) of
   `sea.select` and `sea.nondet` skip float results. `materializeConstant`
   (`SeaOps.cpp:1697`) is covered by item 1; the select folder is safe as
   it is (it folds only `IntegerAttr` arms, `dyn_cast_if_present`,
   `SeaOps.cpp:1674`).

### 7.2 sea-run (`lib/Dialect/Sea/Semantics.cpp`)

`evalPureOp` gains one case per op; values stay `APInt` in and out. One
helper, `evalFpOp(op, values)`, returns the bits and the APFloat status;
`evalPureOp` returns its bits, the interpreter and the folders also read
the status:

1. `APFloat x(sem, bits)` for each operand (`sem` from the type,
   `FloatType::getFloatSemantics`).
2. The APFloat operation with the op's mode
   (`add`, `subtract`, `multiply`, `fusedMultiplyAdd`, `compare`,
   `convert`, `convertFromAPInt`, `convertToInteger`).
3. The environment: a NaN result is replaced by the canonical pattern; a
   float-to-int status `opInvalidOp` is the saturated value APFloat
   already wrote, and the interpreter warns `interp.fp-to-int-saturated`
   unless the op is `saturating`.
4. `bitcastToAPInt()`.

Folders: `foldByEval` as today (constants only), with one rule more each
for arithmetic and conversions. An arithmetic op (add, sub, mul, fma,
convert) does not fold when its result is a NaN: a constant quiet NaN
plus 1 has status OK, yet a fold would replace the op by a constant,
which the VC no longer counts in `assume.fp-nan-bits` (and a later `nan`
value that propagates payloads would need the operand's payload). A
float-to-int conversion does not fold when the status is `opInvalidOp`
and the op is not `saturating`. The op stays, so sea-run still warns and
the VC still counts it, as sea refuses folds that break an nsw promise. No identity folders: `x + 0.0` is not `x`
(`-0 + +0` is `+0`), and `x * 1.0` is not `x` when `x` is a NaN with a
payload. An identity folder would need a z3 proof per environment (O12).

### 7.3 sea-vc

- Expr: a new `include/sea/Expr/ExprOpFp.hh`: the sort `FP_TY(e, p)`, the
  five rounding-mode constants, and `FP_FROM_BITS` (`to_fp` of a
  bit-vector), `FP_TO_BITS` (the bits of a non-NaN value), `FP_ADD`,
  `FP_SUB`, `FP_MUL`, `FP_FMA`, `FP_LEQ`, `FP_GEQ`, `FP_IS_NAN`,
  `FP_CONVERT`, `FP_FROM_SBV`, `FP_FROM_UBV`, `FP_TO_SBV`, `FP_TO_UBV`,
  `FP_RTI` (roundToIntegral), with their type-checker rules.
- `SeaOpSem::intOpTerm` (`lib/VC/OpSem.cpp:783`) gains a case per
  arithmetic and conversion op: the operands `FP_FROM_BITS(in(i))`, the FP
  term `r`, and the result `ite(FP_IS_NAN(r), canonical bits,
  FP_TO_BITS(r))`. Every SSA value stays a bit-vector, so joins, memory,
  split, Ackermann, prints and replay are unchanged. `sea.bitcast` is the
  identity.
- `sea.fp.cmp` over bits (width n, sign bit s, magnitude m = the low
  n - 1 bits zero-extended to n): `nan(x)` = exponent all ones and
  trailing significand non-zero; `key(x) = ite(s, -m, m)`;
  `U = nan(a) or nan(b)`, `E = not U and key(a) = key(b)`,
  `L = not U and key(a) <s key(b)`, `G = not U and key(b) <s key(a)`; the
  predicate is the disjunction of its outcome set, through `fromBool`.
  Proved with z3 5.5.0 for f32, f16 and bf16: `U` equals
  `fp.isNaN a or fp.isNaN b`, `E` equals `fp.eq`, `L` equals `fp.lt`, on all
  bit patterns (an `unsat` validity query per format).
- `sea.fp.class`: bit-vector logic on the extracted fields.
- `sea.fp.to_si` (width `w`): with `t = FP_RTI(rm, x)`,
  `lo = -2^(w-1)` and `hi = 2^(w-1)` as constants of the source format,
  `ite(fp.isNaN x, 0, ite(fp.geq t hi, MAX, ite(fp.leq t lo, MIN,
  fp.to_sbv(RTZ, t))))`. The bounds are powers of two, so each is exact or
  rounds to an infinity (f16 for `w >= 17`). The low test must be
  `fp.leq`: with `fp.lt`, `t = -inf` against `lo = -inf` is false and
  reaches `fp.to_sbv(-inf)`, which SMT-LIB leaves unspecified (f16 to i32:
  z3 gives 0 where APFloat gives MIN).
- `sea.fp.to_ui` (width `w`): with `t` as above and `hi = 2^w`,
  `ite(fp.isNaN x, 0, ite(fp.geq t hi, UMAX, ite(fp.leq t +0, 0,
  fp.to_ubv(RTZ, t))))`: every `t <= 0`, -0 and -inf included, gives 0;
  `t >= 2^w`, +inf included, gives the maximum; NaN gives 0.
- Both formulas are to be checked with z3 against APFloat at every
  (format, w, signedness) in the tests before coding (`CLAUDE.md`: derive
  semantics with z3).
- The ledger (`include/sea/Support/Assume.h`) gains two names, counts
  only: `fp-nan-bits` (`assume.fp-nan-bits: vc ops=<n>`, the VC's ops whose
  result can be a NaN: add, sub, mul, fma, convert) and
  `fp-to-int-in-range` (`assume.fp-to-int-in-range: vc ops=<n>`, the VC's
  `to_si` / `to_ui` without `saturating`); runs report `uses=<n>` (NaN
  results produced, conversions saturated). The discharge jobs are open
  (O6, O16). Both names are counted by runs (S2: every NaN result of
  add, sub, mul, fma and convert; every to_si / to_ui without
  `saturating` whose APFloat status is invalid: a NaN, an infinity, or
  `t` out of the range, `t <= -1` for to_ui), so the ledger marks their
  VC lines with its state word `vc` (`assume.fp-nan-bits: vc ops=<n>`),
  as it does for addr0-is-null, and lists them in the runs' corpus
  headers and `fuzz.assumptions:` line.
- Marshalling: `ExprToZ.def` maps the nodes to z3's FP API; `FP_TO_BITS`
  is `Z3_mk_fpa_to_ieee_bv`, always under the `ite` above (its NaN bits are
  unspecified, 2.2). The SMT-LIB dump marks `fp.to_ieee_bv` as a z3-only
  construct (`lib/Expr/Smt2Dialect.cpp:46`, the nonportable table).
- Bitwuzla (S5): no `fp.to_ieee_bv`; the backend replaces `FP_TO_BITS(r)`
  by a fresh bit-vector `b` and asserts `to_fp(b) = r` (sound: every FP
  value has an encoding, and `=` distinguishes +0 from -0, so `b` is unique
  for a non-NaN `r`; for a NaN `r` the `ite` does not read `b`). A program
  with a bf16 FP node is refused under Bitwuzla (`vc.fp-solver`,
  naming bf16 and `--fpexp`).
- Refusals in the first VC stage, checked before encoding: Yices, the arena
  backend and `--terms` with FP nodes (`vc.fp-solver`); `--seam` /
  `--simplify` with FP nodes (`vc.fp-rewrite`) until the rewriter is shown
  to treat them as opaque (O17; lifted there, "As implemented (O17)").
  Expr's bit-vector handling spans about 18
  files (the solver marshallers, the arena bridge, terms IO, the type
  checker, printers); the refusal keeps FP nodes out of all but the z3
  marshaller and the type checker. Programs whose float ops are only
  compares, classes, bitcasts, selects and sign-bit ops have no FP node and
  are not refused.
- `--z3-logic` with a logic without FP (QF_BV, QF_ABV) and FP nodes:
  `vc.fp-logic`.
- Replay: the model's bit-vector values go to the interpreter as today, and
  every computed value is compared. Since both sides produce the canonical
  NaN, the comparison is exact; a mismatch is a bug in APFloat, z3 or the
  encoding (exit 2).
- Scope ("small lemmas"): sea-vc promises nothing about solving time. FP
  terms bit-blast to large circuits (an f32 fma most of all). No job is
  refused for size; jobs that do not look at values (`--check-align`,
  `--reach`) work on programs with FP ops like any other. `--check-inb`
  needs `--seam`, which refused FP terms until O17 ("As implemented
  (O17)").
- An optimization, not in the first stages: `FP_FROM_BITS` of an op's
  result bits is the op's FP term `r` itself (the canonical NaN maps back to
  NaN), so chains of FP ops need no round trip through bits.

### As implemented (S4)

- The nodes are an operator family of their own, `FpOp`
  (`include/sea/Expr/ExprOpFp.hh`), with the type-checker rules and the
  builders of the encodings in `op::fp` (`fromBits`, `resultBits`,
  `binary`, `fma`, `convert`, `fromInt`, `toInt`, `cmpBits`, `classBits`).
  `FP_TY` and `FP_RM_TY` are the two sorts; the five rounding modes are
  nodes. `SeaOpSem::fpOpTerm` (`lib/VC/OpSem.cpp`), not `intOpTerm`, holds
  the cases; `exec` asks it after `intOpTerm`.
- The refusals run in sea-vc after the BMC-form check, on the first op
  that needs FP terms (`sea::encodesFpTerms`, `FpOps.h`): `vc.fp-solver`
  names the backend or `--terms`. Bitwuzla was refused too until S5 (its
  marshaller had no FP nodes); since S5 only its bf16 nodes are.
- `--z3-logic`'s grammar gains `FP` after `BV` (`QF_BVFP`, `QF_ABVFP`,
  `QF_FP`); `LogicGuard` checks FP nodes against it, so a logic without FP
  is refused before encoding (`vc.fp-logic`) and checked again per term.
- The SMT-LIB dump reads the query back through `ZToExpr`, which now
  takes FP and rounding-mode sorts, the rounding-mode numerals and the FP
  applications of the nodes above.
- sea-expr-eval reads FP lines (`fpbin`, `fpfma`, `fpconv`, `fpfromint`,
  `fptoint`, `fpcmp`, `fpclass`); a term with an FP node under another
  solver is an error. check-semantics.py runs the arithmetic and
  conversion cases there with z3 only, the compares and classes with every
  solver. The VC and APFloat take the compare's outcome set from the
  dialect (`sea::fcmpOutcomeSet`), one table; the script's `fpcmp` lines
  use its own table, `FP_CMP_OUTCOMES`, so that oracle is independent of
  it.
- `fp.env:` is printed by sea-vc as a stat line when the VC has an op of
  the `sea.fp` family (sea-run prints a record of its own kind).
- The to_si / to_ui formulas were checked before coding against APFloat:
  a real-valued z3 specification of saturation for f16 and bf16 at widths
  1 and 8 (every mode, signed and unsigned; wider widths time out there),
  and exhaustively, every f16 and bf16 bit pattern and every mode, z3's
  answer through sea-expr-eval against sea-run's, at the (format, width,
  signedness) of the tests and the edges: f16 to_si i1 / i8 / i32 / i64,
  f16 to_ui i8 / i16, bf16 to_si i8 / i32, bf16 to_ui i1 / i8 / i64; no
  mismatch. f32 is covered by check-semantics.py's random
  and edge cases at widths 1 to 65. `fp.lt` in the low test gives 0 for
  f16 -inf to i32, where APFloat gives MIN, as predicted above.
- Since S3, lemmas and macros take float arguments and values; their
  `sea.fp` ops are encoded like any other (`test/Transforms/float/
  func-lemma.mlir`: a lemma whose obligation fails only at +inf, one over
  positive normals proved, also with `--split-asserts`).
- `--check-inb` was not available with FP arithmetic or conversions until
  O17: it runs with `--seam`, so a part whose slice kept an FP term was
  refused, `vc.fp-rewrite` (or `vc.fp-solver` under the parts' default
  solver, Yices), the part's `result=error`, and the run's result was
  unknown. Parts without one ran, so programs whose float ops are only
  compares, classes and bitcasts (or whose FP ops do not reach an access)
  were checked as before (`test/VC/fp-env-jobs.mlir`). Since O17 such parts
  run ("As implemented (O17)").
- Model read-back: when a model leaves the inputs of an FP op free, z3's
  evaluation of its term without completion is partial and holds FP forms
  that `ZToExpr` does not read back (the fp numerals of a float constant
  or of the to_si / to_ui bounds, ...). `ZModel::eval`
  (`include/sea/Expr/Smt/Z3.hh`) then returns the term unevaluated
  (`z3HasFpTerm`): replay and `--reach` count it as a don't-care, as any
  value the model leaves free; with completion it returns no value. For
  the FP ops the VC encodes, a ground FP term evaluates to a numeral
  inside the bit-vector or Boolean around it (z3 leaves, for example,
  `fp.min` / `fp.max` of +0 and -0 unevaluated; the encoding does not use
  them), so a value the model fixes is still read back and compared
  (`test/VC/fp/free-replay.mlir`, `nan-replay.mlir`: `dontcare=0`). z3 simplification (`--mem=lambda`'s
  per-write simplifier, the default `--lambda-simplify=z3`, and
  `--lambda-final-simplify`) keeps a term whose simplified form has an FP
  subterm as it was; the per-write ones are counted,
  `lambda.simplify.fp-kept` (distinct terms; `--stats`). A memory that
  holds a float result has an FP subterm in every later version, so its
  later writes go unsimplified: exact, possibly slower.

### As implemented (S5)

- `marshal_bitwuzla` (`lib/Expr/MarshalBitwuzla.cpp`) maps the `FpOp`
  nodes to Bitwuzla's FP kinds as `ExprToZ.def` does to z3's: the sorts
  `FP_TY` / `FP_RM_TY`, the rounding-mode values, `to_fp` from bits
  (`FP_TO_FP_FROM_BV`), from a float (`FP_TO_FP_FROM_FP`), from signed and
  unsigned bit-vectors, `fp.to_sbv` / `fp.to_ubv`, `fp.roundToIntegral`,
  add / sub / mul / fma, `fp.leq` / `fp.geq` / `fp.isNaN`. The sort
  arguments of the nodes are indices there, not terms.
- `FP_TO_BITS(r)` is a fresh bit-vector constant `fp.bits!<n>` with the
  side constraint `to_fp(b) = r` (`bz_fp_bits`, `MarshalBitwuzla.hh`).
  The constraint is a definition: for every value of the other symbols
  some `b` satisfies it (the argument of 7.3), so it may be asserted in any
  context without changing an answer about them. Where it is attached:
  the solver (`bitwuzla_solver_impl`) keeps every constraint the
  marshaller made, with the push level it is asserted at, and before each
  check (`check`, `check_with_assumptions`, and after each `add`) asserts
  every one that is not asserted in the current context. A `pop` returns
  the constraints of the popped frame to not asserted, `reset` all of them;
  the terms stay in the cache, so a later formula that reuses one gets its
  constraint again at the next check. So every check sees the constraint
  of every `b` its formulas and assumptions read, whatever context first
  encoded the term. The VC's own contexts (split parts, Ackermann
  relaxation, `--reach` queries, lemma obligations, which are branches of
  the one program) are Expr terms given to that solver, so they need
  nothing of their own; jobs that run parts as processes of their own
  (`--split-asserts`, `--check-inb`) build their own solver. Constraints
  are asserted, not assumed: an unsat core stays a subset of the
  assumptions (`test/Tools/solver-factory.test`, "bitwuzla fp": in a
  frame, after the pop of the frame that first asserted it, after reset,
  under assumptions).
- The `--smt2` dump under `--solver=bitwuzla` is Bitwuzla's print of the
  asserted formulas: the fresh constants are declared and their
  constraints asserted, so the file is self-contained (z3 and the
  Bitwuzla binary read it; no `fp.to_ieee_bv`).
- Model read-back: an `FP_TO_BITS` whose constraint is asserted in the
  checked context (`bitwuzla_solver_impl::fp_bits_node_asserted`) reads its
  fresh bits from the model. One whose constraint the check never saw (an
  op the query does not contain: an unused result, a dead application's
  argument, a term `--simplify` rewrote in the query; or a popped frame) is
  completed: its bits are those of its operand's model value
  (`bitwuzla_model_impl::complete`, memoized per model), as z3 completes
  its model. This is a model extension: the fresh bits occur in no checked
  formula, and the chosen bits satisfy the constraint `to_fp(b) = r` they
  would have had, so the extended model satisfies the query and every
  constraint. The bits are unique unless `r` is a NaN; then they are
  Bitwuzla's NaN, which satisfies the constraint like any NaN encoding,
  and the VC reads them only under the canonical-NaN ite of every float
  result (`op::fp::resultBits`), which takes the canonical NaN instead. So
  replay and `--reach` compare every such value (`dontcare=0` in
  `test/VC/fp/free-replay.mlir` and `test/VC/fp/uf-unused-app.mlir`); until
  2026-12 they were don't-cares, which hid values from the comparison and
  made an application at such an argument a false mismatch (exit 2). A
  term of FP or rounding-mode sort is never read back (a don't-care, as
  z3's).
- bf16 (`(_ FloatingPoint 8 8)`): Bitwuzla 0.11.1 refuses it unless built
  with `--fpexp` (checked: `mk_fp_sort(8, 8)` throws, naming the option).
  sea-vc refuses a program with an op encoded with FP terms whose operand
  or result is bf16 under `--solver=bitwuzla` (`vc.fp-solver`, naming bf16
  and `--fpexp`); compares, classes and bitcasts of bf16 run. The
  marshaller refuses every format outside Float16 / 32 / 64 / 128 too
  (`bitwuzla.encode`), which is what sea-expr-eval reports for a bf16 line.
- check-semantics.py `--sea-expr-eval --bitwuzla` solves the arithmetic
  and conversion lines with Bitwuzla when none of their formats is bf16;
  the references are unchanged (z3's simplification, the design's
  formulas, the host). check-sea runs the sampled FP cases (`--fp-sample 16`, 32 in the
  Bitwuzla test) and Bitwuzla solves every sampled line; the gate
  (`just fp-exhaustive`)
  runs every case and gives Bitwuzla every 8th FP line
  (`--bitwuzla-fp-stride 8`).
- Deviation: nothing in this stage measures Bitwuzla against z3 on the
  VC's FP lemmas (D19 cites two queries); the `ite` of `resultBits` and
  the fresh bits are what each check bit-blasts, one `to_fp` per result
  more than z3's `fp.to_ieee_bv`. Not measured.

### As implemented (O17)

Goal: `--seam`, `--simplify` and so `--check-inb` on programs with FP
arithmetic and conversions, with the fewest mechanisms (FP is an
experiment for a custom front-end; nothing new is built for it).

- The rewriter keeps FP nodes opaque; `vc.fp-rewrite` is gone. The
  argument, by reading the code (`SeaMRewriteConfig`,
  `include/sea/Expr/SeaMRules.hh`, and the `BvRules.hh` rules it calls):
  1. Dispatch is by operator, a fixed list of bit-vector, Boolean, array,
     memory-term and pointer operators; an operator without rules is final
     (`RW_DONE`). No rule, analysis or config of the rewriter names an
     `FpOp` node (none of `SeaMRules.hh`, `BvRules.hh`, `ExprRewriter.hh`,
     `MemOps.hh`, `StoreMap.hh`, `LinearForms.hh`, `BvRange.hh`,
     `LowBits.hh` mentions the family), so no rule fires at an FP node.
  2. The traversal rewrites every kid of a non-leaf node, so the operands
     of `FP_FROM_BITS` and `FP_FROM_SBV` / `FP_FROM_UBV` (bit-vector terms)
     are rewritten by the bit-vector rules, each an identity; replacing a
     kid by an equal term under an FP operator is sound (congruence). The
     sort arguments (`FP_TY` over two `UINT` leaves) and the rounding modes
     (nullary, leaves) are never changed.
  3. Above an FP node, a term with an FP node on top (`FP_TO_BITS`,
     `FP_TO_SBV`, `FP_TO_UBV`, `FP_LEQ`, `FP_GEQ`, `FP_IS_NAN`) is an atom
     of its sort: the analyses read terms by a list of operators and take
     every other term as an atom (BvRanges: the full range at its width;
     LowBits: an extract; LinearForms / DiffDecider: an atom; ARM: an
     absolute term; widths come from the type checker, which knows the FP
     nodes). The rules are identities of the bit-vector and Boolean
     operators over arbitrary atoms (the BvRules unit test checks each
     rule with no assumption, over free variables), so they hold whatever
     the atom's value: no rule depends on what is inside an FP node, and
     none sees through `FP_TO_BITS` / `FP_FROM_BITS` (`to_ieee_bv(to_fp a)`
     is not `a` for a NaN `a`).
  4. Hash-consing: FP nodes are built by `mk` like any node, so equal
     terms are one node, and two terms that differ in a rounding mode or
     an operand are two.
  The `ite` of `resultBits` may be rewritten like any `ite` (pushed into an
  extract or a compare), so a rewritten query can read `FP_TO_BITS r`
  where the original read it only under `not FP_IS_NAN r`; both are equal
  for every value of the atom, so the answer is the same. Bitwuzla's fresh
  bits (S5) are such an atom, with a side constraint that every value of
  the other symbols satisfies.
- Tests that would catch a rule through an FP node: `sea-bv-rules-test`
  (`test/Expr/bv-rules.test`), group `fp` (an FP sum, an fma and a to_si
  term come back unchanged; a kid under `FP_FROM_BITS` is rewritten;
  `to_ieee_bv(to_fp a) = a` is not decided, and z3 shows it is not valid;
  the bytes of an `FP_TO_BITS` atom reassemble to it; hash-consing) and
  `random-fp` (the seeded random terms of the BvRules test with FP atoms
  in place of variables, over an 8-bit format, e = p = 4: x the result
  bits of an FP sum, z a saturating to_si, p an `FP_LEQ`; every result
  checked equal to its input with z3, a normal form, well typed). A rule added for `FP_TO_BITS(FP_FROM_BITS
  x) -> x` makes the `fp` group fail (checked). `test/VC/fp/rewrite.mlir`:
  answers that depend on IEEE semantics under `--seam` / `--simplify`
  (x + +0 is not x: sat; an i16 through f16 and back: sat; x + -0 is x
  for every non-NaN x: unsat; the bits of x + y stored and read back are
  those of y + x through SeaM's memory rules: unsat), with replay of every
  sat; Bitwuzla on two of them.
- Where FP terms reach a query. The main query has no slice: the refusal
  looked at every op of the lowered program, and the lowering only erases
  unused ops (canonicalize). An FP op whose value feeds only a strong print
  (which the VC does not encode) or an assume was refused before; both run
  now. A `--check-inb` part is the cone of its check (sea-split-asserts),
  which keeps the assumes on the path (checked) and the path conditions:
  an FP op is in a part when it feeds the checked address
  (`test/VC/fp-env-jobs.mlir`, @r) or an assume or branch on the path to
  the access, and out of it when its value only reaches other accesses or
  the dropped asserts (@q). A finer slice (dropping assumes over symbols
  the check does not read, sound when such an assume is satisfiable) is
  not built.
- `--check-inb`: a part whose program (after its optimize) has an op
  encoded with FP terms (`sea::encodesFpTerms`) runs with z3 when the
  parts' solver is Yices by default: the part's command line ends with
  `--solver=z3` (and `--ro-arrays=uf`, as z3 parts get by default), the
  `check-inb.solver:` line counts such parts (`fp-parts=<n>
  fp-solver=z3 fp-ro-arrays=<mode>`), and each such part's line ends with
  ` solver=z3`.
  Rejected: refusing such parts (the goal is that the job works), and
  switching the whole job to z3 when one part has an FP term (it changes
  the solver of the parts that have none). A solver the command line
  names, Yices included, is kept; Yices then refuses the part
  (`vc.fp-solver`, `result=error`, the run unknown), visibly. z3 chosen for
  a z3-only option and a build without Yices need nothing. A part that
  had an FP op before its own lowering and loses it there still runs with
  z3 (the test is on the written part): exact, possibly slower.
  `--split-asserts` parts use the command line's solver (z3 by default):
  unchanged.
- Unchanged: Yices, `--solver=arena` and `--terms` refuse FP terms
  (`vc.fp-solver`): the arena's term format and rules are bit-vector only,
  and making them opaque there is work without a use. The hidden
  measurement `--x-arena-compare` runs on the query as before (it decides
  no answer).
- Not measured: the time of `--seam` / `--simplify` on FP programs (no
  corpus); the rewriter's work on an FP node is one visit.

### As implemented (numerics)

Goal: programs that compute with floats run in sea-run, as a reference
implementation written in sea instead of a host language; sea-vc keeps
what is easy and refuses the rest visibly.

- `sea.loop` state, inputs and results take floats (and structs with
  float leaves); `loop.float-value` is gone. They are moves: the
  interpreter binds them as any value, and sea-inline-loops makes them
  block arguments of the head and of the exits, so `sea-vc --lower
  --unroll` encodes a float loop like an integer one
  (`test/Transforms/float/loop-state.mlir`: sea-run before and after
  sea-inline-loops, an unrolled lemma proved, a false one with replay).
  Unchanged then: sea-summarize-loops (with the loop write rules) and
  sea-instantiate-assumes refused a program with a float value
  (`summarize.float-value`, `instances.float-value`), and sea-lift-loops
  left a CFG loop carrying one as CFG (`lift.float-value`); lifted since,
  "As implemented (passes)". The
  oracle `sea-inline-loops-test --float=f32|f64` draws programs whose
  loops also carry a float accumulator and a float `ins` (sea.fp ops under
  random rounding modes, NaN / infinity / subnormal inputs, the value
  flowing into the integer state, asserts, assumes, prints and exits):
  sea-run on the `sea.loop` form, on sea-inline-loops' CFG form and on its
  unrolled form agree by bits (test/README.md; the larger run is a gate,
  docs/agents/gates.md, "Floating point").
- f64 (IEEE binary64, `(11, 53)`, canonical NaN `0x7FF8000000000000`) is
  a float type wherever f32 is: moves, bitcast to and from `i64`, every
  `sea.fp` op and conversion (to and from the other three formats), struct
  leaves, function and lemma values. sea-run and the folders compute it
  with APFloat (IEEEdouble); sea-vc encodes it with z3's and Bitwuzla's
  Float64 (native in Bitwuzla 0.11.1, no `--fpexp`), so only bf16 stays
  refused under Bitwuzla. `sea.fp_env` and its keys are unchanged.
  check-semantics.py adds f64 cases after the others, drawn from a
  generator of their own (the cases of the other formats are unchanged):
  a sample of the edge pairs per mode for the arithmetic, every compare
  predicate and class, the conversions to and from the other formats and
  integers, against z3, the VC's encoding (z3 and Bitwuzla) and the
  host's double (arithmetic, fma, compares and conversions under to
  nearest even). The gate job adds four larger f64 batches (every edge
  pair) and the compare and class proofs for f64; f64 has no exhaustive
  check.
- `sea.fp.div` (D4): `R(F(a) / F(b))`, one rounding by the required mode,
  as add / sub / mul: APFloat `divide` in sea-run and the folders, an
  `FP_DIV` node in the VC (z3 `fp.div`, Bitwuzla `FP_DIV`), counted in
  `assume.fp-nan-bits`. The host oracle of check-semantics.py checks f32
  division as a double quotient rounded once to f32 (exact: 53 >= 2 * 24
  + 2 holds for division too) and f64 division directly.
- `sea.fp.maximum` / `minimum` / `maximumnum` / `minimumnum` (D23):
  APFloat's functions of those names in sea-run and the folders (read at
  the pin: `maximum` / `minimum` return a quiet NaN for any NaN operand,
  `maximumnum` / `minimumnum` the other operand when one is a NaN, quiet
  or signalling, and a NaN for two; all four order -0 below +0); the NaN
  is then the canonical one. The VC encodes them over bits, no FP node
  (`op::fp::minMaxBits`): two non-NaN operands are ordered by the
  totalOrder key (the bits as unsigned, the sign bit flipped for a
  positive value, every bit flipped for a negative one), and the result
  is an operand's bits; so they run on every solver (Yices included) and
  under `--seam`. Each counts in `assume.fp-nan-bits` (LLVM leaves the NaN
  of `llvm.maximum` open). check-semantics.py checks them against a
  definition over `fp.lt` / `fp.isZero` / `fp.isNegative` / `fp.isNaN`
  (not z3's `fp.max`, which leaves +0 against -0 open), on every format,
  with a generator of their own; the gate job proves the encoding equal to
  that definition for all operands, per format (`proof: <format> minmax
  unsat`).
- `sea.fp.exp` (D24): correctly rounded to nearest even, the mode required
  and checked by the verifier (`fp.exp-rounding-mode` for the other four).
  sea-run and the folders call `llvm::exp` (APFloat.h): at the pin it
  evaluates LLVM libc's `shared::expf` / `shared::exp` (correctly rounded
  by design: a fast pass and an accurate pass; LLVM libc tests `expf`
  exhaustively and `exp` on random inputs against MPFR) for f32 and f64,
  and has no value for other formats or modes. f16 and bf16 go through
  f64: the input is exact in f64, the f64 result is rounded once more.
  The implementation is named here only: correct rounding is a definition,
  so `sea.fp_env` has no key for it. By default sea-vc refuses a program
  whose lowered form keeps an exp (`vc.fp-op-unsupported`, whatever the
  solver; a constant exp folds away first), and OpSem refuses one as a
  backstop. `sea-vc --fp-math=uf` encodes it as an uninterpreted function
  of the argument's bits instead: an unsat holds for every function that
  agrees with the reference at the constant arguments the lowering folds
  (the folders, ops without ulp), so for exp; a sat is confirmed by run
  B (the values the ops' declarations allow, FpMath.md 7.3) or reported
  unconfirmed (status 10; docs/design/UninterpretedFunctions.md).
  Validation: check-semantics.py's reference is Python's `decimal` exp at
  60 digits rounded once to the format (an error if the value is within
  1e-40 ulp of a midpoint; never seen), on edge values, the inputs around
  the overflow and underflow thresholds and around 0, and random values,
  every format (sea-run and the folders). The gate job (`--exhaustive-fp`)
  checks every f16 and bf16 input and 2^16 inputs of f32 and of f64
  against the decimal reference and against mpmath at 256 bits (needs
  mpmath): every f16 and bf16 result is correctly rounded (0 mismatches),
  as are the samples. Computing f16 through a correctly rounded f32 exp
  instead would be one ulp high for `0x1F79` and `0x25CF` (both in the
  default cases and `test/Interp/float/exp.mlir`); through f64 no f16 or
  bf16 input is affected.

### As implemented (passes)

Goal: floats are scalars in the passes outside the VC lowering too, so a
float program goes through the same workflows as an integer one. The S3
argument (7.1 item 8) carries over: a float is an operand of moves and of
the `sea.fp` ops only, never of a memory, pointer or integer op (ODS
types), and reaches memory only as the integer of a `sea.bitcast`. Each
pass below was audited for its `IntegerType` assumptions; the blanket
`<pass>.float-value` refusal is gone from it.

- sea-summarize-loops: a float state component, and a float value of an
  exit with Post, gets a fresh float `sea.nondet` at `[*]`, as an integer
  does (`summarize.state-type` now refuses pointers and structs only); the
  summary regions read floats with `sea.fp` ops (the `sea.func` body rule,
  10.1); the replay prints show float values in the `loop.<head>.*`
  scopes. `generate=inv|inv-post` passes the float components to the
  declarations with the integers, in order (`sea.func` takes floats, S3);
  only memories, pointers, addresses and structs are `omitted`. The D8
  test of pointer pieces reads a store of an address or pointer value
  (exact: `sea.store` takes an integer, address or pointer, ODS). The
  loop write rules' declarations (`fp.lo` / `fp.len`, `effect.value` /
  `count` / `mask` / `gap`, `rank`, `tile.*`, `trips`) take the float
  state, inputs and exit values the same way (`isDeclArgType`,
  `lib/Transforms/PassUtils.h`); a written value is still an integer
  store or a memset. Tests: `test/Transforms/float/summarize.mlir`
  (proofs with z3 and Bitwuzla on f32 and f64, a step, a body and a Post
  counterexample replayed with the fresh float state),
  `summarize-generate.test`, `loop-rules.test` (an effect over a loop that
  stores a float's bits and carries a float accumulator); the oracle
  `sea-summarize-loops-test --float=f32|f64` (test/README.md).
- sea-lift-loops: a CFG loop carrying floats (a float head argument, a
  struct with a float leaf, float values in the body) is lifted like an
  integer one; the pass moves values with their types (state = head
  arguments, `ins` = values from outside, constants rematerialized, float
  ones included). The per-loop warning `lift.float-value` is gone. Tests:
  `test/Transforms/float/lift-loops.mlir` (sea-run on the CFG loop, the
  sea.loop and the sea.loop inlined back), the oracle
  `sea-lift-loops-test --float=f32|f64` (a float variable updated by a
  random sea.fp op in every block).
- sea::loopWrites (the loop write rules' analysis) and its test pass
  sea-test-loop-writes: the analysis follows memory chains and the
  sources of offsets and lengths, whatever their types (a float reaches
  an offset only through a conversion such as `sea.fp.to_si`); the test
  pass prints a float constant in a term as its attribute
  (`2.000000e+00 : f32`). The refusal `loop-writes.float-value` is gone.
  Test: `test/Transforms/float/loop-writes.mlir`.
- sea-promote-allocas, sea-isolate-allocas, sea-erase-mem-ssa: they
  rewrite loads, stores and allocations of memory chains, whose values
  are integers, addresses or pointers (ODS); a float reaches a cell only
  as the integer of a `sea.bitcast`, so a promoted slot is an integer
  variable and the float ops around it stay as they are. The refusals
  `promote.float-value`, `isolate.float-value` and
  `erase-mem-ssa.float-value` are gone, and with them the helper
  `refuseFloatValues` (no pass refuses floats now). Tests:
  `test/Transforms/float/memory-passes.mlir` (each pass's output proved
  and refuted as its input, a struct with a float leaf alongside); the
  oracle `sea-promote-allocas-test --float` (and `--isolate --float`):
  stores of a float's bits into scalar slots and loads printed as floats.
- sea-instantiate-assumes: the instances read memory, which holds
  integers (a body may read an entry as a float through `sea.bitcast`);
  the values the claim uses besides the entry may be floats, and the
  witness function takes them with the integers, in order of first use
  (`witness-unsupported` now means a pointer or address operand). The
  refusal `instances.float-value` is gone. Test:
  `test/Transforms/float/instantiate-assumes.mlir` (a float bound on
  entries read as floats: proved with z3 and Bitwuzla, a weaker claim
  replayed, both labelled complete with a float witness argument).

## 8. Every hard case

The IEEE choices (2.6) and the LLVM poison cases the ops meet, and what
this design does with each.

| case | treatment | kind |
| --- | --- | --- |
| NaN result sign and payload | canonical pattern (`nan = canonical`), counted `assume.fp-nan-bits` | over-define |
| which input NaN propagates | none propagates (canonical) | over-define |
| sNaN input | same as qNaN in arithmetic; `sea.fp.class` sees it | over-define |
| NaN through load, store, select, block argument, bitcast | bits kept | exact |
| invalid operation (`inf - inf`, `0 * inf`, `fma(0, inf, c)`) | canonical NaN; no flag; no constant fold | over-define |
| subnormal inputs and results | IEEE (`denormal = ieee`) | exact |
| FTZ / DAZ engines | `fp.env-unsupported`; later `assume-none` with `assume.fp-no-subnormal` (O4) | refuse, then assume |
| tininess before / after rounding | not observable without flags and FTZ | none |
| float to int: NaN, inf, out of range, plain `fptosi` / `fptoui` (LLVM poison, C UB) | saturate, NaN to 0; sea-run warns `interp.fp-to-int-saturated`; counted `assume.fp-to-int-in-range`; no constant fold | over-define, counted |
| float to int, `llvm.fptosi.sat` / `fptoui.sat` | `saturating`: the same values, no warning, not counted | exact |
| float to int under a non-RTZ mode | rounds by the op's mode, then the same range rule | exact |
| integer to bf16, direct or through f32 | the exporter writes the engine's path: `from_si` / `from_ui` to bf16 (one rounding) or to f32 then `convert` (two) | exact per engine |
| bf16 add, sub, mul computed through f32 | equal to the direct ops under all five modes (2.6 item 9) | exact |
| bf16 fma computed through f32 | differs from the direct op; the exporter writes f32 `fma` and `convert` when the engine does | exact per engine |
| `uitofp nneg` violated (LLVM poison) | the exporter drops `nneg` (sea reads the operand as unsigned) | over-define |
| fast-math `nnan`, `ninf` (poison) | exporter refuses (O7) | refuse |
| fast-math `nsz` (nondeterministic zero sign) | exporter refuses (O7) | refuse |
| `contract`, `reassoc`, `arcp`, `afn` | exporter drops: the compiler already applied them | exact on the IR |
| `llvm.fmuladd` (fused or not) | exporter refuses until O9 decides | refuse |
| `round.dynamic`, `fesetround` | exporter refuses | refuse |
| exception behaviour `strict` / `maytrap`, `fetestexcept` | exporter refuses (O8) | refuse |
| status flags, traps | not modelled | over-define |
| quiet-bit polarity (legacy MIPS) | IEEE 754-2008 polarity only | over-define |
| x87 excess precision | not modelled; front end | out of scope |
| f80, f128, fp8 formats | verifier error | refuse |
| min / max written as a compare and a select | `sea.fp.cmp` and `sea.select` | exact |
| `llvm.maximum` / `minimum` / `maximumnum` / `minimumnum` | `sea.fp.maximum` / `minimum` / `maximumnum` / `minimumnum` (D23) | exact |
| `llvm.maxnum` / `minnum` (IEEE 754-2008) | no op (D23) | refuse |
| division | `sea.fp.div` | exact |
| sqrt | `sea.fp.sqrt` (FpMath.md) | exact |
| remainder, rounding to integral | no op (O2) | refuse |
| exp in sea-run | correctly rounded, `to_nearest_even` only (D24) | exact |
| exp under another rounding mode | `fp.exp-rounding-mode` | refuse |
| exp in sea-vc | `vc.fp-op-unsupported`; `--fp-math=uf`: an uninterpreted function (UninterpretedFunctions.md) | refuse; abstract |
| bf16 under Bitwuzla | `vc.fp-solver` (Bitwuzla 0.11.1 needs `--fpexp`; O18) | refuse |
| FP nodes under Yices, arena, `--terms` | `vc.fp-solver` | refuse |
| FP nodes under `--seam`, `--simplify` | opaque to the rewriter (O17) | exact |
| a pass not audited for float types | none: every pass is audited ("As implemented (passes)"; S3 had `<pass>.float-value`) | exact |
| an op whose verifier is not audited for float types | `<op>.float-value` (none since the numerics stage: `sea.loop` takes floats) | refuse |

## 9. Validation

- `utils/check-semantics.py` (the protected oracle) gains the FP ops. The
  reference is z3's `(simplify ...)` of `ite(fp.isNaN r, <canonical>,
  fp.to_ieee_bv r)` for a constant term `r` (checked: z3 folds it to a
  bit-vector constant), and for float-to-int the formulas of 7.3 written
  independently from the C++ code. Checked against it: sea-run (APFloat),
  the folders (`--fold`), and with `--sea-expr-eval` the Expr encoding
  solved by z3 (and Bitwuzla from S5, f32 and f16).
- A third oracle, independent of APFloat and z3: host f32 arithmetic
  under RNE for add, sub, mul (computed in double and rounded once to f32,
  which is exact since 53 >= 2 * 24 + 2), fma (`fmaf` from the C library
  through ctypes) and the conversions to and from f32. Non-NaN results are
  compared bit for bit, NaN results by NaN-ness only (the host's NaN bits
  follow x86, not the environment).
- Cases: all five modes; for each format the edge values (+0, -0, +inf,
  -inf, the canonical qNaN, a qNaN and an sNaN with payloads and either
  sign, the smallest and largest subnormal, the smallest and largest
  normal, 1, the values around ties) and their pairs for binary ops, plus
  random values. Float to int: widths 1, 8, 16, 32, 64, values around each
  bound, with and without `saturating`.
- Exhaustive (a gate job, not in check-sea): every one of the 2^16 inputs
  of each unary f16 and bf16 op. Per format: `convert` to the two other
  formats and `to_si` / `to_ui` at 8, 16, 32 bits are 8 ops under 5 modes,
  and `class` is one case per input: 41 x 2^16 = 2,686,976, so 5,373,952
  for both formats. Plus `from_si` / `from_ui` from all 2^16 values of
  `i16` to f32, f16 and bf16 under 5 modes: 30 x 2^16 = 1,966,080. In all
  7,340,032 cases; the z3 reference runs per batch.
- The bit-level compare encoding (7.3) is proved, not enumerated: one z3
  validity query per format, in the gate job.
- The environment's one value is tested both ways where it shows: a NaN
  input with a payload gives the canonical NaN (not the payload), and an
  out-of-range conversion gives the bound and the warning (and no warning
  with `saturating`).
- Interpreter and roundtrip tests per op (`test/Dialect/Sea/`,
  `test/Interp/`), verifier errors (`*-invalid.mlir`), `fp.env-*` errors,
  `link.fp-env-mismatch`, a float constant with a NaN payload through
  print and parse, and the `<pass>.float-value` refusal (gone since "As
  implemented (passes)", whose tests replace it).
- VC: one small lemma per op (`unsat` for a true IEEE fact, such as
  `x + y == y + x` for non-NaN x, y; `sat` with replay for a false one,
  such as `(x + y) + z == x + (y + z)`), the replay of a NaN-producing
  model, the ledger lines, a cmp / class program on Yices, and
  `vc.fp-solver` for FP nodes on Yices.
- A sea-bed (Lean) counterpart is not planned for the first stages (O13).
  Done since in [sea-bed](https://github.com/seahorn/sea-bed) (PR #22; its
  manual's Dialect chapter, section "Floats"): floats are bit-vectors, and
  the `sea.fp` ops go through an uninterpreted interpretation `FPInterp`,
  so its transformation theorems hold for every interpretation of the FP
  ops (none depends on IEEE arithmetic).

### As implemented (S6)

- The gate job is a mode of the semantics oracle,
  `utils/check-semantics.py --exhaustive-fp`, run by `just fp-exhaustive`
  (docs/agents/gates.md, "Floating point"): an opt-in gate, not in
  `check-sea` and not in `just attest`. Its references are the oracle's
  own (`fp_bits_ref`, `fp_to_int_ref`, `fp_class_ref`, the host
  conversions); the cases of the other modes are unchanged.
- Batches of 2^16 inputs, one op, format, width and mode each, on 4
  processes (`--jobs`); per batch one z3 `simplify` file, one sea-run
  program (`--trace`), sea-expr-eval in chunks of 4,000 lines per solver.
  Implementations: sea-run, sea-expr-eval with z3 on every line, with
  Yices on the class lines, with Bitwuzla (when built) on the class lines
  and every 8th line with FP nodes and no bf16 by default (below), and the host's f32 / f16 conversions where they are exact
  (to nearest even; to-int in range). The to-int cases are without
  `saturating` (the same values; the fold rules are not checked here).
- The proofs use sea-expr-eval's terms over free operands: an operand
  `?<name>` is a free constant, and `--smt2` prints the assertions
  `x<n> = <line n>` instead of solving them. So the proved terms are what
  `op::fp::cmpBits` / `classBits` build, and the definitions they are
  proved equal to are the oracle's (`FP_CMPS`, `FP_CLASSES`). Per format
  two queries: every one of the 16 predicates (so U, E, L and G by `uno`,
  `oeq`, `olt`, `ogt`), and every class mask 1..1023. Each is `unsat`, and
  the encoding alone is `sat` (not vacuous). Mutating one definition
  (`olt` as `fp.leq`, `pzero` without the sign) makes each query `sat`.
  No bound is needed: the six queries take about a second together.
- Deviation: `class` is ten cases per input (each single class), not one:
  a single mask per input would test one class predicate of it. In all
  8,519,680 cases in 130 batches, not 7,340,032.
- Measured (Release build, 4 processes, z3 5.5.0, Bitwuzla 0.11.1, a
  shared machine with a load of 8 to 13): with Bitwuzla on every line
  with FP nodes and no bf16 (3,604,480) and every class line (1,310,720),
  1,481 s wall, a peak of 5.3 GB over all
  processes, 0 failures. Process seconds: z3 reference 488, sea-run 379,
  sea-expr-eval z3 620, Yices 100, Bitwuzla 4,104, host 12. Bitwuzla
  takes about 12 times z3's time per line (its fresh bits per result,
  7.3, "As implemented (S5)"; not analysed further), so `just
  fp-exhaustive` gives it every 8th line (`--bitwuzla-fp-stride 8`, as
  check-sea does on its sample; the class lines all): 568 s wall, 5.2 GB,
  Bitwuzla 632 process seconds, 0 failures. The run with every line is
  `just fp-exhaustive build-release --bitwuzla-fp-stride 1`.

## 10. Staging

Estimates in working days for one implementer who knows the code base.
Each stage is a PR; each leaves the tools working and refuses what is not
there yet.

| stage | deliverable | days |
| --- | --- | --- |
| S1a (minimum first PR) | float types in `sea.const` (`FloatAttr` path in `evalPureOp`, `foldByEval`, the materializer), `sea.nondet`, `sea.select`, block arguments, `sea.bitcast`; `sea.fp_env` (parse, verify, `fp.env-missing`, print `fp.env:`); float prints and sea-run inputs; select / nondet folders, patterns and ranges skip floats (7.1 item 9); structs, seaimp variables, sea.loop state, sea.func / call, lemmas and box bodies of float type refused | 3 |
| S1b | `sea.fp.add` / `sub` / `mul` / `fma` / `cmp` / `class` in ODS with verifiers; `evalFpOp`; folders by `foldByEval` without NaN-result folds; roundtrip, interpreter and invalid tests; check-semantics.py cases (edges, random, host f32 oracle) | 1.5 |
| S2 | the conversions (`convert`, `from_si`, `from_ui`, `to_si`, `to_ui` with `saturating`), the saturation warning, run counts of the ledger names, their tests and check-semantics.py cases | 2 |
| S3 (implemented) | typed SSA breadth: struct leaves and sea-scalarize-structs, seaimp float variables, `sea-link` environments, the `lib/Transforms` audit for the VC lowering with the `<pass>.float-value` helper for the rest | 3 to 5 |
| S4 | sea-vc with z3: sort mapping, `ExprOpFp.hh`, type checker, z3 marshalling, `intOpTerm` cases, cmp / class over bits, the ledger lines, `vc.fp-solver` / `vc.fp-logic` / `vc.fp-rewrite`, the SMT-LIB dump entry, `--sea-expr-eval` in check-semantics.py, VC lemma and replay tests | 5 |
| S5 (implemented) | Bitwuzla (fresh-bits form, bf16 refused), its check-semantics.py run | 1.5 |
| S6 (implemented) | the exhaustive f16 / bf16 gate job and the compare proofs; agent guide and output docs for `fp.env:`, the warning and the ledger lines | 1 |
| S7 (dropped) | exporter mapping in SeaHorn (a separate repository and PR): the ops of 5.3, `sea.fp_env`, the refusals of section 8 | 2 to 3 (not verified: the exporter's source was not read) |

Usable sea-run on typed f32 / f16 / bf16 after S1: 4.5 days; with the
conversions after S2: 6.5 days. sea-vc on small lemmas with z3 after S4:
14.5 to 16.5 days; with Bitwuzla after S5: 16 to 18 days; with the gate
job after S6: 17 to 19 days, then the exporter. The likely first
follow-up after S5 is O17 (FP nodes under `--seam` / `--simplify`), since
the first VC stage refuses them (implemented: 7.3, "As implemented
(O17)").

S7 is dropped: SeaHorn does not support floats, and the programs with
floats come from a custom front-end that emits sea floats itself. The
exporter rows of section 8 and O9 / O10 describe what such a front-end
does; sea-mlir has no exporter of its own for them.

### 10.1 Deviations in S3

- Beyond the S3 row: `func.float-value`, `lemma.float-value`,
  `box-all.float-value` and `box-set.float-value` are lifted too (7.1 item
  2 listed them as "S3 or later"). The passes involved clone bodies with
  their types (sea-inline-calls, sea-lower-lemmas, sea-lower-box-all,
  sea-expand-box-set), the interpreter evaluates body ops through
  `evalPureOp`, and the VC encodes body ops as any other op, so float moves
  work and the `sea.fp` ops are the VC's `vc.unsupported-op` until S4.
  Lemma arguments may be floats as well: O19 assumed they stay
  bit-vectors; a float argument is a float nondet in the obligation.
- `loop.float-value` (lifted in "As implemented (numerics)") and
  `lift.float-value` (lifted in "As implemented (passes)") were kept in
  S3: the `sea.loop` passes were not audited then (7.1 item 2). The
  summary regions of a `sea.loop` (`inv`, `post`) follow the `sea.func`
  body rule (`sea::macroBodyRefusal`), so they admit float values
  computed from the state; sea-run ignores them, as every summary, and
  sea-summarize-loops refused the program then (`summarize.float-value`,
  lifted in "As implemented (passes)"). A struct with a float leaf
  counted as a float value in these refusals (`containsSeaFloat`).
- `link.fp-env-mismatch` is read strictly (section 6): a side file with
  an environment the main module lacks is refused even without FP ops, and
  a side file with FP ops must state the main module's environment.
- Not in the design: the sea-vc jobs that run parts in modules of their
  own copy `sea.fp_env` (7.1 item 8).
- For S4: FP ops can now reach the VC inside inlined `sea.func` bodies,
  lemma obligations and applications, and `sea.box.set` bodies kept as
  terms (`--mem=lambda`, and the `mgen` term under `--seam`, where
  `vc.fp-rewrite` applied until O17).

## 11. Open items

- O1 `fp-f64`: f64 (and other builtin formats). APFloat and SMT FP have
  them; cost is the tests. f64 done ("As implemented (numerics)"); the
  other formats stay open.
- O2 `fp-more-ops`: div, sqrt, rem, min / max (IEEE 754-2019 has several
  variants; arith has `maximumf` / `maxnumf` / `minimumf` / `minnumf`, LLVM
  `maxnum` / `minnum` / `maximum` / `minimum`), round to integral. div and
  the four IEEE 754-2019 min / max done (D23, "As implemented
  (numerics)"); sqrt, rem, round to integral and the 2008 maxNum / minNum
  stay open. exp done for runs (D24); in the VC as an uninterpreted
  function (`--fp-math=uf`). sqrt, log, rsqrt, reciprocal and a declared
  error bound (`ulp`) per math op: implemented except sea-run table rows
  (docs/design/FpMath.md).
- O3 `fp-nan-propagate`: `nan = x86` / `propagate`. Expressible over bits
  in the VC (the inputs are bits); needs per-engine rules and a reference
  (APFloat implements one rule; Berkeley SoftFloat's specialization
  directories implement several, not verified).
- O4 `fp-no-subnormal`: `denormal = assume-none`: compute as IEEE, report
  `assume.fp-no-subnormal: vc ops=<n>` (VC) / `uses=<n>` (runs), and have
  sea-run warn on a violating op: an input subnormal, a subnormal result, a
  result of magnitude equal to the smallest normal, or a zero result with
  APFloat status inexact (together these catch every exact result that is
  tiny before or after rounding; to be derived with z3). The verdict then
  holds for every denormal mode. The discharge job (assert the condition at
  every op, as `--check-inb` does for A-INB) is designed only once the main
  checks have proved useful.
- O5 `fp-ftz-daz`: exact FTZ / DAZ (`preservesign`, `positivezero` per
  direction), which needs a tininess parameter. In SMT, tininess after
  rounding is the result rounded in a format with a wider exponent compared
  with the smallest normal; before rounding is the same with RTZ (a
  hypothesis to derive with z3).
- O6 `fp-to-int-in-range`: the discharge of `assume.fp-to-int-in-range`, a
  check job `--check-fp-to-int` that asserts every conversion without
  `saturating` is in range and not NaN (as `--check-ptr-index` for GEP
  flags); and `fp_to_int = x86`.
- O7 `fp-fastmath`: `nnan`, `ninf`, `nsz` as named promises (nsw-style:
  the value is the IEEE one, the interpreter warns, a job asserts them).
- O8 `fp-exceptions`: status flags, if a user needs `fetestexcept`.
- O9 `fp-fmuladd` (dropped with S7: no exporter): how the exporter maps
  `llvm.fmuladd` (fused, unfused, or a nondeterministic choice). An
  exporter option, printed with the export.
- O10 `fp-int-to-bf16-path` (dropped with S7: no exporter): whether the
  exporter's choice of path (2.6 item 9) becomes an option printed with
  the export, for engines the exporter does not know.
- O11 `fp-env-cli`: a `--fp-env` override once a key has a second value.
- O12 `fp-identity-folds`: identities that do hold (for example
  `fp.cmp uno x, x` is `class nan`), each proved with z3 per environment
  and checked by `check-semantics.py --fold`.
- O13 `fp-sea-bed`: a Lean model of the FP ops in sea-bed, probably over
  an existing IEEE formalization. Done in sea-bed (9): floats as
  bit-vectors, the `sea.fp` ops through an uninterpreted interpretation
  (`FPInterp`), not an IEEE model; transformation theorems hold for every
  interpretation.
- O14 `fp-rounding-operand`: a rounding-mode operand for programs that
  change the mode at run time (SMT has a RoundingMode sort), replacing the
  `round.dynamic` refusal.
- O15 `fp-sign-ops`: `sea.fp.neg` / `abs` / `copysign` with bit semantics,
  if an FP analysis needs to see them as float ops (D21).
- O16 `fp-nan-bits`: the discharge of `assume.fp-nan-bits`: a job that
  shows the answer does not depend on the bits of NaN results (for example
  no NaN result reaches a bitcast, a store or a print), or the other `nan`
  values of O3.
- O17 `fp-rewrite`: FP nodes under `--seam` / `--simplify` (opaque to the
  rewriter, tested), the arena backend and `--terms`. Done for `--seam` /
  `--simplify` and the `--check-inb` parts (7.3, "As implemented (O17)");
  the arena backend and `--terms` stay refused (no use).
- O18 `fp-bitwuzla-bf16`: bf16 under Bitwuzla once its FP formats beyond
  Float16 / Float32 / Float64 / Float128 leave the experimental option.
- O19 `lemma-engine`: an engine chosen per `sea.lemma`. Done: `engine`
  on `sea.lemma`, its parts under `--split-asserts` run that solver, and
  `sea-split-lemmas` writes a part per lemma for a driver
  (docs/design/LemmaJobs.md; docs/guide/lemmas.md, "An engine per
  lemma"). The sketch as written before: a lemma
  carried only `z3_params`; the command line's solver proved every lemma,
  and the params apply only to its parts under `--split-asserts`
  (`lemma.z3-params-unused`, `lemma.z3-params-ignored`). Bitwuzla is
  expected to be stronger than z3 on FP, but supports fewer formats (no
  bf16, O18). With an engine per lemma, an FP fact is packaged as a lemma
  over bit-vector arguments whose body bitcasts them and applies `sea.fp`
  ops, and its parts run under Bitwuzla while the program's own queries
  run under z3. Sketch: an optional `engine` (`z3`, `bitwuzla`, `yices`,
  later `lean`, O20) with engine parameters in place of `z3_params`; under
  `--split-asserts` each part already runs as its own process, so the job
  starts that part's engine. An engine that is not built in, or one that
  refuses the lemma's content (bf16 under Bitwuzla), is a refusal of the
  lemma, not a fallback. `lemma.float-value` is lifted in S3 (float
  arguments too, 10.1); the VC of the `sea.fp` ops in a lemma comes with
  S4 (z3) and S5 (Bitwuzla). Design: docs/design/LemmaJobs.md (it keeps
  `z3_params` and adds no parameters for other engines until a use, D2).
- O20 `lemma-lean`: Lean as a lemma engine, for custom arithmetic lemmas
  that no solver proves: nonlinear integer and bit-vector facts (products,
  division and remainder bounds), not FP. Lean has no mature IEEE 754
  library, so FP lemmas stay with the solvers (O19). First cut: a shallow
  embedding. sea-vc emits a
  Lean file with the lemma's statement (its `requires` implies its
  `ensures`, over `BitVec` arguments) as a generated theorem. A proof
  written on the side is compiled with it; a successful build whose
  theorem uses only the standard axioms (no `sorry`) answers `unsat` for
  the lemma's parts, and anything else answers `unknown`. Open: the
  embedding is trusted, so it must follow the sea semantics; later it can
  be checked against the sea-bed model (O13) or replaced by a deep
  embedding there. Also open: where the side proofs live, how they are
  found, the Lean and Mathlib versions pinned, and the build cost per
  lemma. This one is not FP-specific; it gets its own design doc when it
  starts. O19 and O20 both assume lemmas proved as jobs of their own,
  outside one sea-vc run: a separate tool that splits programs into
  obligations (per lemma, then per assertion), keeps them by content hash
  with a manifest, runs a strategy per leaf and checks that every leaf is
  closed. An engine per lemma becomes a strategy per leaf there; that tool
  has its own design doc.

## 12. Sources

sea-mlir:

- `CLAUDE.md`, "Semantics (decisions)": bit-vector values, total ops, no
  poison; "Rules": new-op rule, `evalPureOp` / `foldByEval`, refusals.
- `include/sea/Dialect/Sea/SeaOps.td:22` (`Sea_BV`), `:367` (`sea.const`),
  `:378` (`Sea_BinOp`), `:426` (icmp predicates).
- `include/sea/Dialect/Sea/Semantics.h`, `lib/Dialect/Sea/Semantics.cpp:111`
  (`evalPureOp`), `:113` (its `ConstOp` case),
  `lib/Dialect/Sea/SeaOps.cpp:1220` (`foldByEval`).
- `SeaOpSem::fpOpTerm` (`lib/VC/OpSem.cpp`).
- `lib/Expr/ZToExprNoRec.cpp:184` (the only FP mention in Expr today).
- `lib/Expr/Smt2Dialect.cpp:46` (z3-only constructs of SMT-LIB dumps).
- `include/sea/Support/Assume.h` (the ledger of `assume.*` lines).
- `docs/design/Print.md`, section 6 (float print formats).

MLIR / LLVM at `LLVM_REVISION`:

- `mlir/include/mlir/Dialect/Arith/IR/ArithBase.td:35` (default rounding
  text), `:49` (cmpf predicates), `:117` (fast-math flags), `:176`
  (rounding modes).
- `mlir/include/mlir/Dialect/Arith/IR/ArithOps.td:96` (binary ops with a
  rounding mode), `:1483` (extf), `:1623` (truncf), `:1658` (convertf),
  `:1761` (uitofp, no mode), `:1811` / `:1825` (fptoui / fptosi),
  `:2018` (cmpf).
- `mlir/lib/Dialect/Arith/IR/ArithOps.cpp:2403`, `:2425` (fptoui / fptosi
  folders refuse `opInvalidOp`).
- `mlir/include/mlir/Dialect/Math/IR/MathOps.td:791` (fma with optional
  mode), `:841` .. `:899` (isfinite, isinf, isnan, isnormal).
- `mlir/include/mlir/Dialect/LLVMIR/LLVMIntrinsicOps.td:124` (is.fpclass),
  `:502` (constrained intrinsics), `LLVMEnums.td:779` (rounding modes),
  `:814` (denormal modes), `:849` (exception behaviour).
- `mlir/include/mlir/Dialect/SMT/IR/`: no FP sort.
- `llvm/include/llvm/ADT/APFloat.h:302` (IEEEhalf, BFloat, IEEEsingle),
  `:377` (rounding modes, all five), `llvm/include/llvm/ADT/FloatingPointMode.h:38`.
- `llvm/lib/Support/APFloat.cpp:2071`, `:2216` (NaN propagation),
  `:1237` (makeNaN), `:2621` (fusedMultiplyAdd), `:3101`
  (convertToInteger saturation), `:4525` (isSignaling).
- `llvm/docs/LangRef.md:2897` (denormal_fpenv), `:4358` (environment),
  NaN behaviour after it, `:4442` (FP semantics), `:13448` (fptosi),
  `:22250` (fptosi.sat), is.fpclass.

Solvers: z3 5.5.0 (FP theory, `fp.to_ieee_bv` extension; the behaviour
marked (z3) above was checked on it); Bitwuzla 0.11.1
(`include/bitwuzla/enums.h`: FP kinds, no `to_ieee_bv`; formats other than
Float16 / Float32 / Float64 / Float128 need the `--fpexp` build option);
Yices 2: no FloatingPoint theory.
