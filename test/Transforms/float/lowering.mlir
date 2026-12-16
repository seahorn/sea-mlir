// RUN: sea-vc %s --program=ok --lower | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --program=ok --lower --seam | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --program=ok --lower --widen-memory=4 | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --program=ok --lower --range-fold=check | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --program=ok --lower --sink-assumes | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --program=ok --lower --expand-memmove=8 | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --program=ok --lower --lower-opt=false | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --program=ok --lower --mem=lambda | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --program=ok --lower --split-asserts | FileCheck %s --check-prefix=SPLIT
// RUN: sea-vc %s --program=ok --lower --seam --ackermannize=off --check-inb | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --program=ok --lower --reach | FileCheck %s --check-prefix=REACH
// RUN: sea-vc %s --program=loop --lower --unroll=3 | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --program=bad --lower | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --program=bad --lower --seam --widen-memory=4 | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --program=bad --lower --range-fold=on | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --program=loop_bad --lower --unroll=3 | FileCheck %s --check-prefix=SAT

// The audit of the VC lowering for float values
// (docs/design/FloatingPoint.md, 7.1 item 8): float values of an abstract
// program (nondets, selects, block arguments, struct leaves, a seaimp
// variable, prints, memory through bitcasts, a loop's block arguments)
// keep their bits through every lowering configuration; a counterexample
// replays with no mismatch.
// UNSAT: result: unsat
// SPLIT: split-asserts.parts: total=2 unsat=2
// REACH: reach.summary: targets=3 reachable=3 unreachable=0
// SAT: replay: assert-failed
// SAT: print: v = {{.*}} : f32 (0x{{[0-9a-f]+}})
// SAT: validate: checked={{[0-9]+}} mismatches=0
// SAT: result: sat

!m = !sea.mem<!sea.ptr<64>, i8>
!s = !sea.struct<f32, i8>

sea.program @ok {
  %v = seaimp.var "v" [0] : !seaimp.var<f32>
  %x = seaimp.get %v : !seaimp.var<f32>
  %c = sea.nondet "c" [1] : i1
  %m0 = sea.mem.nondet "m" [2] : !m
  %c16 = sea.const 16 : i64
  %a = sea.alloca %c16 align 4 [3] : i64 -> !sea.ptr<64>
  %k = sea.const -0.0 : f32
  %y = sea.select %c, %x, %k : f32
  %st = sea.struct.nondet "s" [4] : !s
  %st1 = sea.struct.insert %y, %st[0] : f32 into !s
  %z = sea.struct.extract %st1[0] : !s -> f32
  %zi = sea.bitcast %z : f32 to i32
  %m1 = sea.store %m0[%a], %zi inplace align 4 : !m, i32
  %c4 = sea.const 4 : i64
  %a4 = sea.ptr.add %a, %c4 : !sea.ptr<64>, i64
  %c8 = sea.const 8 : i64
  %m2 = sea.memmove %m1[%a4], %m1[%a], %c4 inplace : !m
  %w = sea.load %m2[%a4] align 4 : !m -> i32
  %wf = sea.bitcast %w : i32 to f32
  sea.cond_br %c, ^t(%wf : f32), ^e(%k : f32)
^t(%p: f32):
  sea.br ^j(%p : f32)
^e(%q: f32):
  sea.br ^j(%q : f32)
^j(%r: f32):
  sea.print "v" %r : f32
  %ri = sea.bitcast %r : f32 to i32
  %xi = sea.bitcast %x : f32 to i32
  %ki = sea.bitcast %k : f32 to i32
  %e1 = sea.icmp eq, %ri, %xi : i32
  %e2 = sea.icmp eq, %ri, %ki : i32
  %ok1 = sea.select %c, %e1, %e2 : i1
  sea.assert %ok1
  %e3 = sea.icmp eq, %w, %zi : i32
  sea.assert %e3
  sea.halt
}

// false: the variable's initial value may be the NaN with payload 1
sea.program @bad {
  %v = seaimp.var "v" [0] : !seaimp.var<f32>
  %x = seaimp.get %v : !seaimp.var<f32>
  %m0 = sea.mem.nondet "m" [2] : !m
  %c16 = sea.const 16 : i64
  %a = sea.alloca %c16 align 4 [3] : i64 -> !sea.ptr<64>
  %xi = sea.bitcast %x : f32 to i32
  %m1 = sea.store %m0[%a], %xi inplace align 4 : !m, i32
  %w = sea.load %m1[%a] align 4 : !m -> i32
  %wf = sea.bitcast %w : i32 to f32
  sea.print "v" %wf : f32
  %n = sea.const 0x7FC00001 : i32
  %ne = sea.icmp ne, %w, %n : i32
  sea.assert %ne
  sea.halt
}

// a float carried around a CFG loop: after any number of swaps the value
// is one of the two inputs
sea.program @loop {
  %a = sea.nondet "a" [0] : f32
  %b = sea.nondet "b" [1] : f32
  %c0 = sea.const 0 : i8
  sea.br ^head(%a, %b, %c0 : f32, f32, i8)
^head(%x: f32, %y: f32, %i: i8):
  %more = sea.nondet "more" [2] : i1
  sea.cond_br %more, ^body, ^exit
^body:
  %c1 = sea.const 1 : i8
  %i1 = sea.add %i, %c1 : i8
  sea.br ^head(%y, %x, %i1 : f32, f32, i8)
^exit:
  %xi = sea.bitcast %x : f32 to i32
  %ai = sea.bitcast %a : f32 to i32
  %bi = sea.bitcast %b : f32 to i32
  %ea = sea.icmp eq, %xi, %ai : i32
  %eb = sea.icmp eq, %xi, %bi : i32
  %ok = sea.or %ea, %eb : i1
  sea.assert %ok
  sea.halt
}

// false: after one swap x is b
sea.program @loop_bad {
  %a = sea.nondet "a" [0] : f32
  %b = sea.nondet "b" [1] : f32
  sea.br ^head(%a, %b : f32, f32)
^head(%x: f32, %y: f32):
  %more = sea.nondet "more" [2] : i1
  sea.cond_br %more, ^body, ^exit
^body:
  sea.br ^head(%y, %x : f32, f32)
^exit:
  sea.print "v" %x : f32
  %xi = sea.bitcast %x : f32 to i32
  %ai = sea.bitcast %a : f32 to i32
  %ok = sea.icmp eq, %xi, %ai : i32
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
