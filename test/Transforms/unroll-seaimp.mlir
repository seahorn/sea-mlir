// RUN: sea-opt --sea-lcssa %s | FileCheck %s --check-prefix=LCSSA
// RUN: sea-opt --sea-lower-seaimp %s | sea-run - | grep -E '^(print|status):' > %t.before
// RUN: sea-opt --sea-lcssa --sea-unroll=bound=5 --sea-lower-seaimp %s | sea-run - | grep -E '^(print|status):' > %t.after
// RUN: diff %t.before %t.after
// RUN: grep -q 'status: halted' %t.after
// RUN: sea-opt --sea-lcssa --sea-unroll=bound=5 %s | FileCheck %s --check-prefix=UNROLLED

// Unrolling runs at the seaimp level, before sea-lower-seaimp
// (Unroll.md, "Where it runs"): seaimp variables and region memories are
// not SSA values, so nothing about them crosses a loop boundary; sea-lcssa
// has nothing to do, the unroller copies get / set and region ops like
// other ops, and Mem2Reg builds the joins on the loop-free result. The
// run equals the lowered loop program's.
// LCSSA-NOT: sea.lcssa
// LCSSA-NOT: ^{{bb[0-9]+}}(
// UNROLLED: sea.unroll = {bound = 5
// UNROLLED: seaimp.set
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
  sea.print "acc" %r : i32
  %rb = seaimp.load %mem[%p] : !seaimp.var<!m> -> i8
  sea.print "b" %rb : i8
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
