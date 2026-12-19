// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- SeaFpOps.td - sea floating-point operations --------*- tablegen -*-===//
//
// The sea.fp ops (docs/design/FloatingPoint.md, 5.2): arithmetic with a
// required rounding mode, compare and classify, and the conversions (S2).
// Values are the bits of their IEEE encoding (D18); every op depends on the FP
// environment (sea.fp_env on the module, FpEnvDependent). Included by
// SeaOps.td.
//
//===----------------------------------------------------------------------===//

#ifndef SEA_FP_OPS
#define SEA_FP_OPS

// The rounding modes, with arith's names and order (ArithBase.td,
// Arith_RoundingModeAttr): required on every op that can round (D3). sea
// has its own enum, so the dialect does not depend on arith.
def Sea_FpRoundingModeAttr : I32EnumAttr<"FpRoundingMode",
    "floating-point rounding mode", [
    I32EnumAttrCase<"to_nearest_even", 0>,
    I32EnumAttrCase<"downward", 1>,
    I32EnumAttrCase<"upward", 2>,
    I32EnumAttrCase<"toward_zero", 3>,
    I32EnumAttrCase<"to_nearest_away", 4>,
  ]> {
  let cppNamespace = "::sea";
}

// The 16 predicates of arith.cmpf, names and order (ArithBase.td,
// Arith_CmpFPredicateAttr; D6).
def Sea_FCmpPredicateAttr : I64EnumAttr<"FCmpPredicate", "", [
    I64EnumAttrCase<"AlwaysFalse", 0, "false">,
    I64EnumAttrCase<"OEQ", 1, "oeq">,
    I64EnumAttrCase<"OGT", 2, "ogt">,
    I64EnumAttrCase<"OGE", 3, "oge">,
    I64EnumAttrCase<"OLT", 4, "olt">,
    I64EnumAttrCase<"OLE", 5, "ole">,
    I64EnumAttrCase<"ONE", 6, "one">,
    I64EnumAttrCase<"ORD", 7, "ord">,
    I64EnumAttrCase<"UEQ", 8, "ueq">,
    I64EnumAttrCase<"UGT", 9, "ugt">,
    I64EnumAttrCase<"UGE", 10, "uge">,
    I64EnumAttrCase<"ULT", 11, "ult">,
    I64EnumAttrCase<"ULE", 12, "ule">,
    I64EnumAttrCase<"UNE", 13, "une">,
    I64EnumAttrCase<"UNO", 14, "uno">,
    I64EnumAttrCase<"AlwaysTrue", 15, "true">,
  ]> {
  let cppNamespace = "::sea";
}

class Sea_FpOp<string mnemonic, list<Trait> traits = []> :
    Sea_Op<"fp." # mnemonic, !listconcat([Pure, Sea_FpEnvDependent], traits)>;

// add / sub / mul: R(F(a) op F(b)), every NaN result the environment's
// pattern (5.2).
class Sea_FpBinOp<string mnemonic, string what> :
    Sea_FpOp<mnemonic, [SameOperandsAndResultType]> {
  let summary = "Floating-point " # what # ", rounded by the op's mode";
  let description = [{
    The IEEE result of the operation on the operands' values, correctly
    rounded once by the required rounding mode (arith's names:
    `to_nearest_even`, `downward`, `upward`, `toward_zero`,
    `to_nearest_away`). A NaN result is the environment's pattern
    (`nan = canonical`: f64 `0x7FF8000000000000`, f32 `0x7FC00000`,
    f16 `0x7E00`, bf16 `0x7FC0`),
    whatever the inputs' payloads; signalling NaN inputs are not told apart
    (docs/design/FloatingPoint.md, 5.2, D11, D12). Folds constants, never
    to a NaN (7.2).

    ```mlir
    %s = sea.fp.add to_nearest_even %a, %b : f32
    ```
  }];
  let arguments = (ins Sea_FpRoundingModeAttr:$roundingmode, Sea_Float:$lhs,
                   Sea_Float:$rhs);
  let results = (outs Sea_Float:$result);
  let assemblyFormat =
      "$roundingmode $lhs `,` $rhs attr-dict `:` type($result)";
  let hasFolder = 1;
}

def Sea_FpAddOp : Sea_FpBinOp<"add", "addition">;
def Sea_FpSubOp : Sea_FpBinOp<"sub", "subtraction">;
def Sea_FpMulOp : Sea_FpBinOp<"mul", "multiplication">;
def Sea_FpDivOp : Sea_FpBinOp<"div", "division">;

// maximum / minimum / maximumnum / minimumnum: IEEE 754-2019's operations of
// those names (docs/design/FloatingPoint.md, D23); exact, no rounding mode.
class Sea_FpMinMaxOp<string mnemonic, string what, string nan> :
    Sea_FpOp<mnemonic, [SameOperandsAndResultType]> {
  let summary = "IEEE 754-2019 " # what # " of two floats";
  let description = [{
    IEEE 754-2019 }] # what # [{: the larger (maximum) or smaller (minimum)
    of the operands, with -0 ordered below +0. }] # nan # [{ A NaN result
    is the environment's pattern (`nan = canonical`). The value is one of
    the operands or that NaN: no rounding, so no rounding mode. LLVM's
    `llvm.}] # mnemonic # [{`; arith's `maxnumf` / `minnumf` (IEEE
    754-2008 maxNum / minNum, which differ on signalling NaNs) have no sea
    counterpart (docs/design/FloatingPoint.md, D23). Folds constants, never
    to a NaN.

    ```mlir
    %m = sea.fp.}] # mnemonic # [{ %a, %b : f32
    ```
  }];
  let arguments = (ins Sea_Float:$lhs, Sea_Float:$rhs);
  let results = (outs Sea_Float:$result);
  let assemblyFormat = "$lhs `,` $rhs attr-dict `:` type($result)";
  let hasFolder = 1;
}

def Sea_FpMaximumOp : Sea_FpMinMaxOp<"maximum", "maximum",
    "A NaN operand, quiet or signalling, gives a NaN.">;
def Sea_FpMinimumOp : Sea_FpMinMaxOp<"minimum", "minimum",
    "A NaN operand, quiet or signalling, gives a NaN.">;
def Sea_FpMaximumNumOp : Sea_FpMinMaxOp<"maximumnum", "maximumNumber",
    "A NaN operand, quiet or signalling, loses: the other operand is the "
    "result; two NaNs give a NaN.">;
def Sea_FpMinimumNumOp : Sea_FpMinMaxOp<"minimumnum", "minimumNumber",
    "A NaN operand, quiet or signalling, loses: the other operand is the "
    "result; two NaNs give a NaN.">;

def Sea_FpExpOp : Sea_FpOp<"exp", [SameOperandsAndResultType]> {
  let summary = "The exponential function e^x, correctly rounded";
  let description = [{
    `R(e^F(input))`: the exact exponential rounded once to the format,
    correctly rounded (docs/design/FloatingPoint.md, D24). The rounding mode
    must be `to_nearest_even` (other modes are a verifier error,
    `fp.exp-rounding-mode`). `exp(+-0) = 1`, `exp(-inf) = +0`,
    `exp(+inf) = +inf`; a NaN input gives the environment's NaN. sea-run and
    the folders compute it with LLVM libc's correctly rounded `expf` / `exp`
    (through `llvm::exp`, APFloat.h); f16 and bf16 through the binary64
    result, rounded once more (checked exhaustively to be correctly
    rounded). sea-vc does not encode it (`vc.fp-op-unsupported`) unless
    `--fp-math=uf`: an uninterpreted function of the argument's bits
    (docs/design/UninterpretedFunctions.md).

    With `ulp n` (1 <= n < 2^31, else verifier error `fp.ulp`) the op
    is a declared error bound, as of a hardware table: one fixed function
    per (op, type, mode, n) whose value is within n steps of the encoding
    of the value above, with the same sign, and equal to it on special
    inputs (docs/design/FpMath.md, section 5). sea-run takes the rows of
    its table as inputs (`fn.<name>@<arg>=<value>`), the value above where
    none is given; the op does not fold.

    ```mlir
    %y = sea.fp.exp to_nearest_even %x : f32
    ```
  }];
  let arguments = (ins Sea_FpRoundingModeAttr:$roundingmode,
                   Sea_Float:$input,
                   OptionalAttr<I64Attr>:$ulp);
  let results = (outs Sea_Float:$result);
  let assemblyFormat =
      "$roundingmode $input (`ulp` $ulp^)? attr-dict `:` type($result)";
  let hasVerifier = 1;
  let hasFolder = 1;
}

// sqrt / reciprocal: IEEE-required, correctly rounded in every mode
// (docs/design/FpMath.md, section 4).
def Sea_FpSqrtOp : Sea_FpOp<"sqrt", [SameOperandsAndResultType]> {
  let summary = "Square root, correctly rounded by the op's mode";
  let description = [{
    `R(sqrt F(input))`: the exact square root rounded once by the required
    mode (IEEE 754 squareRoot). `sqrt(+-0) = +-0`, `sqrt(+inf) = +inf`, a
    negative input (-inf included) or a NaN gives the environment's NaN.
    sea-run and the folders compute it exactly with integer arithmetic;
    sea-vc encodes it as SMT-LIB `fp.sqrt` (docs/design/FpMath.md).

    With `ulp n` (1 <= n < 2^31, else verifier error `fp.ulp`) the op
    is a declared error bound, as of a hardware table: one fixed function
    per (op, type, mode, n) whose value is within n steps of the encoding
    of the value above, with the same sign, and equal to it on special
    inputs (docs/design/FpMath.md, section 5). sea-run takes the rows of
    its table as inputs (`fn.<name>@<arg>=<value>`), the value above where
    none is given; the op does not fold.

    ```mlir
    %s = sea.fp.sqrt to_nearest_even %x : f32
    ```
  }];
  let arguments = (ins Sea_FpRoundingModeAttr:$roundingmode,
                   Sea_Float:$input,
                   OptionalAttr<I64Attr>:$ulp);
  let results = (outs Sea_Float:$result);
  let assemblyFormat =
      "$roundingmode $input (`ulp` $ulp^)? attr-dict `:` type($result)";
  let hasVerifier = 1;
  let hasFolder = 1;
}

def Sea_FpReciprocalOp : Sea_FpOp<"reciprocal", [SameOperandsAndResultType]> {
  let summary = "Reciprocal 1 / x, correctly rounded by the op's mode";
  let description = [{
    `R(1 / F(input))`, the value of `sea.fp.div` of 1.0 by the input:
    `1 / +-0 = +-inf`, `1 / +-inf = +-0`, a NaN gives the environment's NaN.
    An op of its own so that a bound can be declared on it (hardware
    reciprocal units are approximate; docs/design/FpMath.md). sea-vc
    encodes it as `fp.div rm 1.0 x`.

    With `ulp n` (1 <= n < 2^31, else verifier error `fp.ulp`) the op
    is a declared error bound, as of a hardware table: one fixed function
    per (op, type, mode, n) whose value is within n steps of the encoding
    of the value above, with the same sign, and equal to it on special
    inputs (docs/design/FpMath.md, section 5). sea-run takes the rows of
    its table as inputs (`fn.<name>@<arg>=<value>`), the value above where
    none is given; the op does not fold.

    ```mlir
    %r = sea.fp.reciprocal to_nearest_even %x : f16
    ```
  }];
  let arguments = (ins Sea_FpRoundingModeAttr:$roundingmode,
                   Sea_Float:$input,
                   OptionalAttr<I64Attr>:$ulp);
  let results = (outs Sea_Float:$result);
  let assemblyFormat =
      "$roundingmode $input (`ulp` $ulp^)? attr-dict `:` type($result)";
  let hasVerifier = 1;
  let hasFolder = 1;
}

// log / rsqrt: correctly rounded to nearest even only, as exp
// (docs/design/FpMath.md, M6).
def Sea_FpLogOp : Sea_FpOp<"log", [SameOperandsAndResultType]> {
  let summary = "The natural logarithm, correctly rounded";
  let description = [{
    `R(ln F(input))`: the exact natural logarithm rounded once to the
    format, correctly rounded. The rounding mode must be `to_nearest_even`
    (other modes are a verifier error, `fp.log-rounding-mode`).
    `log(+-0) = -inf`, `log(+inf) = +inf`, `log(1) = +0`; a negative input
    (-inf included) or a NaN gives the environment's NaN. sea-run and the
    folders compute it with LLVM libc's correctly rounded `logf` / `log`
    (vendored, third_party/llvm-libc); f16 and bf16 through the binary64
    result, rounded once more. sea-vc does not encode it
    (`vc.fp-op-unsupported`) unless `--fp-math=uf`: an uninterpreted
    function of the argument's bits (docs/design/FpMath.md).

    With `ulp n` (1 <= n < 2^31, else verifier error `fp.ulp`) the op
    is a declared error bound, as of a hardware table: one fixed function
    per (op, type, mode, n) whose value is within n steps of the encoding
    of the value above, with the same sign, and equal to it on special
    inputs (docs/design/FpMath.md, section 5). sea-run takes the rows of
    its table as inputs (`fn.<name>@<arg>=<value>`), the value above where
    none is given; the op does not fold.

    ```mlir
    %y = sea.fp.log to_nearest_even %x : f32
    ```
  }];
  let arguments = (ins Sea_FpRoundingModeAttr:$roundingmode,
                   Sea_Float:$input,
                   OptionalAttr<I64Attr>:$ulp);
  let results = (outs Sea_Float:$result);
  let assemblyFormat =
      "$roundingmode $input (`ulp` $ulp^)? attr-dict `:` type($result)";
  let hasVerifier = 1;
  let hasFolder = 1;
}

def Sea_FpRsqrtOp : Sea_FpOp<"rsqrt", [SameOperandsAndResultType]> {
  let summary = "The reciprocal square root 1 / sqrt(x), correctly rounded";
  let description = [{
    `R(1 / sqrt F(input))` rounded once (not `div(1, sqrt(x))`, which
    rounds twice), correctly rounded (IEEE 754 rSqrt). The rounding mode
    must be `to_nearest_even` (other modes are a verifier error,
    `fp.rsqrt-rounding-mode`). `rsqrt(+-0) = +-inf`, `rsqrt(+inf) = +0`; a
    negative input (-inf included) or a NaN gives the environment's NaN.
    sea-run and the folders compute it exactly with integer arithmetic.
    sea-vc does not encode it (`vc.fp-op-unsupported`) unless
    `--fp-math=uf`: an uninterpreted function of the argument's bits
    (docs/design/FpMath.md).

    With `ulp n` (1 <= n < 2^31, else verifier error `fp.ulp`) the op
    is a declared error bound, as of a hardware table: one fixed function
    per (op, type, mode, n) whose value is within n steps of the encoding
    of the value above, with the same sign, and equal to it on special
    inputs (docs/design/FpMath.md, section 5). sea-run takes the rows of
    its table as inputs (`fn.<name>@<arg>=<value>`), the value above where
    none is given; the op does not fold.

    ```mlir
    %r = sea.fp.rsqrt to_nearest_even %x : f32
    ```
  }];
  let arguments = (ins Sea_FpRoundingModeAttr:$roundingmode,
                   Sea_Float:$input,
                   OptionalAttr<I64Attr>:$ulp);
  let results = (outs Sea_Float:$result);
  let assemblyFormat =
      "$roundingmode $input (`ulp` $ulp^)? attr-dict `:` type($result)";
  let hasVerifier = 1;
  let hasFolder = 1;
}

def Sea_FpFmaOp : Sea_FpOp<"fma", [SameOperandsAndResultType]> {
  let summary = "Fused multiply-add: a * b + c, rounded once";
  let description = [{
    `R(F(a) * F(b) + F(c))`: the exact value rounded once by the required
    mode; always fused (D5; a multiplication followed by an addition rounds
    twice). A NaN result is the environment's pattern, as for sea.fp.add.

    ```mlir
    %f = sea.fp.fma to_nearest_even %a, %b, %c : f32
    ```
  }];
  let arguments = (ins Sea_FpRoundingModeAttr:$roundingmode, Sea_Float:$a,
                   Sea_Float:$b, Sea_Float:$c);
  let results = (outs Sea_Float:$result);
  let assemblyFormat =
      "$roundingmode $a `,` $b `,` $c attr-dict `:` type($result)";
  let hasFolder = 1;
}

def Sea_FpCmpOp : Sea_FpOp<"cmp", [SameTypeOperands]> {
  let summary = "Floating-point comparison; 1 if it holds, else 0";
  let description = [{
    The predicates of `arith.cmpf`, each a set of the outcomes of comparing
    `F(lhs)` with `F(rhs)` (less, equal, greater, unordered): `o*`
    predicates are false on unordered, `u*` true; +0 equals -0, any NaN
    gives unordered; `false` and `true` are constant
    (docs/design/FloatingPoint.md, 5.2).

    ```mlir
    %lt = sea.fp.cmp olt, %a, %b : f32
    ```
  }];
  let arguments = (ins Sea_FCmpPredicateAttr:$predicate, Sea_Float:$lhs,
                   Sea_Float:$rhs);
  let results = (outs I1:$result);
  let assemblyFormat =
      "$predicate `,` $lhs `,` $rhs attr-dict `:` type($lhs)";
  let hasFolder = 1;
}

def Sea_FpClassOp : Sea_FpOp<"class"> {
  let summary = "1 if the operand's class is one of the listed classes";
  let description = [{
    A bit test on the encoding, as `llvm.is.fpclass`: the mask's bits are
    its classes, `snan` (0), `qnan` (1), `ninf` (2), `nnormal` (3),
    `nsubnormal` (4), `nzero` (5), `pzero` (6), `psubnormal` (7),
    `pnormal` (8), `pinf` (9); the list may also name the unions `nan`,
    `inf`, `normal`, `subnormal`, `zero`, `finite`. An empty mask is a
    verifier error (docs/design/FloatingPoint.md, 5.2, D7).

    ```mlir
    %n = sea.fp.class %x [nan, inf] : f16
    ```
  }];
  let arguments = (ins Sea_Float:$input, I32Attr:$mask);
  let results = (outs I1:$result);
  let assemblyFormat =
      "$input custom<FpClassMask>($mask) attr-dict `:` type($input)";
  let hasVerifier = 1;
  let hasFolder = 1;
}

//===----------------------------------------------------------------------===//
// Conversions (docs/design/FloatingPoint.md, 5.2, D8 - D10; stage S2)
//===----------------------------------------------------------------------===//

def Sea_FpConvertOp : Sea_FpOp<"convert"> {
  let summary = "Conversion between two float formats, rounded by the mode";
  let description = [{
    `R(F_src(input))` in the result's format: the input's value correctly
    rounded once by the required mode (D8; one op for every pair of
    distinct formats, arith's extf / truncf / convertf). Widening (f16 or
    bf16 to f32) is exact and the mode changes nothing. A NaN input gives
    the environment's NaN (`nan = canonical`), whatever its payload; the
    op does not fold to a NaN (7.2). Converting a format to itself is a
    verifier error.

    ```mlir
    %h = sea.fp.convert to_nearest_even %x : f32 to f16
    ```
  }];
  let arguments = (ins Sea_FpRoundingModeAttr:$roundingmode,
                   Sea_Float:$input);
  let results = (outs Sea_Float:$result);
  let assemblyFormat =
      "$roundingmode $input attr-dict `:` type($input) `to` type($result)";
  let hasVerifier = 1;
  let hasFolder = 1;
}

// from_si / from_ui: R(input as a signed / unsigned integer), D9.
class Sea_FpFromIntOp<string mnemonic, string how> : Sea_FpOp<mnemonic> {
  let summary = "Integer, read as " # how # ", to float, rounded by the mode";
  let description = [{
    The integer operand, read as }] # how # [{, correctly rounded once
    to the result's format by the required mode (D9): a large integer
    rounds, possibly to an infinity or to the largest finite value, by the
    mode; the mode changes nothing when the value is exact. Integer to
    bf16 rounds once, directly; an engine that goes through f32 is written
    as a conversion to f32 followed by sea.fp.convert (two roundings,
    docs/design/FloatingPoint.md, 2.6 item 9). Never a NaN; folds
    constants.

    ```mlir
    %y = sea.fp.}] # mnemonic # [{ to_nearest_even %i : i64 to f32
    ```
  }];
  let arguments = (ins Sea_FpRoundingModeAttr:$roundingmode, Sea_BV:$input);
  let results = (outs Sea_Float:$result);
  let assemblyFormat =
      "$roundingmode $input attr-dict `:` type($input) `to` type($result)";
  let hasFolder = 1;
}

def Sea_FpFromSIOp : Sea_FpFromIntOp<"from_si", "a signed integer">;
def Sea_FpFromUIOp : Sea_FpFromIntOp<"from_ui", "an unsigned integer">;

// to_si / to_ui: t = roundToIntegral(F(input), rm), then the range rule of
// fp_to_int = saturate (5.2, D10).
class Sea_FpToIntOp<string mnemonic, string how, string llvm> :
    Sea_FpOp<mnemonic> {
  let summary = "Float to " # how # " integer, rounded by the mode";
  let description = [{
    `t = roundToIntegral(F(input), rm)`, the input rounded to an integral
    value by the required mode (LLVM's }] # llvm # [{ is `toward_zero`),
    as }] # how # [{ integer of the result's width. Out of range, the
    environment's rule (`fp_to_int = saturate`): NaN gives 0, `t` below
    the range its minimum, above it its maximum (infinities included).

    The unit attribute `saturating` marks a source that saturates by
    definition (`llvm.}] # llvm # [{.sat`); it changes no value. Without
    it (a plain }] # llvm # [{, poison out of range in LLVM) a saturated
    conversion is an over-definition: sea-run warns
    `interp.fp-to-int-saturated` and counts it in
    `assume.fp-to-int-in-range: uses=<n>`, and the folder does not fold it
    (docs/design/FloatingPoint.md, 5.2, 7.2, D10).

    ```mlir
    %k = sea.fp.}] # mnemonic # [{ toward_zero %x : f32 to i32
    %q = sea.fp.}] # mnemonic # [{ toward_zero %x saturating : f32 to i32
    ```
  }];
  let arguments = (ins Sea_FpRoundingModeAttr:$roundingmode,
                   Sea_Float:$input, UnitAttr:$saturating);
  let results = (outs Sea_BV:$result);
  let assemblyFormat =
      "$roundingmode $input (`saturating` $saturating^)? attr-dict `:` "
      "type($input) `to` type($result)";
  let hasFolder = 1;
}

def Sea_FpToSIOp : Sea_FpToIntOp<"to_si", "a signed", "fptosi">;
def Sea_FpToUIOp : Sea_FpToIntOp<"to_ui", "an unsigned", "fptoui">;

#endif // SEA_FP_OPS
