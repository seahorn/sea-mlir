// RUN: rm -rf %t && split-file %s %t
// RUN: sea-run %t/main.mlir --program=call --input=0=0x3FC00000 | FileCheck %s --check-prefix=CALL
// RUN: sea-opt %t/main.mlir --sea-inline-calls | sea-run - --program=call --input=0=0x3FC00000 | FileCheck %s --check-prefix=CALL
// RUN: sea-opt %t/main.mlir --sea-inline-calls | FileCheck %s --check-prefix=INLINE
// RUN: sea-vc %t/main.mlir --program=moves --lower | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %t/main.mlir --program=apply --lower | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %t/main.mlir --program=apply --lower --split-asserts | FileCheck %s --check-prefix=UNSAT
// RUN: sea-run %t/main.mlir --program=apply --input=0=0x7FC00001 | FileCheck %s --check-prefix=HALT
// RUN: sea-run %t/fp.mlir --input=0=0x3FC00000 | FileCheck %s --check-prefix=HALT
// RUN: sea-run %t/fp.mlir --input=0=0x7F800000 | FileCheck %s --check-prefix=VIOLATED
// RUN: not sea-vc %t/fp.mlir --lower 2>&1 | FileCheck %s --check-prefix=VC-FP

// sea.func and sea.lemma over floats (docs/design/FloatingPoint.md, 5.1):
// float arguments, results and body values are their bits; a call is
// inlined as any other, a lemma's obligation takes a float nondet per
// float argument. sea.fp ops in a body run in sea-run; the VC refuses them
// until it encodes them (vc.unsupported-op).

// @twice(1.5) = 3.0
// CALL: print: y = 3 : f32 (0x40400000)
// CALL: status: halted
// INLINE-LABEL: sea.program @call
// INLINE: sea.fp.add to_nearest_even %{{.*}}, %{{.*}} : f32
// INLINE-NOT: sea.call
// INLINE-LABEL: sea.program @moves
// INLINE-NOT: sea.call
// INLINE: sea.halt
// UNSAT: result: unsat
// HALT: status: halted
// VIOLATED: status: lemma-violated
// VC-FP: is an op the VC does not encode {{.*}}[vc.unsupported-op]

//--- main.mlir

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.func @twice(%x: f32) -> f32 {
    %y = sea.fp.add to_nearest_even %x, %x : f32
    sea.return %y : f32
  }

  // neg(x): the sign bit flipped, through the bits
  sea.func @neg(%x: f32) -> f32 {
    %b = sea.bitcast %x : f32 to i32
    %m = sea.const 0x80000000 : i32
    %n = sea.xor %b, %m : i32
    %y = sea.bitcast %n : i32 to f32
    sea.return %y : f32
  }

  sea.program @call {
    %x = sea.nondet "x" [0] : f32
    %y = sea.call @twice(%x) : (f32) -> f32
    sea.print "y" %y : f32
    sea.halt
  }

  // neg(neg(x)) has the bits of x, NaN payloads included
  sea.program @moves {
    %x = sea.nondet "x" [0] : f32
    %y = sea.call @neg(%x) : (f32) -> f32
    %z = sea.call @neg(%y) : (f32) -> f32
    %xi = sea.bitcast %x : f32 to i32
    %zi = sea.bitcast %z : f32 to i32
    %ok = sea.icmp eq, %xi, %zi : i32
    sea.assert %ok
    sea.halt
  }

  // a lemma over a float argument, proved by the VC (moves only)
  sea.lemma @neg_flips requires {
  ^bb0(%x: f32):
    %t = sea.const 1 : i1
    sea.yield %t
  } body {
  ^bb0(%x: f32):
    sea.lemma.end
  } ensures {
  ^bb0(%x: f32):
    %y = sea.call @neg(%x) : (f32) -> f32
    %xi = sea.bitcast %x : f32 to i32
    %yi = sea.bitcast %y : f32 to i32
    %d = sea.xor %xi, %yi : i32
    %m = sea.const 0x80000000 : i32
    %ok = sea.icmp eq, %d, %m : i32
    sea.yield %ok
  }

  sea.program @apply {
    %x = sea.nondet "x" [0] : f32
    sea.apply @neg_flips(%x : f32)
    sea.halt
  }
}

//--- fp.mlir
module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.func @twice(%x: f32) -> f32 {
    %y = sea.fp.add to_nearest_even %x, %x : f32
    sea.return %y : f32
  }

  // a lemma with sea.fp ops: x + x > x for a positive normal or +inf x,
  // false for +inf (inf + inf = inf)
  sea.lemma @grows requires {
  ^bb0(%x: f32):
    %pos = sea.fp.class %x [pnormal, pinf] : f32
    sea.yield %pos
  } body {
  ^bb0(%x: f32):
    sea.lemma.end
  } ensures {
  ^bb0(%x: f32):
    %y = sea.call @twice(%x) : (f32) -> f32
    %ok = sea.fp.cmp ogt, %y, %x : f32
    sea.yield %ok
  }

  sea.program @apply_fp {
    %x = sea.nondet "x" [0] : f32
    sea.apply @grows(%x : f32)
    sea.halt
  }
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
