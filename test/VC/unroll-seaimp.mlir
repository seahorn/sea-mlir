// RUN: sea-vc --lower --unroll=4 %s | FileCheck %s --check-prefix=FULL
// RUN: sea-vc --lower --unroll=3 %s | FileCheck %s --check-prefix=CUT

// sea-vc --unroll at the seaimp level: the loop over seaimp variables and
// a region is unrolled before sea-lower-seaimp, which builds the joins of
// the loop-free result. The body runs 3 times (acc = 0 + 1 + 2 = 3 after
// it): bound 4 covers it and finds the failure, bound 3 cuts it.
// FULL: unroll: bound=4
// FULL: replay: assert-failed
// FULL: result: sat
// The unsat rests on the cut: no execution may reach it.
// CUT: assume.unroll-bound: cuts=1 bound=3
// CUT: result: unsat
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @seaimp_loop {
  %i = seaimp.var "i" [0] : !seaimp.var<i32>
  %acc = seaimp.var "acc" [1] : !seaimp.var<i32>
  %mem = seaimp.var "mem" [2] : !seaimp.var<!m>
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %n = sea.const 3 : i32
  %c1 = sea.const 1 : i64
  %p = seaimp.alloca %mem, %c1 align 1 [3] : !seaimp.var<!m>, i64 -> !sea.ptr<64>
  %z8 = sea.const 0 : i8
  seaimp.store %mem[%p], %z8 : !seaimp.var<!m>, i8
  seaimp.set %i, %z : !seaimp.var<i32>
  seaimp.set %acc, %z : !seaimp.var<i32>
  sea.br ^h
^h:
  %iv = seaimp.get %i : !seaimp.var<i32>
  %c = sea.icmp ult, %iv, %n : i32
  sea.cond_br %c, ^body, ^exit
^body:
  %a = seaimp.get %acc : !seaimp.var<i32>
  %a1 = sea.add %a, %iv : i32
  seaimp.set %acc, %a1 : !seaimp.var<i32>
  %b = seaimp.load %mem[%p] : !seaimp.var<!m> -> i8
  %one8 = sea.const 1 : i8
  %b1 = sea.add %b, %one8 : i8
  seaimp.store %mem[%p], %b1 : !seaimp.var<!m>, i8
  %i1 = sea.add %iv, %one : i32
  seaimp.set %i, %i1 : !seaimp.var<i32>
  sea.br ^h
^exit:
  %r = seaimp.get %acc : !seaimp.var<i32>
  %three = sea.const 3 : i32
  %ne = sea.icmp ne, %r, %three : i32
  sea.assert %ne
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
