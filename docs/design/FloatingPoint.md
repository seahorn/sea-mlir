# Floating-point support

Status: design, not implemented. An experiment: every hard case takes the
easy option (refuse, abort, over-define, or rest on a named assumption),
and the first stages aim at a usable sea-run in the fewest days.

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

- Req8. Choose the easy option at each decision. A hard case may refuse (an
  error kind), abort, be over-defined (a fixed total result, as sea defines
  `bvudiv x 0 = ~0`), or rest on a named assumption that a later job
  discharges (as the memory encoding rests on A-INB / A-SEP and
  `--check-inb` discharges it).
- Req9. Few parameters, each with only the values that are easy in both
  sea-run (APFloat) and SMT FP; other values are refused and listed as open
  items.

## 2. Primer

This section is for readers who know bit-vectors and SMT but not IEEE 754.
Every claim marked (z3) was checked with the pinned z3 on concrete terms.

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
   multiplySpecials, `:1237` makeNaN).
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

## 3. The design in short

- FP values are **bit-vectors** (`i16`, `i32`) holding the IEEE encoding.
  FP ops name their format (f32, f16, bf16, the MLIR builtin type names)
  and read and write those bits. No new value type: memory, nondet, structs,
  select, block arguments, prints, replay and every pass keep working on
  bit-vectors.
- Ops: `sea.fp.add` / `sub` / `mul` / `fma`, `sea.fp.cmp` (the 16 predicates
  of `arith.cmpf`), `sea.fp.class` (one op with a class mask, the bits of
  `llvm.is.fpclass`), `sea.fp.convert` (format to format),
  `sea.fp.from_si` / `from_ui` and `sea.fp.to_si` / `to_ui`. Every op that
  can round has a **required** rounding mode, spelled as arith spells it.
  Negation, absolute value, copysign and bitcast are integer ops on the
  bits; sea adds no op for them.
- Engine-specific behaviour is the **FP environment**, a dictionary
  attribute `sea.fp_env` on the module with three keys, each with one
  supported value today: `nan = canonical`, `denormal = ieee`,
  `fp_to_int = saturate`. The tools print it (`fp.env:` line) in every run
  that executes or encodes an FP op. Other values are refused (`fp.env-
  unsupported`) and listed as open items.
- All three over-define: every NaN result is the format's canonical quiet
  NaN; subnormals are IEEE; float to integer saturates (NaN to 0). sea-run
  warns when a run saturates (`interp.fp-to-int-saturated`), because the
  C program had undefined behaviour there.
- sea-run computes with `llvm::APFloat`, then applies the environment
  (canonical NaN). Folders get their values from `evalPureOp` as today.
- sea-vc encodes each FP op as an SMT FP term over `to_fp` of its operand
  bits, and the result's bits as `ite(fp.isNaN r, <canonical bits>,
  fp.to_ieee_bv r)`: exact, since the environment fixes the NaN bits. z3
  first; Bitwuzla later (no `fp.to_ieee_bv`: a fresh bit-vector with
  `to_fp b = r` instead); Yices and the arena backend refuse
  (`vc.fp-solver`). `sea.fp.class` is pure bit-vector logic.
- Validation: `utils/check-semantics.py` gains the FP ops, z3 being the
  reference; exhaustive over all 2^16 inputs of the unary f16 / bf16 ops
  as a gate job.

## 4. Decision table

Columns: the options considered; the recommendation (the easy one, Req8);
how the hard cases are handled (refuse / abort / over-define / assume);
the reason; and the standard-dialect counterpart and where sea differs.

| # | Decision | Options | Recommendation | Hard cases | Reason | Standard dialects |
| --- | --- | --- | --- | --- | --- | --- |
| D1 | Value representation | (A) MLIR builtin `f32` / `bf16` / `f16` as sea value types; (B) FP ops over `iN` carriers with a format attribute; (C) builtin float types admitted everywhere a bit-vector is | **B** | none | sea's core decision is "values are bit-vectors" (`CLAUDE.md`, Semantics). B changes no existing op, pass, memory layout, nondet, struct, replay or VC sort: floats in memory are bits already, and a bitcast is the identity. A or C touch every pass that casts to `IntegerType` and every place that types a cell, a nondet or a struct leaf. B loses format type checking (an f16 value fed to a bf16 op is not caught); a front-end bug, acceptable for the experiment | arith uses float types; sea differs here and says so. The format attribute holds the builtin type (`f32`, `bf16`, `f16`), so names and `APFloat` semantics come from MLIR (`FloatType::getFloatSemantics`) |
| D2 | Formats | f32, f16, bf16 only; also f64 and others | **f32, f16, bf16**; anything else is a verifier error | refuse | Req1. f64 is cheap with APFloat and SMT FP (open item O1) | builtin `Float32Type`, `Float16Type`, `BFloat16Type` |
| D3 | Rounding mode attribute | required on every op that can round; optional with a default (arith); a rounding-mode operand (dynamic) | **required** attribute, arith spelling | `round.dynamic` refuses (exporter) | Req2 asks for explicit modes; arith's default ("RNE for folding, target-defined at run time", `ArithBase.td:35`) is an implicit choice sea must not make. LLVM code without constrained intrinsics is RNE (`LangRef.md:4358`): the exporter writes `to_nearest_even` | arith `RoundingModeAttr` names and order (`ArithBase.td:176`); sea defines its own enum with the same spelling to avoid a dependency on the arith dialect |
| D4 | Binary ops | add, sub, mul; also div, rem, sqrt, min / max | **add, sub, mul, fma** | div, sqrt, min / max: not offered (open O2) | Req2; div and sqrt are as easy as mul (APFloat, SMT), but not asked for | `arith.addf` / `subf` / `mulf`, `math.fma` |
| D5 | fma | fused only; a parameter (fused or not) | **always fused** | none | fma is the single-rounding operation by definition (2.5). Whether a front end contracts `a*b+c` into an fma is the front end's choice (`llvm.fmuladd`, open O9), not an op parameter | `math.fma`, `llvm.fma` |
| D6 | Compare predicates | the 16 of `arith.cmpf`; a minimal set (oeq, old, ole, uno) | **all 16** | none | free: APFloat's `compare` returns one of four outcomes (less, equal, greater, unordered), and each predicate is a set of outcomes, so one table serves the interpreter, the folders and the VC. A minimal set would make the exporter lower 12 predicates instead | `arith.cmpf` predicate names and order (`ArithBase.td:49`), LLVM `fcmp` |
| D7 | Classify | three ops (isnan, isinf, issubnormal); one op with a class mask | **one op `sea.fp.class` with a mask**, the 10 classes of `llvm.is.fpclass` | none | one op, one table, and every class test is bit-vector logic on the exponent and significand fields (no FP theory, exact in every solver). Covers Req3 and also `math.isfinite` / `isnormal` and `llvm.is.fpclass` 1:1. Three ops would be three verifiers, three folders and three VC cases for less coverage | `llvm.is.fpclass` bit order (`LangRef.md`, is.fpclass); `math.isnan` / `isinf` / `isfinite` / `isnormal` map to masks |
| D8 | FP to FP conversion | one op for every pair; arith's three (extf, truncf, convertf) | **one op `sea.fp.convert`**, rounding mode always required | none | the formats are three; one op with a required mode is the smallest surface. Widening (f16 or bf16 to f32) is exact and ignores the mode | `arith.extf` / `truncf` / `convertf` (`ArithOps.td:1483`, `:1623`, `:1658`) |
| D9 | Int to FP | signed and unsigned ops with a required mode | **`sea.fp.from_si` / `from_ui`**, mode required | none: integer to FP never fails (overflow gives inf or the largest finite, by the mode) | Req2 | `arith.sitofp` / `uitofp` (no mode attribute; sea requires one), `llvm.experimental.constrained.sitofp` |
| D10 | FP to int, value out of range or NaN | refuse; abort; over-define (saturate, NaN to 0); over-define (x86 indefinite); assume in range (A-FPINT) and leave the value free | **over-define: saturate, NaN to 0** (`fp_to_int = saturate`), and sea-run warns `interp.fp-to-int-saturated` | over-define | APFloat's `convertToInteger` already saturates (NaN to 0, `APFloat.cpp:3101`); in SMT it is an `ite` around `fp.to_sbv` (section 7.3). An assumption would need a fresh value per op in the VC and a discharge job; saturation is total and simpler. The run-time warning shows when a run hits C's undefined behaviour | `arith.fptosi` / `fptoui` (poison out of range, the folder refuses `opInvalidOp`, `ArithOps.cpp:2403`), `llvm.fptosi.sat` (the same values as sea) |
| D11 | NaN results | over-define one canonical pattern per format; propagate payloads (x86, APFloat); nondeterministic (LLVM); refuse | **over-define: canonical** (`nan = canonical`): sign 0, quiet bit 1, payload 0 | over-define | easy in both engines: APFloat result, then replace any NaN by the pattern; in SMT, `ite(fp.isNaN r, pattern, fp.to_ieee_bv r)` is exact. Propagation is expressible over bits too, but per-engine rules (which operand, quieting, sNaN priority) are work for later (O3). LLVM's nondeterminism would need fresh values per op | arith / LLVM: nondeterministic sign and payload; sea picks LLVM's "preferred NaN" case, one of the outcomes LLVM allows |
| D12 | Signalling NaN inputs | quiet them; treat like quiet NaNs; refuse | **no distinction** in arithmetic (the result is canonical either way); `sea.fp.class` tells them apart | over-define | follows from D11 | LLVM: ops may treat sNaN as qNaN |
| D13 | Subnormals | IEEE; FTZ / DAZ values; assume none occur (A-FPSUB) | **IEEE** (`denormal = ieee`); FTZ / DAZ refused | refuse now; assume later | IEEE subnormals are native in APFloat and SMT FP. FTZ needs a tininess choice and has no SMT primitive. A later value `denormal = assume-none` computes as IEEE and rests on "no subnormal input or tiny result" (`assume.fp-no-subnormal`), which makes a verdict hold for every denormal mode; sea-run checks it per op (O4) | LLVM `denormal_fpenv` (`ieee`, `preservesign`, `positivezero`, `dynamic`); sea reuses the names when it adds them |
| D14 | Exceptions, flags, traps | model flags; ignore | **ignored**: no flag state, no traps; ops are pure | over-define | Req8; LLVM's default environment hides them too | constrained intrinsics' `fpExceptionBehavior`: the exporter accepts `ignore` and refuses `strict` / `maytrap` (O8) |
| D15 | Fast-math flags | carry them as promises (like nsw); drop; refuse | **not on sea ops**; the exporter drops `contract`, `reassoc`, `arcp`, `afn` and refuses `nnan`, `ninf`, `nsz` | refuse | the first four license transformations the compiler already made; the last three make results poison or nondeterministic, a case for named promises later (O7) | arith / llvm `fastmath` |
| D16 | Where parameters live | module attribute; command line; per op | **module attribute `sea.fp_env`**, printed as `fp.env:`; no command-line flag until a key has a second value | refuse unknown keys / values | one source for the interpreter, the folders and the VC; a flag that can only repeat the one value is a mechanism without a use | LLVM: function attributes (`denormal_fpenv`) and per-op metadata; sea keeps one environment per module |
| D17 | sea-run arithmetic | `llvm::APFloat`; host `float` with `fesetround`; Berkeley SoftFloat | **APFloat** | none | all five modes per operation without global state, bf16 and f16 natively, deterministic on every host (no x87, no host FTZ, no compiler folding under the wrong mode), exact fma and conversions, already linked. SoftFloat is a new dependency and, to our knowledge, has no bf16 arithmetic (not verified) | arith's folders use APFloat |
| D18 | VC value sort | bit-vector values, FP terms inside an op; FP-sorted values | **bit-vector values** | none | follows from D1 and keeps payloads of inputs exact (a nondet f32 that is a NaN keeps its bits through select, memory and bitcast). An FP-sorted value would lose them and break replay | the MLIR `smt` dialect has no FP (`mlir/include/mlir/Dialect/SMT/IR/` has Bool, Int, BitVector, Array only) |
| D19 | Solvers | z3; Bitwuzla; Yices; arena | **z3 first**, Bitwuzla next, **Yices and arena refuse** (`vc.fp-solver`) | refuse | Yices 2 has no FP theory; the arena backend has no FP rules | |

## 5. Values and ops

### 5.1 Values

An f32 value is an `i32` whose bits are the binary32 encoding; f16 and
bf16 values are `i16`. Nothing in the dialect says which `i16` is an f16:
an op that reads a value as a float states the format. Consequences:

- Memory: a float stored and loaded is an integer store and load (cells
  are bit-vectors, `docs/design/Memory.md`). Little-endian byte order as
  for integers.
- Nondet: `sea.nondet "nondet_float" [3] : i32` gives any f32, NaNs of
  every payload and both signalling and quiet included. A harness that
  wants a finite input assumes `sea.fp.class` of it.
- Structs: a float leaf is an integer leaf.
- Constants: `sea.const 1065353216 : i32` is 1.0f. A float literal syntax
  for hand-written programs is open (O10).
- Bitcast (`arith.bitcast`, LLVM `bitcast`) is the identity.
- `fneg`, `fabs`, `copysign` act on bits only (LLVM says so,
  `LangRef.md`, NaN section): `sea.xor %x, 0x80000000`, `sea.and %x,
  0x7FFFFFFF`, and an and / or pair. No FP op.
- Prints: values print as integers. A float rendering (`fmt = "f32"`) is
  the Print.md "later" item (O11).

### 5.2 Ops

The format is the trailing type; the operand and result widths follow from
it (16 or 32), and the verifier checks them. `<rm>` is one of
`to_nearest_even`, `to_nearest_away`, `upward`, `downward`, `toward_zero`.

```mlir
%s = sea.fp.add to_nearest_even %a, %b : f32          // i32, i32 -> i32
%d = sea.fp.sub toward_zero %a, %b : bf16              // i16, i16 -> i16
%p = sea.fp.mul upward %a, %b : f16
%f = sea.fp.fma to_nearest_even %a, %b, %c : f32       // a * b + c, rounded once
%lt = sea.fp.cmp old, %a, %b : f32                     // i1
%n = sea.fp.class %x [nan, inf] : f16                  // i1
%h = sea.fp.convert to_nearest_even %x : f32 to f16    // i32 -> i16
%y = sea.fp.from_si to_nearest_even %i : i64 to f32    // i64 -> i32
%z = sea.fp.from_ui downward %u : i8 to bf16           // i8 -> i16
%k = sea.fp.to_si toward_zero %x : f32 to i32          // i32 -> i32
%m = sea.fp.to_ui toward_zero %x : f16 to i64
```

Semantics. `F(v)` is the IEEE value of bits `v` in the format; `R(x)` is
the bits of the correctly rounded value of real or special `x` under the
op's mode, with every NaN replaced by the environment's pattern.

| op | value | notes |
| --- | --- | --- |
| `sea.fp.add` / `sub` / `mul` | `R(F(a) op F(b))` | IEEE specials: `inf - inf`, `0 * inf` give NaN; the sign of an exact zero sum depends on the mode (2.2) |
| `sea.fp.fma` | `R(F(a) * F(b) + F(c))` | one rounding |
| `sea.fp.cmp p` | 1 if the outcome of comparing `F(a)` with `F(b)` (less, equal, greater, unordered) is in `p`'s set | +0 equals -0; any NaN gives unordered. `o*` predicates are false on unordered, `u*` true; `false` and `true` are constant |
| `sea.fp.class [c...]` | 1 if `a`'s class is one of the listed ones | a bit test, independent of the environment (also of a future DAZ, as `llvm.is.fpclass`) |
| `sea.fp.convert` | `R(F_src(a))` in the target format | NaN in, canonical NaN out |
| `sea.fp.from_si` / `from_ui` | `R(a as a signed / unsigned integer)` | large integers round, possibly to inf |
| `sea.fp.to_si` / `to_ui` | `t = roundToIntegral(F(a), rm)`; NaN gives 0; `t` below the integer range gives its minimum, above gives its maximum; otherwise `t` | `fp_to_int = saturate`; sea-run warns `interp.fp-to-int-saturated` on NaN and saturation |

Class names, with the bit of `llvm.is.fpclass`: `snan` (0), `qnan` (1),
`ninf` (2), `nnormal` (3), `nsubnormal` (4), `nzero` (5), `pzero` (6),
`psubnormal` (7), `pnormal` (8), `pinf` (9), and the unions `nan`, `inf`,
`normal`, `subnormal`, `zero`, `finite`. The attribute stores the 10-bit
mask; an empty mask is a verifier error.

Compare predicates and their outcome sets (L less, E equal, G greater, U
unordered): `false` {}, `oeq` {E}, `ogt` {G}, `oge` {G, E}, `old` {L},
`ole` {L, E}, `one` {L, G}, `ord` {L, E, G}, `ueq` {U, E}, `ugt` {U, G},
`uge` {U, G, E}, `ult` {U, L}, `ule` {U, L, E}, `une` {U, L, G}, `uno` {U},
`true` {L, E, G, U}.

### 5.3 Mapping to the standard dialects and SMT-LIB

| sea | arith / math | LLVM | SMT-LIB (inside the VC) | APFloat |
| --- | --- | --- | --- | --- |
| `sea.fp.add rm` | `arith.addf` (optional `roundingmode`) | `fadd` (RNE); `constrained.fadd` | `fp.add` | `add(rhs, rm)` |
| `sea.fp.sub rm` | `arith.subf` | `fsub`; `constrained.fsub` | `fp.sub` | `subtract` |
| `sea.fp.mul rm` | `arith.mulf` | `fmul`; `constrained.fmul` | `fp.mul` | `multiply` |
| `sea.fp.fma rm` | `math.fma` (optional `roundingmode`) | `llvm.fma`; `constrained.fma` | `fp.fma` | `fusedMultiplyAdd` |
| `sea.fp.cmp p` | `arith.cmpf p` | `fcmp p` | `fp.lt` / `fp.leq` / `fp.eq` / `fp.isNaN` combinations | `compare` |
| `sea.fp.class m` | `math.isnan` / `isinf` / `isfinite` / `isnormal` | `llvm.is.fpclass` | bit-vector tests on fields | `isNaN`, `isSignaling`, `isDenormal`, ... |
| `sea.fp.convert rm` | `arith.extf` / `truncf` / `convertf` | `fpext` / `fptrunc`; constrained forms | `(_ to_fp e p) rm x` | `convert(sem, rm, &loses)` |
| `sea.fp.from_si rm` | `arith.sitofp` | `sitofp`; `constrained.sitofp` | `(_ to_fp e p) rm bv` | `convertFromAPInt(v, true, rm)` |
| `sea.fp.from_ui rm` | `arith.uitofp` | `uitofp`; `constrained.uitofp` | `(_ to_fp_unsigned e p) rm bv` | `convertFromAPInt(v, false, rm)` |
| `sea.fp.to_si rm` | `arith.fptosi` (always RTZ) | `fptosi` (RTZ, poison out of range); `llvm.fptosi.sat` | `ite` over `fp.isNaN`, `fp.roundToIntegral`, `(_ fp.to_sbv w)` (7.3) | `convertToInteger(.., true, rm, ..)` |
| `sea.fp.to_ui rm` | `arith.fptoui` | `fptoui`; `llvm.fptoui.sat` | the same with `fp.to_ubv` | `convertToInteger(.., false, rm, ..)` |
| (identity) | `arith.bitcast` | `bitcast` | none | `bitcastToAPInt` |
| `sea.xor` / `sea.and` | `arith.negf`, `math.absf`, `math.copysign` | `fneg`, `llvm.fabs`, `llvm.copysign` | `bvxor` / `bvand` | none |

Where sea differs from arith, and why:

- Values are bit-vectors with a format per op (D1), not float types.
- The rounding mode is required (D3), where arith makes it optional and
  leaves the default to the target.
- Ops are total and deterministic: no poison (fptosi saturates), and NaN
  results are one pattern (D10, D11). arith inherits LLVM's poison and
  nondeterministic NaNs.
- No fast-math flags (D15).
- One conversion op for every format pair (D8).

## 6. The FP environment

```mlir
module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  ...
}
```

| key | supported value | meaning | values refused today (open item) |
| --- | --- | --- | --- |
| `nan` | `canonical` | every NaN result of an FP op is sign 0, quiet bit 1, payload 0 (f32 `0x7FC00000`, f16 `0x7E00`, bf16 `0x7FC0`) | `x86` (first NaN operand quieted, invalid gives `0xFFC00000`), `propagate` (APFloat's rule) (O3) |
| `denormal` | `ieee` | subnormal inputs and results as IEEE 754 | `preservesign`, `positivezero` per direction as LLVM (O5); `assume-none` (O4) |
| `fp_to_int` | `saturate` | NaN gives 0, out of range gives the nearest bound | `x86` (`0x80...0` for every invalid case) (O6) |

Rules:

- A module with FP ops and no `sea.fp_env` uses the supported values. This
  is no hidden choice while each key has one value: the value is printed
  (below) and documented here. When a key gets a second value, whether the
  attribute becomes required is decided then (O12).
- An unknown key is an error `fp.env-key`; a known key with an
  unsupported value is an error `fp.env-unsupported`, naming the open item.
- sea-run and sea-vc print `fp.env: nan=canonical denormal=ieee
  fp_to_int=saturate` once per run that executes or encodes an FP op
  (and the jsonl record), so every result says which environment it
  holds under.
- The interpreter, the folders (through `evalPureOp`) and the VC read the
  same attribute, through one helper (`sea::fpEnvOf(Operation *)`).
- No command-line override yet (D16, O12).

## 7. Implementation notes

### 7.1 Dialect

- `include/sea/Dialect/Sea/SeaOps.td`: a `Sea_RoundingModeAttr` enum with
  arith's names, a `Sea_FpFormat` constraint (a `TypeAttr` of `f32`, `f16`
  or `bf16`), a `Sea_FCmpPredicateAttr` with arith's 16 cases, the class
  mask as an `I32Attr` with a custom printer, and the ops of 5.2. All are
  `Pure` with folders.
- Verifiers: operand and result widths match the formats; conversions
  between distinct formats; non-empty class mask.
- The FP ops do not implement `InferIntRangeInterface`: range analyses
  see unknown values, which is exact.

### 7.2 sea-run (`lib/Dialect/Sea/Semantics.cpp`)

`evalPureOp` gains one case per op; values stay `APInt` in and out:

1. `APFloat x(sem, bits)` for each operand (`sem` from the format).
2. The APFloat operation with the op's mode
   (`add`, `subtract`, `multiply`, `fusedMultiplyAdd`, `compare`,
   `convert`, `convertFromAPInt`, `convertToInteger`).
3. The environment: a NaN result is replaced by the canonical pattern; a
   float-to-int status `opInvalidOp` is the saturated value APFloat
   already wrote, and the interpreter warns `interp.fp-to-int-saturated`
   (it knows the status through a variant of the helper that returns it;
   `evalPureOp` itself stays a pure function).
4. `bitcastToAPInt()`.

Folders: `foldByEval` as today (constants only). No identity folders:
`x + 0.0` is not `x` (`-0 + +0` is `+0`), and `x * 1.0` is not `x` when
`x` is a NaN with a payload. An identity folder would need a z3 proof per
environment (O13).

sea-run needs no other change: nondet values, inputs (`7=0x7FC00000`),
memory and traces are bit-vectors.

### 7.3 sea-vc

- Expr: a new `include/sea/Expr/ExprOpFp.hh`: the sort `FP_TY(e, p)`, the
  five rounding-mode constants, and `FP_FROM_BITS` (`to_fp` of a
  bit-vector), `FP_TO_BITS` (the bits of a non-NaN value), `FP_ADD`,
  `FP_SUB`, `FP_MUL`, `FP_FMA`, `FP_EQ`, `FP_LT`, `FP_LEQ`, `FP_IS_NAN`,
  `FP_CONVERT`, `FP_FROM_SBV`, `FP_FROM_UBV`, `FP_TO_SBV`, `FP_TO_UBV`,
  `FP_RTI` (roundToIntegral), with their type-checker rules.
- `SeaOpSem::intOpTerm` (`lib/VC/OpSem.cpp:783`) gains a case per op:
  the operands `FP_FROM_BITS(in(i))`, the FP term `r`, and the result
  `ite(FP_IS_NAN(r), canonical bits, FP_TO_BITS(r))`. Every SSA value stays
  a bit-vector, so joins, memory, split, Ackermann, prints and replay are
  unchanged.
- `sea.fp.cmp`: a Boolean of `fp.lt` / `fp.eq` / `fp.isNaN` per the outcome
  set, through `fromBool`.
- `sea.fp.class`: bit-vector logic on the extracted fields (exact in every
  solver; no FP terms).
- `sea.fp.to_si` (width `w`): with `t = FP_RTI(rm, x)`,
  `ite(isNaN x, 0, ite(t >= 2^(w-1), MAX, ite(t < -2^(w-1), MIN,
  fp.to_sbv(RTZ, t))))`, the bounds as FP constants of the source format
  (they round to infinity in f16 for `w >= 17`, which keeps the comparisons
  right). This is a derivation to prove with z3 before coding (`CLAUDE.md`:
  derive semantics with z3), at every (format, w, signedness) used in tests.
- Marshalling: `ExprToZ.def` maps the nodes to z3's FP API; `FP_TO_BITS`
  is `Z3_mk_fpa_to_ieee_bv`, always under the `ite` above (its NaN bits are
  unspecified, 2.2). The SMT-LIB dump marks `fp.to_ieee_bv` as a z3-only
  construct (`lib/Expr/Smt2Dialect.cpp:46`, the nonportable table).
- Bitwuzla (stage S5): no `fp.to_ieee_bv`; the backend replaces
  `FP_TO_BITS(r)` by a fresh bit-vector `b` and asserts `to_fp(b) = r`
  (sound: every FP value has an encoding, and `=` distinguishes +0 from -0,
  so `b` is unique for a non-NaN `r`).
- Yices and the arena backend: sea-vc refuses a program with FP ops before
  encoding, `vc.fp-solver`. Until S4 every FP op is the existing
  `vc.unsupported-op` refusal (`lib/VC/OpSem.cpp:1166`).
- `--z3-logic` with a logic without FP (QF_BV, QF_ABV) and FP ops:
  `vc.fp-logic`.
- `--seam` / `--simplify`: the rewriter must treat FP nodes as opaque;
  S4 tests it, and refuses (`vc.fp-rewrite`) if it does not.
- Replay: the model's bit-vector values go to the interpreter as today, and
  every computed value is compared. Since both sides produce the canonical
  NaN, the comparison is exact; a mismatch is a bug in APFloat, z3 or the
  encoding (exit 2).
- Scope ("small lemmas"): sea-vc promises nothing about solving time. FP
  terms bit-blast to large circuits (an f32 fma most of all). No job is
  refused for size; jobs that do not look at values (`--check-inb`,
  `--check-align`, `--reach`) work on programs with FP ops like any other.
- An optimization, not in the first stages: `FP_FROM_BITS` of an op's
  result bits is the op's FP term `r` itself (the canonical NaN maps back to
  NaN), so chains of FP ops need no round trip through bits.

## 8. Every hard case

The IEEE choices (2.6) and the LLVM poison cases the ops meet, and what
this design does with each.

| case | treatment | kind |
| --- | --- | --- |
| NaN result sign and payload | canonical pattern (`nan = canonical`) | over-define |
| which input NaN propagates | none propagates (canonical) | over-define |
| sNaN input | same as qNaN in arithmetic; `sea.fp.class` sees it | over-define |
| invalid operation (`inf - inf`, `0 * inf`, `fma(0, inf, c)`) | canonical NaN; no flag | over-define |
| subnormal inputs and results | IEEE (`denormal = ieee`) | exact |
| FTZ / DAZ engines | `fp.env-unsupported`; later `assume-none` with `assume.fp-no-subnormal` (O4) | refuse, then assume |
| tininess before / after rounding | not observable without flags and FTZ | none |
| float to int: NaN, inf, out of range (LLVM poison, C UB) | saturate, NaN to 0; sea-run warns `interp.fp-to-int-saturated` | over-define |
| float to int under a non-RTZ mode | rounds by the op's mode, then the same range rule | exact |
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
| f64, f80, f128, fp8 formats | verifier error | refuse |
| division, sqrt, remainder, min / max, rounding to integral | no op (O2) | refuse |

## 9. Validation

- `utils/check-semantics.py` (the protected oracle) gains the FP ops. The
  reference is z3's `(simplify ...)` of `ite(fp.isNaN r, <canonical>,
  fp.to_ieee_bv r)` for a constant term `r` (checked: z3 folds it to a
  bit-vector constant), and for float-to-int the formula of 7.3 written
  independently from the C++ code. Checked against it: sea-run (APFloat),
  the folders (`--fold`), and with `--sea-expr-eval` the Expr encoding
  solved by z3 (and Bitwuzla from S5).
- Cases: all five modes; for each format the edge values (+0, -0, +inf,
  -inf, the canonical qNaN, a qNaN and an sNaN with payloads and either
  sign, the smallest and largest subnormal, the smallest and largest
  normal, 1, the values around ties) and their pairs for binary ops, plus
  random values. Float to int: widths 1, 8, 16, 32, 64, values around each
  bound.
- Exhaustive (a gate job, not in check-sea): every one of the 2^16 inputs
  of each unary f16 and bf16 op (`convert` to each other format,
  `to_si` / `to_ui` at 8, 16, 32 bits, `class`) under every mode. About
  3.3 million cases; the z3 reference runs per batch.
- The environment's one value is tested both ways where it shows: a NaN
  input with a payload gives the canonical NaN (not the payload), and an
  out-of-range conversion gives the bound and the warning.
- Interpreter and roundtrip tests per op (`test/Dialect/Sea/`,
  `test/Interp/`), verifier errors (`*-invalid.mlir`), `fp.env-*` errors.
- VC: one small lemma per op (`unsat` for a true IEEE fact, such as
  `x + y == y + x` for non-NaN x, y; `sat` with replay for a false one,
  such as `(x + y) + z == x + (y + z)`), the replay of a NaN-producing
  model, and `vc.fp-solver` for Yices.
- A sea-bed (Lean) counterpart is not planned for the first stages (O14).

## 10. Staging

Estimates in working days for one implementer who knows the code base.
The first two stages give a usable sea-run.

| stage | deliverable | days |
| --- | --- | --- |
| S1 (first PR) | `sea.fp_env` (parse, verify, print `fp.env:`); `sea.fp.add` / `sub` / `mul` / `fma` / `cmp` / `class` in ODS with verifiers; APFloat cases in `evalPureOp`; folders by `foldByEval`; roundtrip, interpreter and invalid tests; check-semantics.py cases (edges + random) | 2.5 |
| S2 | the conversions (`convert`, `from_si`, `from_ui`, `to_si`, `to_ui`), the saturation warning, their tests and check-semantics.py cases | 1.5 |
| S3 | the exhaustive f16 / bf16 gate job; agent guide and output docs for `fp.env:` and the warning | 1 |
| S4 | sea-vc with z3: `ExprOpFp.hh`, type checker, z3 marshalling, `intOpTerm` cases, `vc.fp-solver` / `vc.fp-logic`, the SMT-LIB dump entry, rewriter check, `--sea-expr-eval` in check-semantics.py, VC lemma and replay tests | 4 |
| S5 | Bitwuzla (fresh-bits form), its check-semantics.py run | 1.5 |
| S6 | exporter mapping in SeaHorn (a separate repository and PR): the ops of 5.3, the refusals of section 8 | 2 to 3 (not verified: the exporter's source was not read) |

Usable sea-run after S2: about 4 days. sea-vc on small lemmas with z3
after S4: about 9 days in total.

## 11. Open items

- O1 `fp-f64`: f64 (and other builtin formats). APFloat and SMT FP have
  them; cost is the tests.
- O2 `fp-more-ops`: div, sqrt, rem, min / max (IEEE 754-2019 has several
  variants; arith has `maximumf` / `maxnumf` / `minimumf` / `minnumf`),
  round to integral.
- O3 `fp-nan-propagate`: `nan = x86` / `propagate`. Expressible over bits
  in the VC (the inputs are bits); needs per-engine rules and a reference
  (APFloat implements one rule; Berkeley SoftFloat's specialization
  directories implement several, not verified).
- O4 `fp-no-subnormal`: `denormal = assume-none`: compute as IEEE, report
  `assume.fp-no-subnormal: ops=<n>` (VC) / `uses=<n>` (runs), and have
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
- O6 `fp-to-int-x86`: `fp_to_int = x86`; and a check job
  `--check-fp-to-int` that asserts every conversion is in range, the
  discharge of the C undefined behaviour (as `--check-ptr-index` for GEP
  flags).
- O7 `fp-fastmath`: `nnan`, `ninf`, `nsz` as named promises (nsw-style:
  the value is the IEEE one, the interpreter warns, a job asserts them).
- O8 `fp-exceptions`: status flags, if a user needs `fetestexcept`.
- O9 `fp-fmuladd`: how the exporter maps `llvm.fmuladd` (fused, unfused, or
  a nondeterministic choice). An exporter option, printed with the export.
- O10 `fp-literals`: a float literal syntax for `sea.const` in hand-written
  programs (for example `sea.const 1.5 : f32`, stored as the i32).
- O11 `fp-print`: `sea.print` formats `f32` / `f16` / `bf16` (decimal and
  hex float), from Print.md "later".
- O12 `fp-env-cli`: a `--fp-env` override, and whether `sea.fp_env` becomes
  required, once a key has a second value.
- O13 `fp-identity-folds`: identities that do hold (for example
  `fp.cmp uno x, x` is `class nan`), each proved with z3 per environment
  and checked by `check-semantics.py --fold`.
- O14 `fp-sea-bed`: a Lean model of the FP ops in sea-bed, probably over
  an existing IEEE formalization.
- O15 `fp-format-check`: an optional verifier pass that infers formats
  along def-use chains and reports an f16 value read as bf16 (the type
  check D1 gives up).
- O16 `fp-rounding-operand`: a rounding-mode operand for programs that
  change the mode at run time (SMT has a RoundingMode sort), replacing the
  `round.dynamic` refusal.

## 12. Sources

sea-mlir:

- `CLAUDE.md`, "Semantics (decisions)": bit-vector values, total ops, no
  poison; "Rules": new-op rule, `evalPureOp` / `foldByEval`, refusals.
- `include/sea/Dialect/Sea/SeaOps.td:22` (`Sea_BV`), `:367` (`sea.const`),
  `:378` (`Sea_BinOp`), `:426` (icmp predicates).
- `include/sea/Dialect/Sea/Semantics.h`, `lib/Dialect/Sea/Semantics.cpp:111`
  (`evalPureOp`), `lib/Dialect/Sea/SeaOps.cpp:1220` (`foldByEval`).
- `lib/VC/OpSem.cpp:783` (`intOpTerm`), `:1166` (`vc.unsupported-op`).
- `lib/Expr/ZToExprNoRec.cpp:184` (the only FP mention in Expr today).
- `lib/Expr/Smt2Dialect.cpp:46` (z3-only constructs of SMT-LIB dumps).
- `include/sea/Support/Assume.h` (the ledger of `assume.*` lines).
- `docs/design/Print.md`, section 6 (float print formats as later work).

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

Solvers: z3 as pinned for sea-mlir (FP theory, `fp.to_ieee_bv`
extension; behaviour above checked on it); Bitwuzla 0.11.1
(`include/bitwuzla/enums.h`: FP kinds, no `to_ieee_bv`); Yices 2: no
FloatingPoint theory.
