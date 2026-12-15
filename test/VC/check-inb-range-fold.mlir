// sea-vc --check-inb runs sea-range-fold on the program with every check,
// before the split (docs/design/CheckInb.md, "Range fold"): a check it
// settles has no part, the earlier checks are facts (first failure), the
// answer names `range-fold` in under=, and --check-inb-range-fold=check
// checks the folds.
// RUN: %python %S/Inputs/many-checks.py 300 bounded > %t.many.mlir
// RUN: sea-vc %t.many.mlir --check-inb --lower --seam --ackermannize=off | FileCheck %s --check-prefix=MANY
// RUN: sea-vc %s --program=bounded --check-inb --lower --seam --ackermannize=off --check-inb-range-fold=off | FileCheck %s --check-prefix=OFF
// RUN: sea-vc %s --program=bounded --check-inb --lower --seam --ackermannize=off --check-inb-range-fold=check | FileCheck %s --check-prefix=CHECK-JOB
// RUN: sea-vc %s --program=earlier --check-inb --lower --seam --ackermannize=off | FileCheck %s --check-prefix=EARLIER
// RUN: sea-vc %s --program=earlier --check-inb --lower --seam --ackermannize=off --check-inb-range-fold=check | FileCheck %s --check-prefix=EARLIER-CHECK
// RUN: sea-vc %s --program=later --check-inb --lower --seam --ackermannize=off | FileCheck %s --check-prefix=LATER
// RUN: sea-vc %s --program=flags --check-inb --lower --seam --ackermannize=off --check-inb-range-fold=off | FileCheck %s --check-prefix=FLAGS-OFF
// RUN: sea-vc %s --program=flags --check-inb --lower --seam --ackermannize=off | FileCheck %s --check-prefix=FLAGS-ON
// RUN: sea-vc %s --program=flags --check-inb --lower --seam --ackermannize=off --check-inb-range-fold=check | FileCheck %s --check-prefix=FLAGS-CHECK
// RUN: sea-vc %s --program=flags --check-inb --lower --seam --ackermannize=off --check-inb-range-fold=off --range-fold=on | FileCheck %s --check-prefix=PART-FLAGS
// RUN: rm -rf %t.flags
// RUN: sea-vc %s --program=flags --check-inb --lower --seam --ackermannize=off --vcgen-only --check-inb-dir=%t.flags > /dev/null
// RUN: %python -c "import json,sys; m=json.load(open(sys.argv[1])); print('manifest', m['range_fold'])" %t.flags/manifest.json | FileCheck %s --check-prefix=MAN-FLAGS
// RUN: sea-vc %s --program=gep --check-inb --lower --seam --ackermannize=off --check-inb-range-fold=check 2>&1 | FileCheck %s --check-prefix=GEP-CHECK
// RUN: not sea-vc %s --program=bounded --lower --check-inb-range-fold=off 2>&1 | FileCheck %s --check-prefix=NEEDS
// RUN: not sea-vc %s --program=bounded --lower --check-inb-max-time=5 2>&1 | FileCheck %s --check-prefix=NEEDS-MT
// RUN: rm -rf %t.dir
// RUN: sea-vc %s --program=bounded --check-inb --lower --seam --ackermannize=off --vcgen-only --check-inb-dir=%t.dir > /dev/null
// RUN: %python -c "import json,sys; m=json.load(open(sys.argv[1])); print('manifest', m['range_fold'], m['counters']['range_folded'], m['discharge']['under'])" %t.dir/manifest.json | FileCheck %s --check-prefix=MAN

// The job's options need the job.
// NEEDS: --check-inb-range-fold needs --check-inb
// NEEDS-MT: --check-inb-max-time needs --check-inb

// 300 checks, each offset assumed below the object's size: the range fold
// settles every check (its comparisons and its null test), no part runs.
// MANY: check-inb: checks=300 static=0 left=300
// MANY: check-inb.range-fold: mode=on checks-folded=300 icmp=600 addr=300 bool=0 select=0 assert-facts=0 wrap-flags=0 checks=0
// MANY: check-inb.split: folded=0 parts=0
// MANY: check-inb.discharges: a-inb a-sep a-null a-nowrap under=addr0-is-null,range-fold{{$}}
// MANY: result: unsat

// Off: the parts of before, and nothing rests on the fold.
// OFF-NOT: check-inb.range-fold
// OFF: check-inb.split: folded=0 parts=2
// OFF: check-inb.discharges: a-inb a-sep a-null a-nowrap under=addr0-is-null{{$}}

// Check: the parts check the folds (three per check), not the bounds; an
// unsat discharges the job's range fold.
// CHECK-JOB: check-inb.range-fold: mode=check checks-folded=0 icmp=4 addr=2 {{.*}} checks=6
// CHECK-JOB: check-inb.split: folded=0 parts=6
// CHECK-JOB: check-inb.parts: total=6 unsat=6 sat=0
// CHECK-JOB: check-inb.discharges: range-fold under=
// CHECK-JOB: result: unsat
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @bounded {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c64 = sea.const 64 : i64
  %a = sea.malloc %c64 align 8 [1] : i64 -> !sea.ptr<64>
  %v = sea.const 1 : i8
  %i = sea.nondet "i" [2] : i64
  %lt = sea.icmp ult, %i, %c64 : i64
  sea.assume %lt
  %p = sea.ptr.add %a, %i : !sea.ptr<64>, i64
  %m1 = sea.store %m0[%p], %v inplace : !m, i8
  %j = sea.nondet "j" [3] : i64
  %lt2 = sea.icmp ult, %j, %c64 : i64
  sea.assume %lt2
  %q = sea.ptr.add %a, %j : !sea.ptr<64>, i64
  %m2 = sea.store %m1[%q], %v inplace : !m, i8
  sea.halt
}

// A 4-byte store, then a 1-byte store at the same pointer, the offset
// free: the first check can fail (sat); the second holds wherever the first
// did, so the range fold settles it with the first check as a fact
// (assert-facts=1): one part. An execution that fails the first check
// stops there, so the fold is exact.
// EARLIER: check-inb.range-fold: mode=on checks-folded=1 {{.*}}assert-facts=1
// EARLIER: check-inb.split: folded=0 parts=1
// EARLIER: check-inb.part: 0 id=0 {{.*}}result=sat
// EARLIER-NOT: check-inb.part:
// EARLIER: check-inb.discharges: none under=addr0-is-null,range-fold
// EARLIER: result: sat
// The fold's check assumes the first check: unsat.
// EARLIER-CHECK: check-inb.range-fold: mode=check {{.*}}assert-facts=1 {{.*}}checks=1
// EARLIER-CHECK: check-inb.parts: total=1 unsat=1 sat=0
// EARLIER-CHECK: check-inb.discharges: range-fold
sea.program @earlier {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c64 = sea.const 64 : i64
  %a = sea.malloc %c64 align 8 [1] : i64 -> !sea.ptr<64>
  %w = sea.const 1 : i32
  %v = sea.const 1 : i8
  %i = sea.nondet "i" [2] : i64
  %p = sea.ptr.add %a, %i : !sea.ptr<64>, i64
  %m1 = sea.store %m0[%p], %w inplace : !m, i32
  %m2 = sea.store %m1[%p], %v inplace : !m, i8
  sea.halt
}

// The other order: a later check is no fact for an earlier one. Both parts
// run, both sat; nothing folds, the output is the job's without the fold.
// LATER-NOT: check-inb.range-fold
// LATER: check-inb.split: folded=0 parts=2
// LATER: check-inb.part: 0 id=0 {{.*}}result=sat
// LATER: check-inb.part: 1 id=1 {{.*}}result=sat
// LATER: check-inb.discharges: none under=addr0-is-null{{$}}
sea.program @later {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c64 = sea.const 64 : i64
  %a = sea.malloc %c64 align 8 [1] : i64 -> !sea.ptr<64>
  %w = sea.const 1 : i32
  %v = sea.const 1 : i8
  %i = sea.nondet "i" [2] : i64
  %p = sea.ptr.add %a, %i : !sea.ptr<64>, i64
  %m1 = sea.store %m0[%p], %v inplace : !m, i8
  %m2 = sea.store %m1[%p], %w inplace : !m, i32
  sea.halt
}

// nsw is binding: x > 0 and y = x + 1 nsw give y > 0, so the offset is 0
// and the store is in bounds. The VC encoding wraps (x = 127 gives
// y = -128, offset 64): without the fold, sat. The fold uses the flag
// (wrap-flags=), and the answer rests on it. Check: the folds are checked
// with the flags as assumes (sea-wrap-flags mode=assume), so they hold.
// FLAGS-OFF: check-inb.parts: total=1 unsat=0 sat=1
// FLAGS-OFF: result: sat
// FLAGS-ON: check-inb.range-fold: mode=on checks-folded=1 {{.*}}wrap-flags={{[1-9][0-9]*}} checks=0
// FLAGS-ON: check-inb.split: folded=0 parts=0
// FLAGS-ON: check-inb.discharges: a-inb a-sep a-null a-nowrap under=addr0-is-null,range-fold{{$}}
// FLAGS-ON: result: unsat
// FLAGS-CHECK: check-inb.range-fold: mode=check checks-folded=0 {{.*}}wrap-flags={{[1-9][0-9]*}} checks={{[1-9][0-9]*}}
// FLAGS-CHECK: check-inb.parts: total=[[N:[1-9][0-9]*]] unsat=[[N]] sat=0
// FLAGS-CHECK: check-inb.discharges: range-fold under=
// FLAGS-CHECK: result: unsat
// The parts' lowering folds (--range-fold=on) that met a flag are counted
// on the split line and listed in under=.
// PART-FLAGS: check-inb.split: {{.*}}wrap-flags={{[1-9]}}
// PART-FLAGS: check-inb.discharges: {{.*}}under={{.*}}wrap-flags
// MAN-FLAGS: manifest {{.*}}'mode': 'on', 'wrap_flags': {{[1-9][0-9]*}}}
sea.program @flags {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c64 = sea.const 64 : i64
  %z = sea.const 0 : i64
  %c0 = sea.const 0 : i8
  %c1 = sea.const 1 : i8
  %a = sea.malloc %c64 align 8 [1] : i64 -> !sea.ptr<64>
  %v = sea.const 1 : i8
  %x = sea.nondet "x" [2] : i8
  %pos = sea.icmp sgt, %x, %c0 : i8
  sea.assume %pos
  %y = sea.add %x, %c1 nsw : i8
  %ypos = sea.icmp sgt, %y, %c0 : i8
  %off = sea.select %ypos, %z, %c64 : i64
  %p = sea.ptr.add %a, %off : !sea.ptr<64>, i64
  %m1 = sea.store %m0[%p], %v inplace : !m, i8
  sea.halt
}

// @gep: a sea.ptr.index nuw keeps its GEP flags: the check job's
// sea-wrap-flags leaves it, no internal error.
// GEP-CHECK-NOT: sea-wrap-flags.postcondition
// GEP-CHECK: check-inb.range-fold: mode=check
sea.program @gep {
  %m0 = sea.mem.nondet "m" [0] : !m
  %n = sea.const 96 : i64
  %p = sea.malloc %n align 8 [1] : i64 -> !sea.ptr<64>
  %i = sea.nondet "i" [2] : i64
  %three = sea.const 3 : i64
  %iok = sea.icmp ult, %i, %three : i64
  sea.assume %iok
  %a = sea.ptr.index %p [%i] strides [24] offset 8 inbounds nuw : !sea.ptr<64>, i64
  %x = sea.load %m0[%a] : !m -> i8
  %z = sea.const 0 : i8
  %ok = sea.icmp eq, %x, %z : i8
  sea.assert %ok
  sea.halt
}

// The manifest: the job's range fold, and range-fold in discharge.under.
// MAN: manifest {'checks_folded': 2, 'folds': 6, 'mode': 'on', 'wrap_flags': 0} 2 ['addr0-is-null', 'range-fold']

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
