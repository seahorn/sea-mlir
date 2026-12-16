// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- SeaFpOps.td - sea floating-point operations --------*- tablegen -*-===//
//
// The sea.fp ops (docs/design/FloatingPoint.md, 5.2): arithmetic with a
// required rounding mode, compare and classify. Values are the bits of
// their IEEE encoding (D18); every op depends on the FP environment
// (sea.fp_env on the module, FpEnvDependent). Included by SeaOps.td.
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
    (`nan = canonical`: f32 `0x7FC00000`, f16 `0x7E00`, bf16 `0x7FC0`),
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

#endif // SEA_FP_OPS
