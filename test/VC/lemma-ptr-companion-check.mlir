// --ptr-companion=check on a module with lemmas keeps the lowering of the
// program's own run (assert requires; assume ensures, the obligation
// branches), not the implication of the syntactic check jobs
// (docs/design/Lemmas.md, "The paranoid jobs"): the A-PTRINT job must see
// the program of the run it checks. The valid lemma @zero (c == 0 implies
// c < 1) is applied to a c the program does not constrain; its ensures
// sends every execution to the arm that stores the pointer's bytes, so the
// check job finds the split load's guard holds (unsat, no
// assume.lemma-obligations: the job lowered the obligations). The property
// run (=exact) fails the application's requires, which the order argument
// of Lemmas.md uses. With the implication the ensures would assume nothing
// about c, the integer arm would be reached, and the job would be sat.
// RUN: sea-vc %s --lower --seam --seam-premises=0 --ptr-companion=check 2>&1 | FileCheck %s --check-prefix=CHECK --implicit-check-not=Error
// RUN: sea-vc %s --lower --seam --seam-premises=0 --ptr-companion=exact 2>&1 | FileCheck %s --check-prefix=EXACT
// CHECK: lemmas: count=1 applies=1
// CHECK: seam.ptrint: checked loads=1
// CHECK-NOT: assume.lemma-obligations
// CHECK: result: unsat
// CHECK: seam.ptrint: holds
// EXACT: replay: assert-op: {{.*}} name=apply.zero.0.requires
// EXACT: result: sat

!m = !sea.mem<!sea.addr<16>, i8>

// valid: c == 0 implies c < 1
sea.lemma @zero requires {
^bb0(%c: i8):
  %c0 = sea.const 0 : i8
  %ok = sea.icmp eq, %c, %c0 : i8
  sea.yield %ok
} body {
^bb0(%c: i8):
  sea.lemma.end
} ensures {
^bb0(%c: i8):
  %c1 = sea.const 1 : i8
  %ok = sea.icmp ult, %c, %c1 : i8
  sea.yield %ok
}

sea.program @main {
  %c = sea.nondet "choose" [0] : i8
  sea.apply @zero(%c : i8)
  %one8 = sea.const 1 : i8
  %take = sea.icmp ult, %c, %one8 : i8
  %zero8 = sea.const 0 : i8
  %slot = sea.segment "slot" base 256 : i16 size 2 : i16 align 2 kind "stack" : !sea.addr<16>
  %p = sea.segment "p" base 512 : i16 size 2 : i16 align 2 kind "stack" : !sea.addr<16>
  %bits = sea.addr.to_bits %p : !sea.addr<16> to i16
  %lo = sea.extract %bits[0] : i16 -> i8
  %hi = sea.extract %bits[8] : i16 -> i8
  %one = sea.const 1 : i16
  %two8 = sea.const 2 : i8
  %other = sea.const 513 : i16
  %slot1 = sea.addr.add %slot, %one : !sea.addr<16>, i16
  %m0 = sea.mem.const %zero8 : !m
  sea.cond_br %take, ^pointer, ^integer
^pointer:
  %ma = sea.store %m0[%slot], %lo inplace : !m, i8
  %mb = sea.store %ma[%slot1], %hi inplace : !m, i8
  sea.br ^join(%mb : !m)
^integer:
  %mc = sea.store %m0[%slot], %one8 inplace : !m, i8
  %md = sea.store %mc[%slot1], %two8 inplace : !m, i8
  sea.br ^join(%md : !m)
^join(%m : !m):
  %l = sea.load %m[%slot] : !m -> i8
  %h = sea.load %m[%slot1] : !m -> i8
  %word = sea.concat %h, %l : i8, i8 -> i16
  %q = sea.addr.from_bits %word : i16 to !sea.addr<16>
  %qb = sea.addr.to_bits %q : !sea.addr<16> to i16
  %expected = sea.select %take, %bits, %other : i16
  %ok = sea.icmp eq, %qb, %expected : i16
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
