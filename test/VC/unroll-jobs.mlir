// RUN: sea-vc --lower --seam --ackermannize=off --unroll=3 --check-inb %s 2>&1 | FileCheck %s --check-prefix=INB
// RUN: sea-opt --sea-lcssa --sea-unroll=bound=3 %s -o %t.unrolled.mlir
// RUN: sea-vc --lower --seam --ackermannize=off --check-inb %t.unrolled.mlir 2>&1 | FileCheck %s --check-prefix=INB
// RUN: sea-vc --lower --unroll=3 --reach %s 2>&1 | FileCheck %s --check-prefix=REACH
// RUN: sea-vc --lower --unroll=3 --check-align %s 2>&1 | FileCheck %s --check-prefix=BOUND
// RUN: sea-vc --lower --unroll=3 --vcgen-only %s 2>&1 | FileCheck %s --check-prefix=BOUND
// RUN: sea-vc --lower --unroll=3 --smt2 %s 2>/dev/null | FileCheck %s --check-prefix=SMT2
// RUN: sea-vc --lower --unroll=4 --check-align %s 2>&1 | FileCheck %s --check-prefix=NOCUT
// RUN: sea-vc --lower --seam --ackermannize=off --unroll=4 --check-inb --check-inb-range-fold=off %s 2>&1 | FileCheck %s --check-prefix=PART
// RUN: sea-vc --lower --seam --ackermannize=off --unroll=3 --unroll-at=1=4 --check-inb --check-inb-range-fold=off %s 2>&1 | FileCheck %s --check-prefix=PARTAT

// A job with --unroll (no cut check) runs on the unrolled program, and
// its answer rests on the bound (docs/design/Unroll.md, "The cut"): the
// cuts are read from sea-unroll's attribute on the program, so a dumped
// unrolled program run without --unroll reports them too. The A-INB job's
// checks are those of the copies (a load and a store in each of the 3
// body copies) and its discharges hold under unroll-bound; --reach's
// targets include the cut (reachable: the loop runs past the bound); the
// written query names the bound in a comment.
// INB: check-inb: checks=6
// INB: assume.unroll-bound: cuts=1 bound=3
// INB: check-inb.discharges: {{.*}}under={{.*}}unroll-bound
// REACH: assume.unroll-bound: cuts=1 bound=3
// REACH: reachable op=sea.unreachable
// BOUND: assume.unroll-bound: cuts=1 bound=3
// SMT2: ; sea.assume unroll-bound cuts=1 bound=3
// At bound 4 the loop (n <= 3) is covered and the lowering folds the cut
// away, but the answer still names the cut sea-unroll made (counted
// before the lowering's folds).
// NOCUT: assume.unroll-bound: cuts=1 bound=4
// A check left to a part: the part is unrolled already and gets none of
// the unrolling's options (it is not lowered again, and --unroll without
// --lower is an error).
// PART: check-inb.part: {{.*}} result=unsat
// PART: result: unsat
// PARTAT: check-inb.part: {{.*}} result=unsat
// PARTAT: assume.unroll-bound: cuts=1 bound=3 at=1:4
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @p {
  %i = seaimp.var "i" [0] : !seaimp.var<i32>
  %mem = seaimp.var "mem" [2] : !seaimp.var<!m>
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %n = sea.nondet "n" [5] : i32
  %two = sea.const 3 : i32
  %le = sea.icmp ule, %n, %two : i32
  sea.assume %le
  %c4 = sea.const 3 : i64
  %p = seaimp.alloca %mem, %c4 align 1 [3] : !seaimp.var<!m>, i64 -> !sea.ptr<64>
  seaimp.set %i, %z : !seaimp.var<i32>
  sea.br ^h
^h:
  %iv = seaimp.get %i : !seaimp.var<i32>
  %c = sea.icmp ult, %iv, %n : i32
  sea.cond_br %c, ^body, ^exit
^body:
  %iv64 = sea.zext %iv : i32 to i64
  %q = sea.ptr.add %p, %iv64 : !sea.ptr<64>, i64
  %b = seaimp.load %mem[%q] : !seaimp.var<!m> -> i8
  %one8 = sea.const 1 : i8
  %b1 = sea.add %b, %one8 : i8
  seaimp.store %mem[%q], %b1 : !seaimp.var<!m>, i8
  %i1 = sea.add %iv, %one : i32
  seaimp.set %i, %i1 : !seaimp.var<i32>
  sea.br ^h
^exit:
  %ok = sea.icmp ule, %iv, %two : i32
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
