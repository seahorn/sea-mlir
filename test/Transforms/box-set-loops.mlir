// RUN: sea-run %s --missing=zero | FileCheck %s
// RUN: sea-opt %s --sea-lcssa --sea-lift-loops --sea-inline-loops | sea-run - --missing=zero | FileCheck %s
// RUN: sea-opt %s --sea-lcssa --sea-lift-loops | FileCheck %s --check-prefix=LIFT
// RUN: sea-vc %s --lower --unroll=4 | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --unroll=4 --mem=lambda | FileCheck %s --check-prefix=UNSAT

// sea.box.set and the loop passes (docs/design/BoxSet.md, the audit): a
// set in a loop body whose body uses the loop index, and a set after the
// loop whose body uses a value defined in the loop. The outer values of a
// set's body are found by walks: sea-lcssa routes the loop value out,
// sea-lift-loops makes the loop a sea.loop with the index among its
// state, sea-inline-loops turns it back. Same run before and after; the
// unrolled VC holds under arrays and under --mem=lambda.

// CHECK: print: row1 = 18 : ui8
// CHECK: print: last = 4 : ui8
// CHECK: status: halted
// LIFT: sea.loop
// LIFT: sea.box.set
// LIFT: sea.box.set
// UNSAT: result: unsat

!m = !sea.mem<!sea.addr<64>, i8>
sea.program @loops {
  %m0 = sea.mem.nondet "m" [0] : !m
  %z = sea.const 0 : i64
  %c1 = sea.const 1 : i64
  %c2 = sea.const 2 : i64
  %c3 = sea.const 3 : i64
  %c4 = sea.const 4 : i64
  %c8 = sea.const 8 : i64
  %c16 = sea.const 16 : i64
  %c100 = sea.const 100 : i64
  sea.br ^head(%z, %m0 : i64, !m)
^head(%i: i64, %m: !m):
  %more = sea.icmp ult, %i, %c3 : i64
  sea.cond_br %more, ^body, ^exit
^body:
  // row i: cells 8i .. 8i+3 := 16i + t
  %o = sea.mul %i, %c8 : i64
  %p = sea.addr.from_int %o : i64 to !sea.addr<64>
  %m1 = sea.box.set %m[%p] (%t) = 0 to %c4 {
    %r = sea.mul %i, %c16 : i64
    %v0 = sea.add %r, %t : i64
    %v = sea.trunc %v0 : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  %i1 = sea.add %i, %c1 : i64
  sea.br ^head(%i1, %m1 : i64, !m)
^exit:
  // after the loop (i = 3): cells 100, 101 := i + t
  %q = sea.addr.from_int %c100 : i64 to !sea.addr<64>
  %m2 = sea.box.set %m[%q] (%t) = 0 to %c2 {
    %v0 = sea.add %i, %t : i64
    %v = sea.trunc %v0 : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  %a = sea.const 10 : i64
  %pa = sea.addr.from_int %a : i64 to !sea.addr<64>
  %x = sea.load %m2[%pa] : !m -> i8
  sea.print "row1" %x : i8
  %c101 = sea.const 101 : i64
  %pm = sea.addr.from_int %c101 : i64 to !sea.addr<64>
  %y = sea.load %m2[%pm] : !m -> i8
  sea.print "last" %y : i8
  %e18 = sea.const 18 : i8
  %ok1 = sea.icmp eq, %x, %e18 : i8
  sea.assert %ok1
  %e4 = sea.const 4 : i8
  %ok2 = sea.icmp eq, %y, %e4 : i8
  sea.assert %ok2
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
