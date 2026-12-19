// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- SeaOps.td - sea dialect operations -----------------*- tablegen -*-===//

#ifndef SEA_OPS
#define SEA_OPS

include "sea/Dialect/Sea/SeaDialect.td"
include "sea/Dialect/Sea/SeaTypes.td"
include "sea/Dialect/Sea/SeaInterfaces.td"
include "mlir/IR/BuiltinAttributeInterfaces.td"
include "mlir/IR/EnumAttr.td"
include "mlir/IR/SymbolInterfaces.td"
include "mlir/Interfaces/CallInterfaces.td"
include "mlir/Interfaces/FunctionInterfaces.td"
include "mlir/Interfaces/ControlFlowInterfaces.td"
include "mlir/Interfaces/InferIntRangeInterface.td"
include "mlir/Interfaces/InferTypeOpInterface.td"
include "mlir/Interfaces/SideEffectInterfaces.td"

defvar Sea_BV = AnySignlessInteger;
// The floating-point formats (docs/design/FloatingPoint.md, D1 / D2): IEEE
// encodings held as bits of the format's width (D18).
def Sea_Float : AnyTypeOf<[F64, F32, F16, BF16]>;
// A value the ops that move values take: a bit-vector or a float.
def Sea_Value : AnyTypeOf<[Sea_BV, Sea_Float]>;
def Sea_Addr : Type<CPred<"::llvm::isa<::sea::AddrType>($_self)">, "address",
                    "::sea::AddrType">;
def Sea_Ptr : Type<CPred<"::llvm::isa<::sea::PtrType>($_self)">, "pointer",
                   "::sea::PtrType">;
def Sea_Key : Type<CPred<"::llvm::isa<::sea::KeyType>($_self)">, "shadow key",
                   "::sea::KeyType">;
def Sea_Mem : Type<CPred<"::llvm::isa<::sea::MemType>($_self)">, "memory",
                   "::sea::MemType">;
def Sea_Struct : Type<CPred<"::llvm::isa<::sea::StructType>($_self)">,
                      "struct", "::sea::StructType">;
// A value that fits in a register: bit-vector, address or pointer.
def Sea_BVOrAddr : AnyTypeOf<[Sea_BV, Sea_Addr, Sea_Ptr]>;
// A register value, structs included: what sea.select moves, sea.print
// shows and a struct holds as a field.
def Sea_MoveValue : AnyTypeOf<[Sea_BV, Sea_Float, Sea_Addr, Sea_Ptr,
                               Sea_Struct]>;
// What indexes a memory.
def Sea_Index : AnyTypeOf<[Sea_Addr, Sea_Ptr, Sea_Key]>;

// The index operand `addr` (an address or a pointer) indexes memory `mem`.
class Sea_AddrIndexes<string mem, string addr> : TypesMatchWith<
    "index type indexes the memory", mem, addr,
    "::llvm::cast<::sea::MemType>($_self).getIndex()">;
// The length operand `len` has the index width of memory `mem`.
class Sea_LenOf<string mem, string len> : TypesMatchWith<
    "length has the index width", mem, len,
    "::mlir::IntegerType::get($_self.getContext(), "
    "::llvm::cast<::sea::MemType>($_self).getIndexWidth())">;

//===----------------------------------------------------------------------===//
// Program
//===----------------------------------------------------------------------===//

def Sea_ProgramOp : Sea_Op<"program", [IsolatedFromAbove, SymbolName,
                                       SymbolVisibility, Symbol]> {
  let summary = "A verification program: one CFG";
  let description = [{
    A program is a CFG region. Execution starts at the entry block, which has
    no arguments, and ends normally at `sea.halt`. A failing `sea.assert` is
    an error; a failing `sea.assume` blocks the execution (it is infeasible).

    ```mlir
    sea.program @main {
      %x = sea.nondet "nondet_u32" [0] : i32
      %c = sea.const 10 : i32
      %lt = sea.icmp ult, %x, %c : i32
      sea.assume %lt
      sea.halt
    }
    ```
  }];
  let arguments = (ins SymbolNameAttr:$sym_name,
                   OptionalAttr<StrAttr>:$sym_visibility);
  let regions = (region AnyRegion:$body);
  let assemblyFormat =
      "($sym_visibility^)? $sym_name attr-dict-with-keyword $body";
  let hasRegionVerifier = 1;
}

def Sea_HaltOp : Sea_Op<"halt", [Terminator, HasParent<"ProgramOp">]> {
  let summary = "Normal end of a program";
  let assemblyFormat = "attr-dict";
}

def Sea_UnreachableOp : Sea_Op<"unreachable",
    [Terminator, HasParent<"ProgramOp">]> {
  let summary = "A block that cannot execute (LLVM unreachable)";
  let description = [{
    Reaching it means the execution is infeasible, like `sea.assume` of 0:
    the interpreter reports assume-blocked; the VC constrains the block not
    to execute.
  }];
  let assemblyFormat = "attr-dict";
}

//===----------------------------------------------------------------------===//
// Control flow
//===----------------------------------------------------------------------===//

def Sea_BrOp : Sea_Op<"br", [
    DeclareOpInterfaceMethods<BranchOpInterface>, Pure, Terminator]> {
  let summary = "Unconditional branch";
  let hasCanonicalizer = 1;
  let arguments = (ins Variadic<AnyType>:$destOperands);
  let successors = (successor AnySuccessor:$dest);
  let assemblyFormat = [{
    $dest (`(` $destOperands^ `:` type($destOperands) `)`)? attr-dict
  }];
}

def Sea_CondBrOp : Sea_Op<"cond_br", [AttrSizedOperandSegments,
    DeclareOpInterfaceMethods<BranchOpInterface, ["getSuccessorForOperands"]>,
    Pure, Terminator]> {
  let summary = "Conditional branch on an i1";
  let hasCanonicalizer = 1;
  let description = [{
    Jumps to `trueDest` if the condition is 1, else to `falseDest`.
  }];
  let arguments = (ins I1:$condition, Variadic<AnyType>:$trueDestOperands,
                   Variadic<AnyType>:$falseDestOperands);
  let successors = (successor AnySuccessor:$trueDest, AnySuccessor:$falseDest);
  let assemblyFormat = [{
    $condition `,`
    $trueDest (`(` $trueDestOperands^ `:` type($trueDestOperands) `)`)? `,`
    $falseDest (`(` $falseDestOperands^ `:` type($falseDestOperands) `)`)?
    attr-dict
  }];
}

//===----------------------------------------------------------------------===//
// Pure loops (docs/design/PureLoops.md)
//===----------------------------------------------------------------------===//

def Sea_LoopOp : Sea_Op<"loop", [IsolatedFromAbove, Terminator,
                                 AttrSizedOperandSegments]> {
  let summary = "A structured loop: a body applied to a state until it exits";
  let description = [{
    A terminator. Its operands are the initial state (`iter`, the carried
    values) and the read-only inputs (`ins`); its successors (`exits`) are
    blocks of the enclosing region. The region is a CFG whose entry block
    is the loop head; the entry block's arguments are the state followed
    by the inputs. The region is isolated from above: the body reads
    nothing but its arguments (constants are rematerialized inside).

    ```mlir
    sea.loop iter(%c0, %m0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>)
        exits [^done] {
    ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
      ...
      sea.loop.next %i1, %m1 : i32, !m
    ^out:
      sea.loop.exit 0 (%m : !m)
    }
    ```

    One iteration runs the body from the head with the current state. It
    ends with `sea.loop.next` (the next state; the iteration index grows
    by one) or `sea.loop.exit j` (control goes to exit successor j with
    the operands as its block arguments). The meaning is the least
    fixpoint: a run that never exits fails no assert. A site op in the
    body (iteration n of a loop in context c) reads the input at (site,
    c·[n]); it carries no `ctx` itself.

    Verifier: the body has no CFG cycle (the only way back to the head is
    `sea.loop.next`; an inner loop is a nested `sea.loop`), no op that
    creates or names an object (`sea.alloca`, `sea.malloc`,
    `sea.ptr.nondet`, `sea.global`, `sea.segment`), no `sea.halt` /
    `sea.unreachable`, no site op with a `ctx`. Memory: `sea.loop.next`
    and `sea.loop.exit` pass the last version of each memory on their
    path (no consumer of an operand reaches the terminator; a branch
    consumes a version only on the edges that carry it), and a memory
    input (`ins`) is only read in the body.

    Summary (optional; docs/design/PureLoops.md, "Formal semantics and
    summaries"): an `inv` region after the body, the invariant Inv over
    (state..., ins...), and `post j` regions, Post_j over (ins..., s0...,
    v_j...) where s0 is the initial state and v_j the operands of
    `sea.loop.exit j`. Each is one block ending in `sea.yield` of an i1;
    its ops are pure integer ops (every operand and result an integer, no
    memory effect, no region, no `nsw` / `nuw` promise), so it cannot fail.
    A `post` needs an `inv`; at most one per exit, in exit order.

    ```mlir
    } inv {
    ^bb0(%i: i32, %n_: i32):
      %ok = sea.icmp ule, %i, %n_ : i32
      sea.yield %ok
    } post 0 {
    ^bb0(%n_: i32, %i0: i32, %v: i32):
      %ok = sea.icmp eq, %v, %n_ : i32
      sea.yield %ok
    }
    ```

    The interpreter and `sea-inline-loops` ignore the summary;
    `sea-summarize-loops` (`sea-vc --summarize-loops`) replaces the loop
    by it, with its obligations.

    The interpreter runs the op directly. The VC needs it inlined into a
    CFG loop first (`sea-inline-loops`, run by `sea-vc --lower --unroll`);
    otherwise sea-vc refuses it (`vc.loop-unlowered`), and so does the
    first pass of the VC lowering (`lower.loop-op`). sea-unroll,
    sea-split-critical-edges and sea-prune-edges refuse it; sea-lcssa
    refuses a value that would leave a loop on one of its edges.
  }];
  let arguments = (ins Variadic<AnyType>:$iterInit, Variadic<AnyType>:$ins);
  let successors = (successor VariadicSuccessor<AnySuccessor>:$exits);
  // inv: empty without a summary; posts: none without a summary, else one
  // per exit, empty for an exit without Post_j
  let regions = (region MinSizedRegion<1>:$body, MaxSizedRegion<1>:$inv,
                 VariadicRegion<MaxSizedRegion<1>>:$posts);
  let assemblyFormat = [{
    (`iter` `(` $iterInit^ `:` type($iterInit) `)`)?
    (`ins` `(` $ins^ `:` type($ins) `)`)?
    `exits` `[` $exits `]` attr-dict-with-keyword $body
    custom<LoopSummary>($inv, $posts, ref($exits))
  }];
  let hasRegionVerifier = 1;
  let hasVerifier = 1;
  let extraClassDeclaration = [{
    ::mlir::Block &getHead() { return getBody().front(); }
    /// The head's arguments that carry the state (one per `iter`).
    ::mlir::Block::BlockArgListType getStateArgs() {
      return getHead().getArguments().take_front(getIterInit().size());
    }
    /// The head's arguments that stand for the `ins` operands.
    ::mlir::Block::BlockArgListType getInArgs() {
      return getHead().getArguments().drop_front(getIterInit().size());
    }
    /// True if the loop carries a summary (an `inv` region).
    bool hasSummary() { return !getInv().empty(); }
    /// Post_j's region, or null when exit j has none.
    ::mlir::Region *getPost(unsigned j) {
      if (j >= getPosts().size() || getPosts()[j].empty())
        return nullptr;
      return &getPosts()[j];
    }
  }];
}

def Sea_LoopNextOp : Sea_Op<"loop.next", [Pure, Terminator,
                                          HasParent<"LoopOp">]> {
  let summary = "End an iteration of the enclosing sea.loop: the next state";
  let description = [{
    The operands are the next state, with the types of the loop's `iter`
    operands. The next iteration starts at the head with them (and the same
    inputs); its iteration index is one more. A memory operand must be the
    last version on its path (no op before it on the path consumed it).
  }];
  let arguments = (ins Variadic<AnyType>:$values);
  let assemblyFormat = "($values^ `:` type($values))? attr-dict";
  let hasVerifier = 1;
}

def Sea_LoopExitOp : Sea_Op<"loop.exit", [Pure, Terminator,
                                          HasParent<"LoopOp">]> {
  let summary = "Leave the enclosing sea.loop to its exit successor `exit`";
  let description = [{
    Control goes to exit successor `exit` of the enclosing sea.loop, whose
    block arguments get the operands (their types must match). Different
    exits pass different values, so no placeholder values are needed. A
    memory operand must be the last version on its path.

    ```mlir
    sea.loop.exit 1 (%i, %m : i32, !m)
    ```
  }];
  let arguments = (ins ConfinedAttr<I64Attr, [IntNonNegative]>:$exit,
                   Variadic<AnyType>:$values);
  let assemblyFormat =
      "$exit (`(` $values^ `:` type($values) `)`)? attr-dict";
  let hasVerifier = 1;
}

//===----------------------------------------------------------------------===//
// Verification and nondeterminism
//===----------------------------------------------------------------------===//

def Sea_AssumeOp : Sea_Op<"assume"> {
  let summary = "Block executions where the condition is 0";
  let description = [{
    Canonicalization: `assume` of 1 is erased; `assume` of 0 ends its block
    with `sea.unreachable` (the rest of the block is dead), with warning
    fold.assume-false.
  }];
  let arguments = (ins I1:$cond);
  let hasCanonicalizer = 1;
  let assemblyFormat = "$cond attr-dict";
}

def Sea_AssertOp : Sea_Op<"assert"> {
  let summary = "Fail executions where the condition is 0";
  let description = [{
    A failing assert stops the execution. Canonicalization: `assert` of 1
    is erased; `assert` of 0 stays and `sea.halt` follows it (the rest of
    the block is dead), with warning fold.assert-false.
  }];
  let arguments = (ins I1:$cond);
  let hasCanonicalizer = 1;
  let assemblyFormat = "$cond attr-dict";
}

def Sea_CoverOp : Sea_Op<"cover"> {
  let summary = "A cover goal: is this op reached with the condition 1?";
  let description = [{
    Changes nothing: a run goes on whatever the condition, and the safety
    query ignores it (sea-vc prints `covers: ignored=<n>`). Under
    `sea-vc --reach` (kinds `covers`, default) it is a reach target,
    reachable iff some execution reaches the op with every earlier assume
    holding and the condition 1. sea-run prints a `cover:` line for each
    cover a run reaches with the condition 1. Located and named like an
    assert (`loc("name")`). Not erased by dead-code elimination; copied by
    unrolling and by sea.loop inlining; passes that cannot carry it refuse
    it. Not allowed in a sea.func or sea.box.all body (their verifiers
    refuse an op with effects).

    ```mlir
    sea.cover %c loc("pick0")
    ```
  }];
  let arguments = (ins I1:$cond);
  let assemblyFormat = "$cond attr-dict";
}

def Sea_NondetOp : Sea_Op<"nondet", [Sea_NondetSiteOpInterface]> {
  let summary = "A nondeterministic bit-vector or float";
  let description = [{
    Exported 1:1 from a call to a nondet function (`nondet_u32()`, the `nd_*`
    family). `callee` is the original function name and `site` the call-site
    id, unique within the program. The site is the stable name of the value:
    the VC names its constant by it and replay looks it up in the model.
    A copy made by unrolling keeps the site and gets a context, `ctx [3,
    0]` (the iteration indices of its enclosing loops, outermost first;
    VC name `nd.7.3.0`); (site, context) is unique, and the empty context
    prints nothing. Every site op takes the context the same way
    (docs/design/Unroll.md, "Names").

    ```mlir
    %x = sea.nondet "nondet_u32" [3] : i32
    %y = sea.nondet "nondet_u32" [4] ctx [2, 0] : i32
    ```

    A float nondet (`: f32`, `f16`, `bf16`) is any bit pattern of its
    format, NaNs of every payload included (docs/design/FloatingPoint.md,
    5.1); its input and model value are the bits.
  }];
  let arguments = (ins StrAttr:$callee,
                   ConfinedAttr<I64Attr, [IntNonNegative]>:$site,
                   OptionalAttr<ArrayAttr>:$ctx);
  let results = (outs Sea_Value:$result);
  let assemblyFormat =
      "$callee ` ` `[` $site `]` `` custom<SiteContext>($ctx) attr-dict `:` "
      "type($result)";
}

//===----------------------------------------------------------------------===//
// Bit-vector operations
//===----------------------------------------------------------------------===//

// Folding: the pure value ops below (bit-vector ops, icmp, select, casts,
// concat / extract, intrinsics) fold when all operands are constants, to
// their value by evalPureOp (Dialect/Sea/Semantics.h): the folders never
// compute values themselves. Ops with nsw / nuw (promises) fold only
// constants that keep the promise and identities that never wrap;
// identities (`x & 0`, `icmp eq x, x`, ...) take the value of evalPureOp
// with the free operand 0, or return an operand. sea.addr.cmp folds (one
// address, or two constant ones); other address and pointer ops do not,
// nor nondet, memory and struct ops. The dialect materializes folded
// integers as sea.const.

def Sea_ConstOp : Sea_Op<"const", [ConstantLike, Pure,
    DeclareOpInterfaceMethods<InferIntRangeInterface, ["inferResultRanges"]>,
    AllTypesMatch<["value", "result"]>]> {
  let summary = "A bit-vector or float constant";
  let description = [{
    An `IntegerAttr` for an integer, a `FloatAttr` for a float
    (`sea.const 1.5 : f32`); a NaN with a payload is written in MLIR's hex
    form, which keeps its bits (`sea.const 0x7FC00001 : f32`). The value of
    a float constant is its bits (docs/design/FloatingPoint.md, 5.1).
  }];
  let arguments = (ins TypedAttrInterface:$value);
  let results = (outs Sea_Value:$result);
  let assemblyFormat = "$value attr-dict";
  let hasVerifier = 1;
  let hasFolder = 1;
}

class Sea_BinOp<string mnemonic, string smt> :
    Sea_Op<mnemonic, [Pure, SameOperandsAndResultType,
    DeclareOpInterfaceMethods<InferIntRangeInterface, ["inferResultRanges"]>]> {
  let summary = "Bit-vector `" # smt # "`";
  let arguments = (ins Sea_BV:$lhs, Sea_BV:$rhs);
  let results = (outs Sea_BV:$result);
  let assemblyFormat = "$lhs `,` $rhs attr-dict `:` type($result)";
  let hasFolder = 1;
}

// add, sub, mul and shl may carry LLVM's no-wrap flags as promises: `nsw`
// (the signed result fits), `nuw` (the unsigned result fits). The value is
// always the wrapped one; a flag only records the promise. The interpreter
// warns when one is broken; `sea-wrap-flags` turns them into sea.assume /
// sea.assert (or drops them); the VC ignores them (as SeaHorn does).
class Sea_WrapBinOp<string mnemonic, string smt> :
    Sea_Op<mnemonic, [Pure, SameOperandsAndResultType,
    DeclareOpInterfaceMethods<InferIntRangeInterface, ["inferResultRanges"]>]> {
  let summary = "Bit-vector `" # smt # "`, optionally with no-wrap promises";
  let arguments = (ins Sea_BV:$lhs, Sea_BV:$rhs, UnitAttr:$nsw,
                   UnitAttr:$nuw);
  let results = (outs Sea_BV:$result);
  let assemblyFormat = [{
    $lhs `,` $rhs (`nsw` $nsw^)? (`nuw` $nuw^)? attr-dict `:` type($result)
  }];
  // Folds constants only when the promise holds of them, and identities
  // that never wrap (SeaOps.cpp): no promise that can break is dropped.
  let hasFolder = 1;
}

def Sea_AddOp  : Sea_WrapBinOp<"add",  "bvadd">;
def Sea_SubOp  : Sea_WrapBinOp<"sub",  "bvsub">;
def Sea_MulOp  : Sea_WrapBinOp<"mul",  "bvmul">;
def Sea_UDivOp : Sea_BinOp<"udiv", "bvudiv">;
def Sea_SDivOp : Sea_BinOp<"sdiv", "bvsdiv">;
def Sea_URemOp : Sea_BinOp<"urem", "bvurem">;
def Sea_SRemOp : Sea_BinOp<"srem", "bvsrem">;
def Sea_AndOp  : Sea_BinOp<"and",  "bvand">;
def Sea_OrOp   : Sea_BinOp<"or",   "bvor">;
def Sea_XorOp  : Sea_BinOp<"xor",  "bvxor"> {
  // the negation of a comparison with one use is the inverse comparison
  // (SeaOps.cpp, docs/design/FactFolds.md K8)
  let hasCanonicalizer = 1;
}
def Sea_ShlOp  : Sea_WrapBinOp<"shl",  "bvshl">;
def Sea_LShrOp : Sea_BinOp<"lshr", "bvlshr">;
def Sea_AShrOp : Sea_BinOp<"ashr", "bvashr">;

def Sea_ICmpPredicateAttr : I64EnumAttr<"ICmpPredicate", "", [
    I64EnumAttrCase<"eq", 0>,
    I64EnumAttrCase<"ne", 1>,
    I64EnumAttrCase<"slt", 2>,
    I64EnumAttrCase<"sle", 3>,
    I64EnumAttrCase<"sgt", 4>,
    I64EnumAttrCase<"sge", 5>,
    I64EnumAttrCase<"ult", 6>,
    I64EnumAttrCase<"ule", 7>,
    I64EnumAttrCase<"ugt", 8>,
    I64EnumAttrCase<"uge", 9>,
  ]> {
  let cppNamespace = "::sea";
}

def Sea_ICmpOp : Sea_Op<"icmp", [Pure, SameTypeOperands,
    DeclareOpInterfaceMethods<InferIntRangeInterface, ["inferResultRanges"]>]> {
  let summary = "Bit-vector comparison; 1 if it holds, else 0";
  let arguments = (ins Sea_ICmpPredicateAttr:$predicate, Sea_BV:$lhs,
                   Sea_BV:$rhs);
  let results = (outs I1:$result);
  let assemblyFormat =
      "$predicate `,` $lhs `,` $rhs attr-dict `:` type($lhs)";
  // constants, identities, and a comparison of an i1 (or its zext / sext)
  // with a constant: 0, 1, the i1, or its negation `icmp ne x, true`
  // (SeaOps.cpp, docs/design/FactFolds.md K8)
  let hasFolder = 1;
  let hasCanonicalizer = 1;
}

def Sea_SelectOp : Sea_Op<"select", [Pure,
    DeclareOpInterfaceMethods<InferIntRangeInterface, ["inferResultRanges"]>,
    AllTypesMatch<["trueValue", "falseValue", "result"]>]> {
  let summary = "`trueValue` if the condition is 1, else `falseValue`";
  let arguments = (ins I1:$condition, Sea_MoveValue:$trueValue,
                   Sea_MoveValue:$falseValue);
  let results = (outs Sea_MoveValue:$result);
  let assemblyFormat = [{
    $condition `,` $trueValue `,` $falseValue attr-dict `:` type($result)
  }];
  // Folds a constant condition (any type), equal arms, and an i1 select
  // of two constant arms that is its condition (`select c, true, false`).
  let hasFolder = 1;
}

class Sea_CastOp<string mnemonic, string desc> : Sea_Op<mnemonic, [Pure,
    DeclareOpInterfaceMethods<InferIntRangeInterface, ["inferResultRanges"]>]> {
  let summary = desc;
  let arguments = (ins Sea_BV:$input);
  let results = (outs Sea_BV:$result);
  let assemblyFormat = "$input attr-dict `:` type($input) `to` type($result)";
  let hasVerifier = 1;
  let hasFolder = 1;
}

def Sea_ConcatOp : Sea_Op<"concat", [Pure]> {
  let summary = "SMT concat: `hi` above `lo`";
  let description = [{
    The result has width(hi) + width(lo) bits; `lo` is the low part.

    ```mlir
    %w = sea.concat %hi, %lo : i8, i8 -> i16
    ```
  }];
  let arguments = (ins Sea_BV:$hi, Sea_BV:$lo);
  let results = (outs Sea_BV:$result);
  let assemblyFormat = [{
    $hi `,` $lo attr-dict `:` type($hi) `,` type($lo) `->` type($result)
  }];
  let hasVerifier = 1;
  let hasFolder = 1;
}

def Sea_ExtractOp : Sea_Op<"extract", [Pure]> {
  let summary = "SMT extract: the result's width of bits from bit `low`";
  let description = [{
    ```mlir
    %b1 = sea.extract %w[8] : i16 -> i8   // bits 8..15
    ```
  }];
  let arguments = (ins Sea_BV:$input,
                   ConfinedAttr<I64Attr, [IntNonNegative]>:$low);
  let results = (outs Sea_BV:$result);
  let assemblyFormat = [{
    $input `[` $low `]` attr-dict `:` type($input) `->` type($result)
  }];
  let hasVerifier = 1;
  let hasFolder = 1;
}

def Sea_ZExtOp  : Sea_CastOp<"zext", "Zero extension to a wider bit-vector">;
def Sea_SExtOp  : Sea_CastOp<"sext", "Sign extension to a wider bit-vector">;
def Sea_TruncOp : Sea_CastOp<"trunc", "Keep the low bits (narrower result)">;

def Sea_BitcastOp : Sea_Op<"bitcast", [Pure]> {
  let summary = "The same bits as an integer or a float of the same width";
  let description = [{
    Between a float type and the integer type of its width, either way
    (docs/design/FloatingPoint.md, 5.1): the identity on the bits, NaN
    payloads included. Float values reach memory through it: cells are
    integers (D20). A bitcast between two float types (f16 and bf16 have
    one width) or between two integer types is a verifier error.

    ```mlir
    %b = sea.bitcast %x : f32 to i32
    %h = sea.bitcast %i : i16 to bf16
    ```
  }];
  let arguments = (ins Sea_Value:$input);
  let results = (outs Sea_Value:$result);
  let assemblyFormat = "$input attr-dict `:` type($input) `to` type($result)";
  let hasVerifier = 1;
  let hasFolder = 1;
}

//===----------------------------------------------------------------------===//
// Intrinsics: LLVM intrinsics as logical ops. The interpreter executes them
// directly; `sea-expand-intrinsics` rewrites them into the ops above for the
// VC, which refuses them.
//===----------------------------------------------------------------------===//

def Sea_UMinOp : Sea_BinOp<"umin", "unsigned minimum">;
def Sea_UMaxOp : Sea_BinOp<"umax", "unsigned maximum">;
def Sea_SMinOp : Sea_BinOp<"smin", "signed minimum">;
def Sea_SMaxOp : Sea_BinOp<"smax", "signed maximum">;

def Sea_BSwapOp : Sea_Op<"bswap", [Pure, SameOperandsAndResultType]> {
  let summary = "Reverse the bytes (llvm.bswap); the width is a multiple of 16";
  let arguments = (ins Sea_BV:$input);
  let results = (outs Sea_BV:$result);
  let assemblyFormat = "$input attr-dict `:` type($result)";
  let hasVerifier = 1;
  let hasFolder = 1;
}

def Sea_CtPopOp : Sea_Op<"ctpop", [Pure, SameOperandsAndResultType]> {
  let summary = "The number of 1 bits (llvm.ctpop)";
  let arguments = (ins Sea_BV:$input);
  let results = (outs Sea_BV:$result);
  let assemblyFormat = "$input attr-dict `:` type($result)";
  let hasFolder = 1;
}

def Sea_AbsOp : Sea_Op<"abs", [Pure, SameOperandsAndResultType]> {
  let summary = "Absolute value (llvm.abs), optionally with a no-wrap promise";
  let description = [{
    The value is `ite(x <s 0, 0 - x, x)`: the minimal signed value is its
    own absolute value (LLVM's result with `is_int_min_poison` false).

    `nsw` is LLVM's `is_int_min_poison` true: the promise that the input
    is not the minimal signed value, i.e. that `0 - x` does not overflow.
    It is the `nsw` of add / sub / mul / shl (the promise, not the value):
    the value is still the one above, the interpreter warns when the
    promise is broken, `sea-wrap-flags` turns it into a sea.assume /
    sea.assert of `x != INT_MIN` (or drops it), `sea-expand-intrinsics`
    keeps it on the `sea.sub` of the expansion, and with it the op folds
    only a constant other than INT_MIN.
  }];
  let arguments = (ins Sea_BV:$input, UnitAttr:$nsw);
  let results = (outs Sea_BV:$result);
  let assemblyFormat = "$input (`nsw` $nsw^)? attr-dict `:` type($result)";
  let hasVerifier = 1;
  let hasFolder = 1;
}

class Sea_FunnelShiftOp<string mnemonic, string desc> :
    Sea_Op<mnemonic, [Pure, SameOperandsAndResultType]> {
  let summary = desc;
  let description = [{
    The shift amount is taken modulo the width (llvm.fshl / llvm.fshr):
    `fshl` shifts `hi:lo` left and keeps the high half; `fshr` shifts it
    right and keeps the low half.
  }];
  let arguments = (ins Sea_BV:$hi, Sea_BV:$lo, Sea_BV:$shift);
  let results = (outs Sea_BV:$result);
  let assemblyFormat = "$hi `,` $lo `,` $shift attr-dict `:` type($result)";
  let hasFolder = 1;
}

def Sea_FShlOp : Sea_FunnelShiftOp<"fshl", "Funnel shift left">;
def Sea_FShrOp : Sea_FunnelShiftOp<"fshr", "Funnel shift right">;

// Overflow predicates, named and defined as in SMT-LIB 2.7 (bvuaddo, ...).
// Add, sub, neg and div overflow are always expanded by
// sea-expand-intrinsics (solvers expand them eagerly anyway, so one
// expansion serves every solver); mul overflow is encoded natively when the
// solver has it (z3) and expanded otherwise.
class Sea_OverflowOp<string mnemonic, string desc> :
    Sea_Op<mnemonic, [Pure, SameTypeOperands]> {
  let summary = "1 iff " # desc # " overflows (SMT-LIB bv" # mnemonic # ")";
  let description = [{
    1 iff the result of the operation on unbounded integers (unsigned or
    signed reading of the operands) is not representable in the operand
    width. llvm.*.with.overflow is the plain `sea.add` / `sea.sub` /
    `sea.mul` for the value and one of these for the bit.
  }];
  let arguments = (ins Sea_BV:$lhs, Sea_BV:$rhs);
  let results = (outs I1:$result);
  let assemblyFormat = "$lhs `,` $rhs attr-dict `:` type($lhs)";
  let hasFolder = 1;
}

def Sea_UAddOOp : Sea_OverflowOp<"uaddo", "unsigned addition">;
def Sea_SAddOOp : Sea_OverflowOp<"saddo", "signed addition">;
def Sea_USubOOp : Sea_OverflowOp<"usubo", "unsigned subtraction">;
def Sea_SSubOOp : Sea_OverflowOp<"ssubo", "signed subtraction">;
def Sea_UMulOOp : Sea_OverflowOp<"umulo", "unsigned multiplication">;
def Sea_SMulOOp : Sea_OverflowOp<"smulo", "signed multiplication">;
def Sea_SDivOOp : Sea_OverflowOp<"sdivo", "signed division">;

def Sea_NegOOp : Sea_Op<"nego", [Pure]> {
  let summary = "1 iff signed negation overflows (SMT-LIB bvnego)";
  let description = "1 iff the input is the minimal signed value.";
  let arguments = (ins Sea_BV:$input);
  let results = (outs I1:$result);
  let assemblyFormat = "$input attr-dict `:` type($input)";
  let hasFolder = 1;
}

//===----------------------------------------------------------------------===//
// Structs (register aggregates; sea-scalarize-structs lowers them)
//===----------------------------------------------------------------------===//

def Sea_StructCreateOp : Sea_Op<"struct.create", [Pure]> {
  let summary = "A struct from its fields";
  let description = [{
    ```mlir
    %s = sea.struct.create %a, %b : i16, i32 -> !sea.struct<i16, i32>
    ```
  }];
  let arguments = (ins Variadic<Sea_MoveValue>:$fields);
  let results = (outs Sea_Struct:$result);
  let assemblyFormat = [{
    $fields attr-dict `:` qualified(type($fields)) `->` qualified(type($result))
  }];
  let hasVerifier = 1;
}

def Sea_StructNondetOp : Sea_Op<"struct.nondet",
    [Sea_NondetSiteOpInterface]> {
  let summary = "A struct with nondeterministic fields";
  let description = [{
    The explicit nondet initialization of a struct (LLVM's `insertvalue
    undef, ...` idiom maps here: sea has no undef). Its value is one
    nondeterministic bit-vector, the concatenation of the struct's integer,
    float (their bits) and address leaves in leaf order (the first leaf in
    the low bits); its
    pointer leaves are null (no nondet pointers before placement). `site`
    names that bit-vector as for `sea.nondet`: the replay input `site=v` and
    the VC constant `nd.<site>`.

    ```mlir
    %s = sea.struct.nondet "undef" [4] : !sea.struct<i16, i32>
    ```
  }];
  let arguments = (ins StrAttr:$callee,
                   ConfinedAttr<I64Attr, [IntNonNegative]>:$site,
                   OptionalAttr<ArrayAttr>:$ctx);
  let results = (outs Sea_Struct:$result);
  let assemblyFormat =
      "$callee ` ` `[` $site `]` `` custom<SiteContext>($ctx) attr-dict `:` "
      "qualified(type($result))";
  let extraClassDeclaration = [{
    /// Width of the nondet bit-vector: the sum of the widths of the
    /// integer, float and address leaves (0 if there are none).
    unsigned getBitsWidth();
  }];
}

def Sea_StructExtractOp : Sea_Op<"struct.extract", [Pure]> {
  let summary = "Field `index` of a struct";
  let description = [{
    ```mlir
    %b = sea.struct.extract %s[1] : !sea.struct<i16, i32> -> i32
    ```
  }];
  let arguments = (ins Sea_Struct:$input,
                   ConfinedAttr<I64Attr, [IntNonNegative]>:$index);
  let results = (outs Sea_MoveValue:$result);
  let assemblyFormat = [{
    $input `[` $index `]` attr-dict `:` qualified(type($input)) `->`
    qualified(type($result))
  }];
  let hasVerifier = 1;
}

def Sea_StructInsertOp : Sea_Op<"struct.insert", [Pure,
    AllTypesMatch<["input", "result"]>]> {
  let summary = "A struct with field `index` replaced";
  let description = [{
    ```mlir
    %t = sea.struct.insert %v, %s[1] : i32 into !sea.struct<i16, i32>
    ```
  }];
  let arguments = (ins Sea_MoveValue:$value, Sea_Struct:$input,
                   ConfinedAttr<I64Attr, [IntNonNegative]>:$index);
  let results = (outs Sea_Struct:$result);
  let assemblyFormat = [{
    $value `,` $input `[` $index `]` attr-dict `:` qualified(type($value))
    `into` qualified(type($input))
  }];
  let hasVerifier = 1;
}

//===----------------------------------------------------------------------===//
// Addresses
//===----------------------------------------------------------------------===//

def Sea_AddrAddOp : Sea_Op<"addr.add", [Pure,
    AllTypesMatch<["addr", "result"]>]> {
  let summary = "Address plus an offset in address units (mod 2^width)";
  let arguments = (ins Sea_Addr:$addr, Sea_BV:$offset);
  let results = (outs Sea_Addr:$result);
  let assemblyFormat =
      "$addr `,` $offset attr-dict `:` qualified(type($addr)) `,` qualified(type($offset))";
  let hasVerifier = 1;
}

def Sea_AddrDiffOp : Sea_Op<"addr.diff", [Pure, SameTypeOperands]> {
  let summary = "Difference of two addresses in units (mod 2^width)";
  let arguments = (ins Sea_Addr:$lhs, Sea_Addr:$rhs);
  let results = (outs Sea_BV:$result);
  let assemblyFormat = "$lhs `,` $rhs attr-dict `:` qualified(type($lhs)) `->` qualified(type($result))";
  let hasVerifier = 1;
}

def Sea_AddrCmpOp : Sea_Op<"addr.cmp", [Pure, SameTypeOperands]> {
  let summary = "Address comparison; 1 if it holds, else 0";
  let arguments = (ins Sea_ICmpPredicateAttr:$predicate, Sea_Addr:$lhs,
                   Sea_Addr:$rhs);
  let results = (outs I1:$result);
  let assemblyFormat =
      "$predicate `,` $lhs `,` $rhs attr-dict `:` qualified(type($lhs))";
  // an i1, not an address: folds when the operands are one value or both
  // constant addresses (SeaOps.cpp)
  let hasFolder = 1;
}

def Sea_AddrToIntOp : Sea_Op<"addr.to_int", [Pure]> {
  let summary = "The bits of an address (an escape: ptrtoint)";
  let arguments = (ins Sea_Addr:$addr);
  let results = (outs Sea_BV:$result);
  let assemblyFormat = "$addr attr-dict `:` qualified(type($addr)) `to` qualified(type($result))";
  let hasVerifier = 1;
}

def Sea_AddrFromIntOp : Sea_Op<"addr.from_int", [Pure]> {
  let summary = "The address with the given bits (an escape: inttoptr)";
  let arguments = (ins Sea_BV:$value);
  let results = (outs Sea_Addr:$result);
  let assemblyFormat = "$value attr-dict `:` qualified(type($value)) `to` qualified(type($result))";
  let hasVerifier = 1;
}

def Sea_AddrFromBitsOp : Sea_Op<"addr.from_bits", [Pure]> {
  let summary = "An address reassembled from its own stored bits";
  let description = [{
    The address with the given bits, as addr.from_int, but not an escape:
    the bits are the address's own, stored and read back cell by cell
    (sea-split-wide-access reassembles a pointer load so). Its metadata
    (offset, size: the fat-pointer companions) is in the companion
    memories at the load's address, so the pointer is reconstructed, not
    made from an integer (docs/design/PtrSort.md, D2). So
    it does not make a program address mode (--ptr-mode).
  }];
  let arguments = (ins Sea_BV:$value);
  let results = (outs Sea_Addr:$result);
  let assemblyFormat = "$value attr-dict `:` qualified(type($value)) `to` qualified(type($result))";
  let hasVerifier = 1;
}

def Sea_AddrToBitsOp : Sea_Op<"addr.to_bits", [Pure]> {
  let summary = "The bits of an address, to be stored cell by cell";
  let description = [{
    The bits of an address, as addr.to_int, but not an escape: the value
    goes to memory, split into cells, and its metadata to the companion
    memories at the store's address (sea-split-wide-access splits a pointer
    store so). The inverse of addr.from_bits.
  }];
  let arguments = (ins Sea_Addr:$addr);
  let results = (outs Sea_BV:$result);
  let assemblyFormat = "$addr attr-dict `:` qualified(type($addr)) `to` qualified(type($result))";
  let hasVerifier = 1;
}

//===----------------------------------------------------------------------===//
// Memory (see docs/design/Memory.md)
//===----------------------------------------------------------------------===//

def Sea_MemConstOp : Sea_Op<"mem.const", [
    TypesMatchWith<"value is a cell", "result", "value",
                   "::llvm::cast<::sea::MemType>($_self).getCell()">]> {
  let summary = "A memory whose every cell holds `value`";
  let description = [{
    Shadow memories start this way (an empty set of modified objects is an
    all-zero shadow).

    `shadow` starts a shadow memory: metadata about the program's objects or
    addresses (tags, owners, counters; sea-lower-tracking's modification
    flags), not program data. Every version of its Mem-SSA chain is a
    shadow memory. Contract (docs/design/ShadowMemories.md):

    - Its cells hold ordinary values: asserts, branches and data may depend
      on them.
    - Its accesses (load, store, memset, memmove, memhavoc, mem.fill) are no
      program accesses: `sea-run` checks no bounds, null or liveness of them
      (a key outside its object is a key; `interp.shadow-outside: <n>`
      counts such accesses), the VC states no A-INB condition for them and
      does not count them in `seam.premises`, `sea-vc --check-inb` puts no
      check before them, and SeaM applies no premise rule (A-SEP, A-NULL)
      to them (docs/design/SeaM-null.md, "Shadow memories").
    - Keys: on a pointer-indexed memory the pointer's (object, offset); the
      cells of an access of k units from p are (object, offset(p) + j),
      offsets not wrapping (a cell past offset 2^w - 1 is a cell of the same
      object that no pointer reaches directly). On an address-indexed memory
      the address, modulo 2^w.
    - The VC keys a pointer-indexed shadow memory the same way, with no
      premise: sea-lower-shadow gives it pair keys (`sea.shadow.key`, the
      object's base address above a (w + 1)-bit offset), unless every
      access is a single-cell load or store at a `sea.ptr.base` (the
      per-object form, sea-lower-tracking's: its keys are the objects'
      own bases). A key through a pointer loaded from memory takes its
      object from the fat-pointer metadata (ptr-meta-intact, reported when
      the program can break it). Per-byte metadata of K objects in one
      shadow memory costs what one memory per object costs
      (shadow.key-apart, shadow.key-index), and a same-object read
      compares offsets (shadow.key-in, shadow.key-eq), and a read through a
      copy keeps a pair key of the source object (shadow.key-copy).
    - Refused (sea-lower-shadow): a pair key that may come from
      `sea.ptr.from_int` of a value other than 0 (`shadow.key-from-int`:
      for integer keys use an address-indexed shadow memory), and tracking
      of a pair-keyed memory (`shadow.tracked`).
    - Refused (sea-verify-shadow, and `sea-run` before a run): a memory value
      that may be a shadow memory on one path and a data memory on another
      (`shadow.mixed-chain`), a memmove between a shadow and a data memory
      (`shadow.memmove-mixed`), a pointer or address in a shadow cell
      (`shadow.pointer-cell`).

    `sea.mem.nondet ... shadow` starts a shadow memory with arbitrary
    cells under the same contract (sea-summarize-loops havocs a shadow
    memory with it).

    For metadata over integer indices use an address-indexed shadow memory;
    for a cell wider than a byte at every address use the `keyed` layout
    with `shadow`. A `keyed` memory without `shadow` is a data memory.

    Not Pure: the result is an allocation (a new buffer of the in-place
    interpreter, the head of its own Mem-SSA chain). Two mem.const ops with
    the same value must stay two memories: merged (cse), both chains would
    be consumed `inplace` from one buffer. Unused, it is trivially dead.

    ```mlir
    %s = sea.mem.const %zero shadow : !sea.mem<!sea.ptr<64>, i8>
    ```
  }];
  let arguments = (ins Sea_BV:$value, UnitAttr:$shadow);
  let results = (outs Res<Sea_Mem, "", [MemAlloc<DefaultResource>]>:$result);
  let assemblyFormat =
      "$value (`shadow` $shadow^)? attr-dict `:` qualified(type($result))";
}

def Sea_MemNondetOp : Sea_Op<"mem.nondet", [Sea_NondetSiteOpInterface]> {
  let summary = "Unconstrained initial contents of a memory region";
  let description = [{
    `site` is the replay key, unique per program together with the sites of
    `sea.nondet` and `sea.memhavoc`.

    `shadow` starts a shadow memory with arbitrary contents: an arbitrary
    total map from keys to cells, every key (any object and offset of a
    pointer-indexed memory, every address of an address-indexed one), under
    the contract of `sea.mem.const ... shadow` (no bounds, null or liveness
    check of its accesses, no A-INB condition, no `--check-inb` check;
    docs/design/ShadowMemories.md, section 11). sea-summarize-loops makes
    one for the fresh value of a shadow memory in a loop's state. Refused:
    `sea-erase-mem-ssa` (`erase-mem-ssa.unsupported`),
    `sea-instantiate-assumes` (`instances.memory-form`), sea-seam-export.

    ```mlir
    %m = sea.mem.nondet "heap" [4] : !sea.mem<!sea.addr<64>, i8>
    %s = sea.mem.nondet "tags" [5] shadow : !sea.mem<!sea.ptr<64>, i8>
    ```
  }];
  let arguments = (ins StrAttr:$name,
                   ConfinedAttr<I64Attr, [IntNonNegative]>:$site,
                   OptionalAttr<ArrayAttr>:$ctx, UnitAttr:$shadow);
  let results = (outs Sea_Mem:$result);
  let assemblyFormat =
      "$name ` ` `[` $site `]` `` custom<SiteContext>($ctx) "
      "(`shadow` $shadow^)? attr-dict `:` qualified(type($result))";
}

def Sea_LoadOp : Sea_Op<"load", [Pure, Sea_AddrIndexes<"mem", "addr">]> {
  let summary = "Read the cell at an address";
  let description = [{
    The result is an integer, address or pointer whose width is a multiple k
    of the cell width: it is made of the k cells from `addr` on,
    little-endian (the cell at `addr` holds the low bits). On a keyed
    memory k is 1: an access is one whole cell. Reading an earlier version
    is allowed (see Memory.md).

    `align` (here and on store, memset, memmove; memmove also `src_align`)
    is LLVM's: a promise, in bytes, that the address is a multiple of it.
    No op's value depends on it; the interpreter reports a broken one
    (interp.align-promise); a pass may drop it.

    Canonicalization: a load of an integer from the memory a `sea.store`
    returns, at the same SSA address and of the stored value's type, is
    that value (no alias reasoning; pointer and address values are not
    forwarded, nor an access wider than the address space, which wraps
    over its own cells), unless the load may read a cell that an in-place
    consumer of the store's result wrote before it (below).

    Clobbers (both rules): a consumer of the memory read (any user but a
    load, is_modified, print.mem or memmove source) that may execute
    before the load (before it in its block or in a block that reaches
    the load's) keeps the load, unless it provably writes none of the
    load's cells: a store, memset, memmove destination, memhavoc or
    mem.fill of constant extent whose address is the load's SSA root plus
    a constant offset (addr.add, ptr.add, ptr.index of constants), or a
    constant address when the load's is one too (sea.segment,
    addr.from_int of a constant), with a range disjoint from the load's
    modulo 2^w. A root that is not a constant counts only if its
    definition properly dominates that of the memory read (so it has one
    value over every run of the consumers that can precede the load; in a
    loop, a consumer may run in an earlier iteration, when the root had
    another value): always so for the store's result, whose store has the
    load's address. Such a consumer's own consumers are checked the same way,
    and so are those of the block argument a branch passes the memory to
    (a branch writes nothing). Otherwise the in-place interpreter would
    read what the consumer wrote, a broken Mem-SSA no-clobber claim that
    the replay reports (no-clobber-violated) and a fold would hide.

    Folder: an integer load of a `sea.mem.const %v` of a constant %v is that
    constant repeated once per cell. A non-constant %v stays a load, for one
    cell too: %v may carry a pointer's bits (`sea.addr.to_bits`), and the
    fold would hand them to a `sea.addr.from_bits` of the load. Only an address-indexed
    memory of exact or keyed layout: an abstract load checks memory safety
    (null, freed, out of bounds) and a word-layout load its alignment or
    match, which the interpreter reports and a fold would erase; nor a load
    with a promise the paranoid jobs assert (`align` above 1, a flagged
    sea.ptr.index on the address chain sea-check-ptr-index follows; a
    promise reached through other ops (addr.to_int / from_int, memory) is
    not kept, and the interpreter's interp.ptr-index-promise at such a load
    goes with the fold); nor a load that a consumer of the
    `sea.mem.const` may clobber (above). Data and shadow memories alike
    (the interpreter reads the value from every cell of either).
  }];
  let arguments = (ins Sea_Mem:$mem, Sea_Index:$addr,
                   OptionalAttr<ConfinedAttr<I64Attr, [IntPositive]>>:$align);
  let results = (outs Sea_BVOrAddr:$result);
  let hasCanonicalizer = 1;
  let hasFolder = 1;
  let assemblyFormat =
      "$mem `[` $addr `]` (`align` $align^)? attr-dict `:` qualified(type($mem)) `->` qualified(type($result))";
  let hasVerifier = 1;
}

class Sea_MemUpdateOp<string mnemonic, list<Trait> traits = []> :
    Sea_Op<mnemonic, !listconcat([AllTypesMatch<["mem", "result"]>,
                                  Sea_AddrIndexes<"mem", "addr">], traits)> {
  let results = (outs Sea_Mem:$result);
}

def Sea_StoreOp : Sea_MemUpdateOp<"store"> {
  let summary = "Write a value: m[addr + i := cell i of value]";
  let description = [{
    The value's width is a multiple k of the cell width (k = 1 on a keyed
    memory); it is written to the k cells from `addr` on, little-endian.
    Returns a new version. With
    `inplace`, promises that `mem` is dead
    afterwards, so the new version may reuse its storage (the interpreter
    accepts only in-place memory updates).
  }];
  let arguments = (ins Sea_Mem:$mem, Sea_Index:$addr, Sea_BVOrAddr:$value,
                   UnitAttr:$inplace, OptionalAttr<ConfinedAttr<I64Attr, [IntPositive]>>:$align,
                   UnitAttr:$tracked);
  let assemblyFormat = [{
    $mem `[` $addr `]` `,` $value (`inplace` $inplace^)? (`align` $align^)?
    (`tracked` $tracked^)? attr-dict `:`
    qualified(type($mem)) `,` qualified(type($value))
  }];
  let hasVerifier = 1;
}

def Sea_MemSetOp : Sea_MemUpdateOp<"memset", [
    Sea_LenOf<"mem", "len">,
    TypesMatchWith<"value is one index unit", "mem", "value",
                   "::llvm::cast<::sea::MemType>($_self).getUnitType()">]> {
  let summary = "Set `len` index units from `addr` to a unit value";
  let description = [{
    `value` is one index unit (an i8 for byte-addressed memory), as LLVM's
    memset; in a word layout each k-byte cell becomes k copies of it, and
    `len` (bytes) must cover whole cells. A keyed cell wider than i8 (an
    i16 shadow plane) gets the byte repeated across it, and a value of the
    cell's width is a type error: write such a cell with `sea.box.set` and
    a constant body.
  }];
  let arguments = (ins Sea_Mem:$mem, Sea_Index:$addr, Sea_BV:$value,
                   Sea_BV:$len, UnitAttr:$inplace, OptionalAttr<ConfinedAttr<I64Attr, [IntPositive]>>:$align,
                   UnitAttr:$tracked);
  let assemblyFormat = [{
    $mem `[` $addr `]` `,` $value `,` $len (`inplace` $inplace^)?
    (`align` $align^)? (`tracked` $tracked^)? attr-dict
    `:` qualified(type($mem))
  }];
  let hasVerifier = 1;
}

def Sea_MemMoveOp : Sea_MemUpdateOp<"memmove", [
    AllTypesMatch<["mem", "src"]>, Sea_AddrIndexes<"mem", "srcAddr">,
    Sea_LenOf<"mem", "len">]> {
  let summary = "Copy `len` cells from `src` at `srcAddr` to `mem` at `addr`";
  let description = [{
    Reads `src` as it was before the op, so overlap is harmless; `src` may
    be the same version as `mem` or another region of the same type.
    `src` may also be an earlier version, one already consumed (optimized
    Mem-SSA, as for sea.load; Memory.md, "Loads of a version after its
    consumer"): the VC reads that version, the in-place interpreter the
    current contents (warning interp.memmove-earlier-version), and they
    agree when the source range was not overwritten since.
  }];
  let arguments = (ins Sea_Mem:$mem, Sea_Index:$addr, Sea_Mem:$src,
                   Sea_Index:$srcAddr, Sea_BV:$len, UnitAttr:$inplace,
                   OptionalAttr<ConfinedAttr<I64Attr, [IntPositive]>>:$align, OptionalAttr<ConfinedAttr<I64Attr, [IntPositive]>>:$src_align,
                   UnitAttr:$tracked);
  let assemblyFormat = [{
    $mem `[` $addr `]` `,` $src `[` $srcAddr `]` `,` $len
    (`inplace` $inplace^)? (`align` $align^)? (`src_align` $src_align^)?
    (`tracked` $tracked^)? attr-dict `:` qualified(type($mem))
  }];
  let hasVerifier = 1;
}

def Sea_MemHavocOp : Sea_MemUpdateOp<"memhavoc",
    [Sea_LenOf<"mem", "len">, Sea_NondetSiteOpInterface]> {
  let summary = "Make `len` cells from `addr` nondeterministic";
  let description = [{
    Only the range changes. `site` is the replay key (shared with the other
    nondet sites).
  }];
  let arguments = (ins Sea_Mem:$mem, Sea_Index:$addr, Sea_BV:$len,
                   ConfinedAttr<I64Attr, [IntNonNegative]>:$site,
                   UnitAttr:$inplace, UnitAttr:$tracked,
                   OptionalAttr<ArrayAttr>:$ctx);
  let assemblyFormat = [{
    $mem `[` $addr `]` `,` $len ` ` `[` $site `]` `` custom<SiteContext>($ctx)
    (`inplace` $inplace^)?
    (`tracked` $tracked^)? attr-dict `:` qualified(type($mem))
  }];
  let hasVerifier = 1;
}

def Sea_MemFillOp : Sea_MemUpdateOp<"mem.fill"> {
  let summary = "Write constant cells from `addr`: a memcpy from constant data";
  let description = [{
    Cell `k` of `data` (a 1-D dense integer attribute of the memory's cell
    type, at least one cell) is written at `addr + k * c`, where `c` is the
    number of index units per cell (1 for the exact and keyed layouts, k
    for k-byte words): the cells are consecutive. It models data preloaded
    into memory, such as an LLVM global initializer; it is not a memset,
    which repeats one value. The cells written must fit the index space
    (`N * c < 2^w`). `inplace` and `tracked` are those of the other
    updates (a tracked fill marks the object of `addr` as modified).

    The VC lowering expands it into one store per cell
    (`sea-expand-mem-fill`, after `sea-widen-memory`, which packs the bytes
    of a fill on a widened memory into words), except under `sea-vc
    --seam`, where a fill of a byte memory stays and is encoded as the
    `mfill` term; docs/design/MemFill.md.

    ```mlir
    %m1 = sea.mem.fill %m0[%p], dense<[1, 2, 3]> : tensor<3xi8> inplace : !sea.mem<!sea.ptr<64>, i8>
    ```
  }];
  let arguments = (ins Sea_Mem:$mem, Sea_Index:$addr,
                   AnyIntElementsAttr:$data, UnitAttr:$inplace,
                   UnitAttr:$tracked);
  let assemblyFormat = [{
    $mem `[` $addr `]` `,` $data (`inplace` $inplace^)? (`tracked` $tracked^)?
    attr-dict `:` qualified(type($mem))
  }];
  let hasVerifier = 1;
  let extraClassDeclaration = [{
    /// The number of cells written.
    uint64_t getNumCells() { return getData().getNumElements(); }
  }];
}

//===----------------------------------------------------------------------===//
// Modification tracking (abstract level). A memory value is its contents
// plus the set of objects that `tracked` updates wrote to (initially
// empty). The tracked region is static: sea.tracking_on / tracking_off
// markers sit at positions every execution passes (they dominate the
// exit), and sea-apply-tracking turns them into `tracked` on the updates
// between them (an update in that region: store, memset, memmove,
// memhavoc).
//===----------------------------------------------------------------------===//

def Sea_IsModifiedOp : Sea_Op<"mem.is_modified", [Pure,
    Sea_AddrIndexes<"mem", "ptr">]> {
  let summary = "1 if a tracked update wrote to `ptr`'s object";
  let description = [{
    A property of the object (as SeaHorn's sea_is_modified): any byte of it,
    since the start of tracking or its last sea.mem.reset_modified.
    `mem` may be an earlier version (Memory.md, "Loads of a version after
    its consumer"): the VC reads that version, the in-place interpreter the
    current modification set (warning interp.is-modified-earlier-version),
    and they agree when no tracked update or reset changed the object's
    bit since.
  }];
  let arguments = (ins Sea_Mem:$mem, Sea_Ptr:$ptr);
  let results = (outs I1:$result);
  let assemblyFormat =
      "$mem `[` $ptr `]` attr-dict `:` qualified(type($mem))";
}

def Sea_ResetModifiedOp : Sea_MemUpdateOp<"mem.reset_modified"> {
  let summary = "Forget that `ptr`'s object was modified";
  let arguments = (ins Sea_Mem:$mem, Sea_Ptr:$addr, UnitAttr:$inplace);
  let assemblyFormat = [{
    $mem `[` $addr `]` (`inplace` $inplace^)? attr-dict `:`
    qualified(type($mem))
  }];
}

def Sea_TrackingOnOp : Sea_Op<"tracking_on"> {
  let summary = "Marker: tracked updates start here (sea-apply-tracking)";
  let assemblyFormat = "attr-dict";
}

def Sea_TrackingOffOp : Sea_Op<"tracking_off"> {
  let summary = "Marker: tracked updates stop here (sea-apply-tracking)";
  let assemblyFormat = "attr-dict";
}


//===----------------------------------------------------------------------===//
// Abstract pointers and allocation (docs/design/Memory-Step2.md)
//===----------------------------------------------------------------------===//

class Sea_AllocOp<string mnemonic, string what>
    : Sea_Op<mnemonic, [Sea_NondetSiteOpInterface]> {
  let summary = "Allocate a new " # what # " object";
  let description = [{
    Each execution creates a new object of `size` units, aligned to
    `align`. `site` is unique per program (shared with the nondet sites)
    and names the object in the segment map and in traces. `label` (a
    producer's name for the object: a source variable, "malloc at
    foo.c:12") is shown in the counterexample object table
    (docs/design/Print.md); sea-place-static copies it to the segment.
  }];
  let arguments = (ins Sea_BV:$size,
                   ConfinedAttr<I64Attr, [IntPositive]>:$align,
                   ConfinedAttr<I64Attr, [IntNonNegative]>:$site,
                   OptionalAttr<StrAttr>:$label, OptionalAttr<ArrayAttr>:$ctx);
  let results = (outs Sea_Ptr:$result);
  let assemblyFormat = [{
    $size `align` $align ` ` `[` $site `]` `` custom<SiteContext>($ctx)
    (`label` $label^)? attr-dict `:` type($size) `->`
    qualified(type($result))
  }];
  let hasVerifier = 1;
}

def Sea_AllocaOp : Sea_AllocOp<"alloca", "stack">;
def Sea_MallocOp : Sea_AllocOp<"malloc", "heap">;

def Sea_GlobalOp : Sea_Op<"global", [Pure, Sea_GlobalObjectOpInterface]> {
  let summary = "The object of a global variable";
  let description = [{
    Every use of the same `name` denotes the same object; `size` and `align`
    must agree between uses.

    ```mlir
    %g = sea.global @counter size 4 align 4 : !sea.ptr<64>
    ```
  }];
  let arguments = (ins FlatSymbolRefAttr:$name,
                   ConfinedAttr<I64Attr, [IntNonNegative]>:$size,
                   ConfinedAttr<I64Attr, [IntPositive]>:$align,
                   OptionalAttr<StrAttr>:$label);
  let results = (outs Sea_Ptr:$result);
  let assemblyFormat = [{
    $name `size` $size `align` $align (`label` $label^)? attr-dict `:` qualified(type($result))
  }];
}

def Sea_FuncAddrOp : Sea_Op<"func_addr", [Pure,
    DeclareOpInterfaceMethods<SymbolUserOpInterface>]> {
  let summary = "The address of a function (a size-0 object)";
  let description = [{
    Unique per function, comparable and storable. The name is a program
    function's (a C function's) and need not resolve; naming a `sea.func`
    (a macro, which is no object) is an error.
  }];
  let arguments = (ins FlatSymbolRefAttr:$name);
  let results = (outs Sea_Ptr:$result);
  let assemblyFormat = "$name attr-dict `:` qualified(type($result))";
}

def Sea_FreeOp : Sea_Op<"free"> {
  let summary = "End the lifetime of a heap object";
  let arguments = (ins Sea_Ptr:$ptr);
  let assemblyFormat = "$ptr attr-dict `:` qualified(type($ptr))";
}

def Sea_PtrAddOp : Sea_Op<"ptr.add", [Pure,
    AllTypesMatch<["ptr", "result"]>]> {
  let summary = "Pointer plus an offset in units (same object)";
  let arguments = (ins Sea_Ptr:$ptr, Sea_BV:$offset);
  let results = (outs Sea_Ptr:$result);
  let assemblyFormat = [{
    $ptr `,` $offset attr-dict `:` qualified(type($ptr)) `,` type($offset)
  }];
  let hasVerifier = 1;
}

def Sea_PtrIndexOp : Sea_Op<"ptr.index", [Pure,
    AllTypesMatch<["base", "result"]>]> {
  let summary = "GEP-style pointer arithmetic: base + sum sext(i_k)*s_k + c";
  let description = [{
    `%q = sea.ptr.index %p [%i, %j] strides [24, -4] offset 80 inbounds
          : !sea.ptr<64>, i64, i32`

    The value (total, modular; the flags never change it):
    `q = p + sext(i_1)*s_1 + ... + sext(i_m)*s_m + c (mod 2^n)`, n the
    base's width. The base is a pointer (`!sea.ptr`) or, after placement, an
    address (`!sea.addr`). An index narrower than n is sign-extended (GEP).
    The strides and the offset c are n-bit two's complement values, written
    as their sign-extension to 64 bits (one spelling per value). Pointer
    arithmetic is explicit (docs/design/PtrIndex.md): a consumer reads the
    structure from the op, never rediscovers it from integer arithmetic.

    Flags: trusted front-end promises, LLVM's GEP no-wrap flags, in their
    order-free form (PtrIndex.md section 1; `inbounds` implies `nusw`):
    - P1: each product `sext(i_k) * s_k` fits in n signed bits;
    - P2: the total offset O = sum + c fits in n signed bits;
    - P3: `p + O` (unsigned plus signed) is in [0, 2^n), no wrap above or
      below zero.
    `nuw`: P1-P3 with unsigned products, offset and sum. Like `align`, no
    value depends on them, a pass may drop them. In LLVM a broken flag
    makes the GEP poison, UB only when the pointer is used: the promise is a
    fact at an access, not at the op. The interpreter warns
    (`interp.ptr-index-promise`) when an executed access (a load, a store,
    a memset / memmove of nonzero length) has an address that comes from an
    op whose promise is broken.

    Every stride is nonzero. The index list may be empty: a constant-only
    GEP with a promise (`&t->count` inbounds, PtrIndex.md rev 7, A5); without
    a flag, a constant-only GEP is `sea.ptr.add` / `sea.addr.add`.
  }];
  let arguments = (ins Sea_Index:$base, Variadic<Sea_BV>:$indices,
                   DenseI64ArrayAttr:$strides, I64Attr:$offset,
                   UnitAttr:$inbounds, UnitAttr:$nusw, UnitAttr:$nuw);
  let results = (outs Sea_Index:$result);
  let assemblyFormat = [{
    $base `[` $indices `]` `strides` $strides `offset` $offset
    (`inbounds` $inbounds^)? (`nusw` $nusw^)? (`nuw` $nuw^)?
    attr-dict `:` qualified(type($base)) (`,` type($indices)^)?
  }];
  let hasVerifier = 1;
}

def Sea_PtrDiffOp : Sea_Op<"ptr.diff", [Pure, SameTypeOperands]> {
  let summary = "Offset difference of two pointers into the same object";
  let arguments = (ins Sea_Ptr:$lhs, Sea_Ptr:$rhs);
  let results = (outs Sea_BV:$result);
  let assemblyFormat = [{
    $lhs `,` $rhs attr-dict `:` qualified(type($lhs)) `->` type($result)
  }];
  let hasVerifier = 1;
}

def Sea_PtrCmpOp : Sea_Op<"ptr.cmp", [Pure, SameTypeOperands]> {
  let summary = "Pointer comparison; 1 if it holds, else 0";
  let description = [{
    `eq` and `ne` compare any pointers; ordered predicates compare the
    addresses (ADDR in the VC, after placement) of pointers into the same
    object (else UB; the interpreter stops). Before placement the
    interpreter orders them by offset, as any placement that keeps the
    object off address 0 and 2^(w-1) does (offsets read as signed;
    outside the object it warns `interp.ptr-cmp-outside`).
  }];
  let arguments = (ins Sea_ICmpPredicateAttr:$predicate, Sea_Ptr:$lhs,
                   Sea_Ptr:$rhs);
  let results = (outs I1:$result);
  let assemblyFormat = [{
    $predicate `,` $lhs `,` $rhs attr-dict `:` qualified(type($lhs))
  }];
}

def Sea_PtrBaseOp : Sea_Op<"ptr.base", [Pure, SameOperandsAndResultType]> {
  let summary = "The pointer to the start of a pointer's object";
  let description = [{
    Same object, offset 0 (`to_base_ptr`); the base of null is null.
    Per-object metadata is keyed by it: `is_modified` of an object is the
    query at `sea.ptr.base %p`.
  }];
  let arguments = (ins Sea_Ptr:$ptr);
  let results = (outs Sea_Ptr:$result);
  let assemblyFormat = "$ptr attr-dict `:` qualified(type($ptr))";
}

def Sea_PtrDereferenceableOp : Sea_Op<"ptr.dereferenceable", [Pure]> {
  let summary = "1 if the `len` bytes from `ptr` lie in its object";
  let description = [{
    Spatial: `ptr` is not null and offset <= size and len <= size - offset
    (no wrap), with the size of `ptr`'s object; whether the object is still
    alive is not part of it (temporal safety is separate). SeaHorn's
    `sea.is_dereferenceable` (fat pointers: 0 <= offset and offset + len <=
    size). `len` has the pointer width.
  }];
  let arguments = (ins Sea_Ptr:$ptr, Sea_BV:$len);
  let results = (outs I1:$result);
  let assemblyFormat = [{
    $ptr `,` $len attr-dict `:` qualified(type($ptr)) `,` type($len)
  }];
  let hasVerifier = 1;
}

def Sea_PtrNondetOp : Sea_Op<"ptr.nondet", [Sea_NondetSiteOpInterface]> {
  let summary = "A pointer value that can never be dereferenced";
  let description = [{
    Each execution makes a fresh opaque object of size 0 (named
    nondet.<site>): the pointer is not null, equals no other object's
    pointers, and no access of positive length through it is in bounds
    (sea.ptr.dereferenceable is 0 for every len > 0; for len 0 it is 1, by
    the general rule). Harnesses use it to mark fields that
    must never be dereferenced (SeaHorn's nd_* functions returning
    pointers). `site` is unique with the other nondet sites.
  }];
  let arguments = (ins StrAttr:$name,
                   ConfinedAttr<I64Attr, [IntNonNegative]>:$site,
                   OptionalAttr<ArrayAttr>:$ctx);
  let results = (outs Sea_Ptr:$result);
  let assemblyFormat =
      "$name ` ` `[` $site `]` `` custom<SiteContext>($ctx) attr-dict `:` "
      "qualified(type($result))";
}

def Sea_ShadowKeyOp : Sea_Op<"shadow.key", [Pure]> {
  let summary = "The key of a shadow cell: an object's base and an offset";
  let description = [{
    `base` is a pointer to the start of an object (or its address after
    placement), `offset` a (w + 1)-bit offset in it; the result is the key
    of that cell of a pair-form shadow memory (docs/design/
    ShadowMemories.md). Placed: concat(address of `base`, `offset`), 2w + 1
    bits. Abstract (the interpreter): (object of `base`) << (w + 1) |
    `offset`. Made by sea-lower-shadow from an access's pointer p as
    `sea.shadow.key (sea.ptr.base p), zext(sea.ptr.diff p, base)`, and by
    the passes that step through cells (offset + k). The key is not an
    address: it is never dereferenced or turned into a pointer, so it is no
    provenance escape in opaque pointer mode.

    Preconditions, which sea-lower-shadow's keys meet: `base` is the start
    of its object, and a step through the cells of a key (a multi-cell
    access or a range from it) stays in the w + 1 offset bits. `sea-run`
    refuses a program that breaks one (an error, not a run): an abstract
    (`!sea.ptr`) base with a nonzero offset (an `!sea.addr` base is not
    checked), and a step that carries out of the offset bits. The VC checks
    neither: it computes concat(address of `base`, `offset`) for any base
    and steps the key in 2w + 1 bits, so a carry lands in the base bits
    (docs/design/ShadowMemories.md, 3.1).

    ```mlir
    %k = sea.shadow.key %b, %o : !sea.ptr<64>, i65 -> !sea.key<64>
    ```
  }];
  let arguments = (ins AnyTypeOf<[Sea_Addr, Sea_Ptr]>:$base, Sea_BV:$offset);
  let results = (outs Sea_Key:$result);
  let assemblyFormat = [{
    $base `,` $offset attr-dict `:` qualified(type($base)) `,` type($offset)
    `->` qualified(type($result))
  }];
  // No folder: a key is no integer (sea.const cannot hold one), and its
  // base is a sea.segment or a pointer, never a constant
  let hasVerifier = 1;
}

def Sea_PtrNullOp : Sea_Op<"ptr.null", [Pure]> {
  let summary = "The null pointer";
  let description = [{
    A pointer into the null object (size 0). Placement makes it the result of
    the segment "null" (base 0), so the VC with SeaM sees the base obj.null
    (docs/design/SeaM-null.md). This op is the only source of null
    provenance: `sea.ptr.from_int 0` is the same address but stays a number
    after placement.
  }];
  let results = (outs Sea_Ptr:$result);
  let assemblyFormat = "attr-dict `:` qualified(type($result))";
}

def Sea_PtrToIntOp : Sea_Op<"ptr.to_int", [Pure]> {
  let summary = "The address of a pointer (an escape: ptrtoint)";
  let description = [{
    Has no value before placement: the abstract interpreter stops here.
  }];
  let arguments = (ins Sea_Ptr:$ptr);
  let results = (outs Sea_BV:$result);
  let assemblyFormat = [{
    $ptr attr-dict `:` qualified(type($ptr)) `to` type($result)
  }];
  let hasVerifier = 1;
}

def Sea_PtrFromIntOp : Sea_Op<"ptr.from_int", [Pure]> {
  let summary = "The pointer with the given address (an escape: inttoptr)";
  let description = [{
    Before placement only 0 (null) has a meaning: the abstract interpreter
    stops on any other value.
  }];
  let arguments = (ins Sea_BV:$value);
  let results = (outs Sea_Ptr:$result);
  let assemblyFormat = [{
    $value attr-dict `:` type($value) `to` qualified(type($result))
  }];
  let hasVerifier = 1;
}

//===----------------------------------------------------------------------===//
// Placement output
//===----------------------------------------------------------------------===//

def Sea_SegmentOp : Sea_Op<"segment", [Pure]> {
  let summary = "Where placement put an object: its base address";
  let description = [{
    Emitted by `sea-place-static` at the start of the program's entry block,
    one per placed object. The result is the object's base address: placement
    replaces the uses of an object by this result (plus `sea.addr.add` for
    offsets), so the object a pointer was derived from stays visible after
    placement (SeaM, docs/design/SeaM.md). `base` and `size` are in address
    units of the program's address type; `kind` is stack, heap, global,
    func or null (`label`: the allocation's, if it had one); the name is `<kind>.<site>`, or `<kind>.<name>` for globals
    and functions; the null object (docs/design/SeaM-null.md) is the segment
    "null", base 0, size 0, kind null, whose result replaces sea.ptr.null. The program is the same one with the numeral `base` in its
    place: the interpreter evaluates the op to `base`, and the VC encodes it
    as that numeral (as the object term `PTR_SEGMENT(<name>, base)` when
    SeaM is on, erased at the solver boundary to the constant `obj.<name>`
    with `obj.<name> = base`; docs/design/PtrSegment.md).

    The op has no folder, on purpose: constant propagation (sccp) must not
    replace the result by a numeral, or the provenance is lost.

    ```mlir
    %b = sea.segment "stack.3" base 3221225456 size 16 align 8 kind "stack"
        : !sea.addr<64>
    ```
  }];
  let arguments = (ins StrAttr:$name, APIntAttr:$base, APIntAttr:$size,
                   ConfinedAttr<I64Attr, [IntPositive]>:$align,
                   StrAttr:$kind, OptionalAttr<StrAttr>:$label);
  let results = (outs Sea_Addr:$result);
  let assemblyFormat = [{
    $name `base` $base `size` $size `align` $align `kind` $kind
    (`label` $label^)? attr-dict
    `:` qualified(type($result))
  }];
  let hasVerifier = 1;
}

//===----------------------------------------------------------------------===//
// Claims over a bounded index box (docs/design/BoxAll.md)
//===----------------------------------------------------------------------===//

def Sea_BoxAllOp : Sea_Op<"box.all", [SingleBlock, RecursiveMemoryEffects]> {
  let summary = "1 iff the body yields 1 at every index of a bounded box";
  let description = [{
    Not a general quantifier: a conjunction over a box of 1 or 2 i64
    induction variables with constant lower bounds and steps. The syntax
    follows `affine.parallel` / `scf.parallel` (`step` is printed only when
    a step is not 1):

    ```mlir
    %eq = sea.box.all (%i) = (0) to (%n) {
      %pa = sea.ptr.add %a, %i : !sea.ptr<64>, i64
      %pb = sea.ptr.add %b, %i : !sea.ptr<64>, i64
      %x = sea.load %m[%pa] : !m -> i8
      %y = sea.load %m[%pb] : !m -> i8
      %e = sea.icmp eq, %x, %y : i8
      sea.yield %e
    }
    ```

    Dimension d ranges over k = lo_d + step_d * t, t = 0, 1, ..., N_d - 1,
    with N_d = 0 if ub_d <=u lo_d, else (ub_d - lo_d - 1) /u step_d + 1:
    unsigned, upper bound exclusive, no wrap. `lowerBounds` are constants
    in [0, 2^63), `steps` in [1, 2^63), the upper bounds i64 operands. The
    result is the conjunction of the body's `sea.yield` over the box; an
    empty box gives 1. The body is one block whose arguments are the
    indices (i64), and holds pure sea ops (value, address, pointer and
    struct ops) and loads of memory defined outside the op; no memory
    results, no effects, no nested regions, no control flow, no op that
    names an object (sea.segment, sea.global, sea.func_addr).

    The interpreter evaluates the body at every index of the box. The VC
    needs it lowered (sea-lower-box-all, the first pass of sea-vc
    --lower), which accepts it only where its result reaches sea.assert
    through i1 sea.and / sea.or alone.
  }];
  let arguments = (ins Variadic<I64>:$upperBounds,
                   DenseI64ArrayAttr:$lowerBounds, DenseI64ArrayAttr:$steps);
  let results = (outs I1:$result);
  let regions = (region SizedRegion<1>:$body);
  let hasCustomAssemblyFormat = 1;
  let hasRegionVerifier = 1;
  let extraClassDeclaration = [{
    /// The most dimensions a box may have.
    static constexpr unsigned kMaxDims = 2;
    unsigned getNumDims() { return getUpperBounds().size(); }
    ::mlir::Block &getBodyBlock() { return getBody().front(); }
    /// The i1 the body yields.
    ::mlir::Value getYielded();
  }];
}

//===----------------------------------------------------------------------===//
// A run of cells written with a function of the index (docs/design/BoxSet.md)
//===----------------------------------------------------------------------===//

def Sea_BoxSetOp : Sea_MemUpdateOp<"box.set", [SingleBlock]> {
  let summary = "Write cell p + stride * t := f(t) for t in [0, n)";
  let description = [{
    A memory update whose value is a function of the index: cell `t` of a
    run of `n` cells, at index `addr + stride * t`, gets the value the body
    yields at `t`:

    ```mlir
    %m1 = sea.box.set %m0[%p] (%t) = 0 to %n stride 4 {
      %k = sea.mul %t, %step : i64
      %v0 = sea.add %a, %k : i64
      %v = sea.trunc %v0 : i64 to i16
      sea.yield %v : i16
    } inplace : !sea.mem<!sea.addr<64>, i16, keyed>
    ```

    `n` is an i64 count of cells; `stride` a power of two in index units
    (default 1, printed only when not 1). The body is one block with one
    i64 argument `t`, holds pure integer ops over `t` and values defined
    outside, and yields one value of the memory's cell type. With
    k = j - addr (index width w) and a = log2(stride), the result is

        M'[j] = (aligned(k) and (k >>u a) <u n) ? f(k >>u a) : M[j]

    with aligned(k) = (k[a-1:0] = 0), true for a = 0. This is the store
    loop when n <= 2^(w-a); a larger n writes the cells with
    stride * t < 2^w only (the clamp). On a pair-key shadow memory
    (`!sea.key<v>`, index width w = 2v + 1) a cell is the key with its
    offset stepped (v + 1 bits);
    a step that carries into the base is refused (sea-run when it runs,
    sea-vc when it cannot bound it: shadow.key-step). Refused (op
    verifier): a word layout, a stride that is not a power of two or
    above 2^w, a yield of another type than the cell type, and a body op
    that is not a pure integer op (loads, pointers, nondets, effects,
    nested regions, nsw / nuw). sea-verify-shadow refuses a stride above 1 on a
    data memory of the exact layout. `inplace` and `tracked` are those of
    the other updates.
  }];
  let arguments = (ins Sea_Mem:$mem, Sea_Index:$addr, I64:$count,
                   DefaultValuedAttr<ConfinedAttr<I64Attr, [IntPositive]>,
                                     "1">:$stride,
                   UnitAttr:$inplace, UnitAttr:$tracked);
  let regions = (region SizedRegion<1>:$body);
  let hasCustomAssemblyFormat = 1;
  let hasRegionVerifier = 1;
  let extraClassDeclaration = [{
    ::mlir::Block &getBodyBlock() { return getBody().front(); }
    /// The body's index argument t.
    ::mlir::BlockArgument getIndexArg() { return getBodyBlock().getArgument(0); }
    /// The value the body yields.
    ::mlir::Value getYielded();
    /// log2(stride).
    unsigned getStrideLog2() { return ::llvm::Log2_64(getStride()); }
  }];
}

def Sea_YieldOp : Sea_Op<"yield", [Pure, Terminator,
                                   ParentOneOf<["BoxAllOp", "LoopOp",
                                                "BoxSetOp", "LemmaOp"]>]> {
  let summary = "The value of a sea.box.all body at one index, of a "
                "sea.loop summary (inv, post), of a sea.box.set cell, or "
                "of a sea.lemma's requires / ensures";
  let description = [{
    An i1 in a sea.box.all body, a sea.loop summary and a sea.lemma's
    requires / ensures; the cell value (the memory's cell type) in a
    sea.box.set body.
  }];
  let arguments = (ins Sea_BV:$value);
  // `: <type>` unless i1
  let hasCustomAssemblyFormat = 1;
}

//===----------------------------------------------------------------------===//
// Macros: pure functions of integers (docs/design/PureFunctions.md)
//===----------------------------------------------------------------------===//

def Sea_FuncOp : Sea_Op<"func", [IsolatedFromAbove, SymbolName, FunctionOpInterface,
                                 SymbolVisibility]> {
  let summary = "A macro: a named expression over integer or float arguments";
  let description = [{
    A pure function of integers and floats (f64, f32, f16, bf16: their bits,
    docs/design/FloatingPoint.md), called with `sea.call`. The first version
    is a macro facility (docs/design/PureFunctions.md): every call means
    the body with the arguments substituted.

    ```mlir
    sea.func @in_range(%i: i32, %lo: i32, %hi: i32) -> i1 {
      %a = sea.icmp ule, %lo, %i : i32
      %b = sea.icmp ule, %i, %hi : i32
      %ok = sea.and %a, %b : i1
      sea.return %ok : i1
    }
    ```

    Verifier: arguments and results are signless integers or floats, at
    least one result; the body is one block ending in `sea.return`; every
    other op is a sea op without regions, successors or memory effects,
    with integer or float operands and results only and no `nsw` / `nuw`
    promise (so a call
    cannot fail): no nondet, assume, assert, memory, pointer or print op,
    no control flow (`sea.select` is the only conditional). A body may
    call other macros (`sea.call`); a recursive call, direct or through
    other macros, is an error (`sea.call`'s verifier).

    A `sea.func` without a body is a declaration: a signature whose
    definition comes from a side file (`--link`, which replaces the
    declaration by a definition of the same signature). It must not be
    public (`sea.func private @f(i32) -> i1`). A call of a declaration that
    is still undefined when the program runs or is inlined is an error
    (`interp.call-undefined`, `call.undefined`).

    A declaration with the unit attribute `sea.uf` is an uninterpreted
    function (docs/design/UninterpretedFunctions.md, section 7): a function
    the module does not define (an external operator, a function a client
    supplies), trusted to be deterministic and total in its argument bits.
    Its calls stay calls: sea-vc applies `fn.<symbol>` to the arguments and
    a counterexample takes its values from the model's table; sea-run takes
    them from its inputs (rows `fn.<name>@<args>=<v>`, `--missing`, the
    fuzzer). `sea-link` refuses a definition of it (`link.uf-defined`)
    unless `--link-override-uf`. It needs at least one argument and exactly
    one result, and its symbol is letters, digits, `_ . $ -`, not starting
    with `sea.` (verifier kinds `uf.body`, `uf.signature`,
    `uf.reserved-name`, `uf.name`).

    ```mlir
    sea.func private @kernel(f32, i32) -> f32 attributes {sea.uf}
    ```
  }];
  let arguments = (ins SymbolNameAttr:$sym_name,
                   TypeAttrOf<FunctionType>:$function_type,
                   OptionalAttr<StrAttr>:$sym_visibility,
                   OptionalAttr<DictArrayAttr>:$arg_attrs,
                   OptionalAttr<DictArrayAttr>:$res_attrs);
  let regions = (region MaxSizedRegion<1>:$body);
  let hasCustomAssemblyFormat = 1;
  let hasVerifier = 1;
  let hasRegionVerifier = 1;
  let extraClassDeclaration = [{
    ::mlir::Region *getCallableRegion() {
      return isExternal() ? nullptr : &getBody();
    }
    ::llvm::ArrayRef<::mlir::Type> getArgumentTypes() {
      return getFunctionType().getInputs();
    }
    ::llvm::ArrayRef<::mlir::Type> getResultTypes() {
      return getFunctionType().getResults();
    }
  }];
}

def Sea_ReturnOp : Sea_Op<"return", [Pure, HasParent<"FuncOp">, ReturnLike,
                                     Terminator]> {
  let summary = "The values of a sea.func";
  let arguments = (ins Variadic<Sea_Value>:$values);
  let assemblyFormat = "($values^ `:` type($values))? attr-dict";
  let hasVerifier = 1;
}

def Sea_CallOp : Sea_Op<"call", [Pure, CallOpInterface,
    DeclareOpInterfaceMethods<SymbolUserOpInterface>]> {
  let summary = "The value of a sea.func on the operands";
  let description = [{
    The callee's body with its arguments replaced by the operands
    (docs/design/PureFunctions.md). The callee is a `sea.func` of the
    module; operand and result types are its signature. A call is pure
    and cannot fail. A call in a `sea.func` that reaches that function
    again (recursion) is an error.

    ```mlir
    %ok = sea.call @in_range(%i, %z, %n) : (i32, i32, i32) -> i1
    ```
  }];
  let arguments = (ins FlatSymbolRefAttr:$callee,
                   Variadic<Sea_Value>:$operands,
                   OptionalAttr<DictArrayAttr>:$arg_attrs,
                   OptionalAttr<DictArrayAttr>:$res_attrs);
  let results = (outs Variadic<Sea_Value>);
  let assemblyFormat = [{
    $callee `(` $operands `)` prop-dict attr-dict `:`
    functional-type($operands, results)
  }];
  let extraClassDeclaration = [{
    ::mlir::Operation::operand_range getArgOperands() { return getOperands(); }
    ::mlir::MutableOperandRange getArgOperandsMutable() {
      return getOperandsMutable();
    }
    ::mlir::CallInterfaceCallable getCallableForCallee() {
      return getCalleeAttr();
    }
    void setCalleeFromCallable(::mlir::CallInterfaceCallable callee) {
      setCalleeAttr(::llvm::cast<::mlir::FlatSymbolRefAttr>(
          ::llvm::cast<::mlir::SymbolRefAttr>(callee)));
    }
  }];
}

//===----------------------------------------------------------------------===//
// Lemmas: guided proofs of integer facts (docs/design/Lemmas.md)
//===----------------------------------------------------------------------===//

def Sea_LemmaOp : Sea_Op<"lemma", [IsolatedFromAbove, SymbolName,
                                   SymbolVisibility, Symbol]> {
  let summary = "A lemma: a fact over integer or float arguments and its "
                "proof";
  let description = [{
    Three regions, each with the lemma's arguments as the arguments of its
    entry block (the same signless integer or float types in each):
    `requires` (R) and `ensures` (E), one block of pure integer or float
    ops ending in `sea.yield` of an i1 (the rule of a `sea.func` body), and
    `body` (B), a loop-free CFG of pure integer or float ops, guiding `sea.assert`s,
    `sea.apply` of other lemmas, `sea.br` / `sea.cond_br` and
    `sea.lemma.end` at the end of each proof path. `requires` may be left
    out: it is then the constant true (`sea.const 1 : i1; sea.yield`, the
    region the parser builds over ensures' arguments); the printer leaves
    out a requires of exactly that form.

    The lemma's obligation is `assume R(x); B(x); assert E(x)` at each
    `sea.lemma.end`, for arbitrary x; an application `sea.apply @L(t)`
    means `assert R(t); assume E(t)` (docs/design/Lemmas.md). The apply
    graph must be acyclic (`lemma.cycle`). `engine` (`z3`, `yices` or
    `bitwuzla`) names the solver that proves the obligation; without it,
    the run's solver (docs/design/LemmaJobs.md, section 5). `z3_params`
    (`key=value` strings) are z3 parameters for the parts of the obligation
    under `sea-vc --split-asserts`; only with no engine or `engine "z3"`.

    `axiom` (docs/design/UninterpretedFunctions.md, section 9): a fact
    about uninterpreted functions (the math ops under `sea-vc
    --fp-math=uf`, `sea.uf` calls) with no body and no obligation in the VC:
    requires, an optional guard `when` (G; absent: true) and ensures, which
    must mention one. The fact is `R(x) & G(x) -> E(x)` for every x. An
    application of an axiom, in a program only, means `assert R(t); assume
    (R(t) & G(t) -> E(t))`: requires is the call site's obligation, as for
    a theorem; the instance holds for any t. `when` is for axioms only
    (`lemma.when-theorem`). `trigger` (axioms only): the axiom is
    instantiated at every application of its trigger, the one
    uninterpreted function application in its regions whose operands are
    the axiom's arguments in order (`sea-instantiate-axioms`); its
    requires must be the constant true (`lemma.trigger-requires`).

    ```mlir
    sea.lemma @exp_nonneg axiom trigger when {
    ^bb0(%x: f32):
      %ok = sea.fp.cmp ord, %x, %x : f32
      sea.yield %ok
    } ensures {
    ^bb0(%x: f32):
      %e = sea.fp.exp to_nearest_even %x : f32
      %z = sea.const 0.0 : f32
      %ok = sea.fp.cmp uge, %e, %z : f32
      sea.yield %ok
    }
    ```

    ```mlir
    sea.lemma @rem_lt z3_params ["smt.bv.solver=2"] body {
    ^bb0(%t: i16):
      sea.lemma.end
    } ensures {
    ^bb0(%t: i16):
      %c3 = sea.const 3 : i16
      %r = sea.urem %t, %c3 : i16
      %ok = sea.icmp ult, %r, %c3 : i16
      sea.yield %ok
    }
    ```
  }];
  let arguments = (ins SymbolNameAttr:$sym_name,
                   OptionalAttr<StrAttr>:$sym_visibility,
                   UnitAttr:$axiom, UnitAttr:$trigger,
                   OptionalAttr<StrAttr>:$engine,
                   OptionalAttr<StrArrayAttr>:$z3_params);
  // body: empty exactly for an axiom (the region verifier); guard (`when`):
  // empty or one block, axioms only (the region verifier)
  let regions = (region SizedRegion<1>:$pre, AnyRegion:$body,
                 SizedRegion<1>:$post, AnyRegion:$guard);
  let assemblyFormat = [{
    ($sym_visibility^)? $sym_name (`axiom` $axiom^)? (`trigger` $trigger^)?
    (`engine` $engine^)?
    (`z3_params` $z3_params^)? attr-dict-with-keyword
    custom<LemmaRegions>($pre, $guard, $body, $post)
  }];
  let hasVerifier = 1;
  let hasRegionVerifier = 1;
  let extraClassDeclaration = [{
    /// The argument types (those of each region's entry block).
    ::mlir::TypeRange getArgumentTypes() {
      return getPre().front().getArgumentTypes();
    }
    /// The i1 that requires / ensures yields.
    ::mlir::Value getPreValue();
    ::mlir::Value getPostValue();
    /// An axiom (no body, no obligation).
    bool isAxiom() { return getAxiom(); }
    /// The i1 that the guard (`when`) yields; null without a guard (true).
    ::mlir::Value getGuardValue();
    /// requires is the constant true (its yield's operand a `sea.const`
    /// 1): an application has nothing to assert (docs/design/Lemmas.md,
    /// "Axioms").
    bool requiresIsTrue();
    /// The regions an instance of the lemma copies: requires, the guard
    /// when present, ensures.
    ::llvm::SmallVector<::mlir::Region *, 3> getFormulaRegions();
  }];
}

def Sea_LemmaEndOp : Sea_Op<"lemma.end", [Pure, Terminator,
                                          HasParent<"LemmaOp">]> {
  let summary = "The end of a proof path of a sea.lemma body";
  let description = [{
    The lemma's ensures must hold here (docs/design/Lemmas.md).
  }];
  let assemblyFormat = "attr-dict";
}

def Sea_ApplyOp : Sea_Op<"apply",
    [DeclareOpInterfaceMethods<SymbolUserOpInterface>]> {
  let summary = "An application of a sea.lemma to terms";
  let description = [{
    `assert R(t); assume E(t)`: the lemma's requires is checked on the
    operands (an assertion failure here when it does not hold), then its
    ensures is assumed (docs/design/Lemmas.md). In a block of a
    `sea.program` or of a lemma's body; operand types are the lemma's
    argument types. The interpreter evaluates both: ensures false stops
    the run with status `lemma-violated`. An application of an `axiom`
    (in a program only) asserts R(t) (unless R is the constant true) and
    is then the instance `R(t) & G(t) -> E(t)` of its guard G (`when`): G
    true and E false stops the run with status `lemma-violated` (the axiom
    is false).

    ```mlir
    sea.apply @shift3(%tau, %c4 : i16, i16)
    ```
  }];
  let arguments = (ins FlatSymbolRefAttr:$lemma, Variadic<Sea_Value>:$args);
  let assemblyFormat = [{
    $lemma `(` ($args^ `:` type($args))? `)` attr-dict
  }];
  let hasVerifier = 1;
}

//===----------------------------------------------------------------------===//
// Counterexample printing (docs/design/Print.md)
//
// A print shows values in a counterexample (sea-run, sea-vc replay) and has
// no other effect: the interpreter only renders, the VC encodes nothing.
// Two forms (ctac's weak_refs / strong_refs):
//   - weak: the print names what it shows (string attributes); the names
//     are not uses, so they keep nothing alive and no pass has to know the
//     print. A name is `nd.<site>` (the value of the sea.nondet /
//     sea.struct.nondet / sea.ptr.nondet at that site, or the memory region
//     of the sea.mem.nondet / sea.memhavoc at that site), or else the name
//     of a NameLoc (`loc("x")`, `loc("x"(...))`) on a value: an op with one
//     result or a block argument, the name `sea-opt
//     --mlir-use-nameloc-as-prefix` prints as `%x`. The interpreter peeks
//     the most recent definition of the name on the executed path; none
//     (optimized away, or not on this path) prints `<dangling: x>`.
//   - strong: the print has the values as SSA operands. They stay alive
//     through every pass, and every pass treats the print as a user.
// sea-print-strengthen / sea-print-weaken convert between the forms.
//===----------------------------------------------------------------------===//

def Sea_PrintResource : Resource<"::sea::PrintResource">;

def Sea_PrintOp : Sea_Op<"print", [MemoryEffects<[MemWrite<Sea_PrintResource>]>]> {
  let summary = "Show a value in a counterexample";
  let description = [{
    ```mlir
    sea.print "reached here"                  // a tag line
    sea.print "amount" = "x" : i64            // weak: the value named x
    sea.print "delta" = "nd.3" : i64 {fmt = "s"}
    sea.print "amount" %x : i64               // strong: an operand
    sea.print "p" = "p" : !sea.ptr<64>        // &heap.3[8]
    sea.print "pt" = "s" : !sea.struct<i32, i32> {names = ["x", "y"]}
    sea.print "pt" %x, %y : !sea.struct<i32, i32>   // strong, by leaves
    ```
    `type` is the type of the value shown. Weak: a definition of another
    type prints `<dangling: x>` too (a pointer and an address of the same
    width agree: placement turns one into the other). Strong: the operand
    is a value of that type, or, for a struct, its leaves in order
    (sea-scalarize-structs makes that form). `fmt`: auto (default:
    unsigned decimal below 2^32, else hex, plus the signed value when it is
    negative and small), u, s, x, b, c, bits. Pointers and addresses always
    print as pointers (`&heap.3[8]`); a struct prints one line per leaf,
    tagged by `names` (else 0, 1, ...).
  }];
  let arguments = (ins Variadic<Sea_MoveValue>:$args, StrAttr:$tag,
                   OptionalAttr<StrAttr>:$ref, OptionalAttr<TypeAttr>:$type,
                   OptionalAttr<StrAttr>:$fmt,
                   OptionalAttr<StrArrayAttr>:$names);
  let hasCustomAssemblyFormat = 1;
  let hasVerifier = 1;
  let extraClassDeclaration = [{
    /// The type of the value shown (null for a tag line).
    ::mlir::Type getShownType() {
      if (getType())
        return *getType();
      return getArgs().empty() ? ::mlir::Type() : getArgs()[0].getType();
    }
    bool isStrong() { return !getArgs().empty(); }
  }];
}

def Sea_PrintMemOp : Sea_Op<"print.mem", [MemoryEffects<[MemWrite<Sea_PrintResource>]>]> {
  let summary = "Show memory contents in a counterexample";
  let description = [{
    ```mlir
    sea.print.mem "bal" = "nd.2"["p"] : i64 {fmt = "s"}          // weak
    sea.print.mem "v" = "m"["p"] : i32 {count = 4, offset = 8}
    sea.print.mem "buf" = "nd.2"["p"] : i8 {fmt = "hexdump", count_ref = "n"}
    sea.print.mem "bal" %m[%p] : !sea.mem<!sea.ptr<64>, i8> -> i64   // strong
    sea.print.mem "buf" %m[%p], %n : !sea.mem<!sea.ptr<64>, i8>, i64 -> i8
        {fmt = "hexdump"}
    ```
    Reads `count` elements (default 1; or as many as the value of the
    count name / operand) of `type` (an integer of whole bytes,
    little-endian, or a pointer / address) from `offset` bytes past the
    address, in the memory. Weak: the memory is named by `nd.<site>` or by
    the NameLoc name of any of its versions (its region); strong: the
    operand is the memory version current at the print. It shows the
    region's contents at the print's point; nothing is read through the
    program's nondet source that the program does not read itself (an
    unread cell is peeked: `..` marks a value the model leaves
    unconstrained, `??` one no source gives). `hexdump` (i8 only) prints
    SeaHorn's HexDump layout. A struct in memory is a sea.print.scope plus
    one print.mem per field.
  }];
  let arguments = (ins Variadic<AnyType>:$args, StrAttr:$tag,
                   OptionalAttr<StrAttr>:$mem, OptionalAttr<StrAttr>:$addr,
                   TypeAttr:$type, OptionalAttr<StrAttr>:$fmt,
                   OptionalAttr<ConfinedAttr<I64Attr, [IntPositive]>>:$count,
                   OptionalAttr<StrAttr>:$count_ref,
                   OptionalAttr<I64Attr>:$offset);
  let hasCustomAssemblyFormat = 1;
  let hasVerifier = 1;
  let extraClassDeclaration = [{
    bool isStrong() { return !getArgs().empty(); }
    /// Strong form: the memory, the address, the count (or null).
    ::mlir::Value getMemValue() { return isStrong() ? getArgs()[0] : nullptr; }
    ::mlir::Value getAddrValue() { return isStrong() ? getArgs()[1] : nullptr; }
    ::mlir::Value getCountValue() {
      return getArgs().size() > 2 ? getArgs()[2] : nullptr;
    }
  }];
}

def Sea_PrintScopeOp : Sea_Op<"print.scope", [MemoryEffects<[MemWrite<Sea_PrintResource>]>]> {
  let summary = "Open a print scope: later tags print as `<tag>.<name>`";
  let description = [{
    Matched by tag at run time with sea.print.end (cvlr's scope_start /
    scope_end). An unmatched end prints a note; it never fails a run.
  }];
  let arguments = (ins StrAttr:$tag);
  let assemblyFormat = "$tag attr-dict";
  let hasVerifier = 1;
}

def Sea_PrintEndOp : Sea_Op<"print.end", [MemoryEffects<[MemWrite<Sea_PrintResource>]>]> {
  let summary = "Close the print scope opened with the same tag";
  let arguments = (ins StrAttr:$tag);
  let assemblyFormat = "$tag attr-dict";
  let hasVerifier = 1;
}

// the sea.fp ops (docs/design/FloatingPoint.md, S1b)
include "sea/Dialect/Sea/SeaFpOps.td"

#endif // SEA_OPS
