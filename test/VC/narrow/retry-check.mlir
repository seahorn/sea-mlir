// The checks of a run that is retried do not count for the answer
// (tools/sea-vc/CheckResults.h). The run under A-PTRINT narrows the read
// through the loaded pointer %q, whose index the check cannot settle at this
// resource limit; its sat asks for a run with the exact companion, which
// narrows only the read at %ai, proved without a solver: the counterexample
// stands, with exit status 0.
// RUN: sea-vc %s --program=retry_check --lower --seam --narrow-offsets --ptr-companion=assume --narrow-check --narrow-check-rlimit=1 > %t.out 2>&1
// RUN: FileCheck %s < %t.out
// RUN: grep -c '^narrow-check: ' %t.out | FileCheck %s --check-prefix=ONE
// the retried run narrowed two reads, the answering run one
// CHECK: assume.a-inb: narrow-reads=2
// CHECK: running again with --ptr-companion=exact
// CHECK: assume.a-inb: narrow-reads=1
// CHECK-NOT: check-retried-run:
// CHECK-NOT: narrow-check-unknown:
// CHECK: {{^}}result: sat
// CHECK-NOT: narrow-check-unknown:
// CHECK: narrow-check: indices=1 checked=1 valid=1 invalid=0 unknown=0
// ONE: {{^}}1{{$}}

// A check the answering run leaves open counts: one index, not also the one
// of the retried run (exit status 7, no verdict). The two parts of a split
// add up: one index each.
// RUN: bash -c 'sea-vc %S/runs.mlir --lower --seam --narrow-offsets --ptr-companion=assume --narrow-check --narrow-check-rlimit=1 > %t.open 2>&1; test $? -eq 7'
// RUN: FileCheck %s --check-prefix=OPEN < %t.open
// RUN: grep -c '^narrow-check: ' %t.open | FileCheck %s --check-prefix=ONE
// OPEN: {{^}}result: unknown
// OPEN: Error: 1 narrowed read index(es) {{.*}}[vc.narrow-check-unproven]
// RUN: bash -c 'sea-vc %S/runs.mlir --lower --seam --narrow-offsets --ptr-companion=assume --narrow-check --narrow-check-rlimit=1 --split=nd.4 --split-stop-on-sat=0 > %t.split 2>&1; test $? -eq 7'
// RUN: FileCheck %s --check-prefix=SPLIT < %t.split
// RUN: grep -c '^narrow-check: ' %t.split | FileCheck %s --check-prefix=TWO
// SPLIT: {{^}}result: unknown
// SPLIT: Error: 2 narrowed read index(es) {{.*}}[vc.narrow-check-unproven]
// TWO: {{^}}2{{$}}

// A wrong rewriting is a bug of the tool whichever run it is found in: both
// runs count (exit status 5), and the lines of the retried run are marked.
// RUN: bash -c 'sea-vc %s --program=retry_check_sub --lower --seam --ptr-companion=assume --seam-check --seam-plant-bug=sub.const > %t.invalid 2>&1; test $? -eq 5'
// RUN: FileCheck %s --check-prefix=INVALID < %t.invalid
// INVALID: {{^}}result: unknown
// INVALID: check-retried-run: begin (sat under A-PTRINT)
// INVALID: seam-check-invalid: {{.*}}rules=sub.const
// INVALID: seam-check: {{.*}} invalid=1
// INVALID-NEXT: check-retried-run: end
// INVALID: seam-check-invalid: {{.*}}rules=sub.const
// INVALID: seam-check: {{.*}} invalid=1
// INVALID-NOT: check-retried-run
// INVALID: Error: 2 rule firing(s) {{.*}}[seam.check-invalid]
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @retry_check {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c16 = sea.const 16 : i64
  %a = sea.malloc %c16 align 16 [1] : i64 -> !sea.ptr<64>
  %c = sea.malloc %c16 align 16 [2] : i64 -> !sea.ptr<64>
  %i = sea.nondet "i" [3] : i64
  %iok = sea.icmp ult, %i, %c16 : i64
  sea.assume %iok
  %c8 = sea.const 8 : i64
  %j = sea.nondet "j" [6] : i64
  %jok = sea.icmp ule, %j, %c8 : i64
  sea.assume %jok
  %cj = sea.ptr.add %c, %j : !sea.ptr<64>, i64
  %ai = sea.ptr.add %a, %i : !sea.ptr<64>, i64
  %ma = sea.store %m0[%c], %a inplace : !m, !sea.ptr<64>
  %m1 = sea.store %ma[%cj], %ai inplace : !m, !sea.ptr<64>
  %q = sea.load %m1[%c] : !m -> !sea.ptr<64>
  %y = sea.load %m1[%q] : !m -> i8
  %x = sea.load %m1[%ai] : !m -> i8
  %z = sea.const 0 : i8
  %ok1 = sea.icmp eq, %y, %z : i8
  %ok2 = sea.icmp eq, %x, %z : i8
  %ok = sea.or %ok1, %ok2 : i1
  sea.assert %ok
  sea.halt
}
// A counterexample as in runs.mlir, with a subtraction for --seam-plant-bug.
sea.program @retry_check_sub {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c16 = sea.const 16 : i64
  %a = sea.malloc %c16 align 16 [1] : i64 -> !sea.ptr<64>
  %c = sea.malloc %c16 align 16 [2] : i64 -> !sea.ptr<64>
  %i = sea.nondet "i" [3] : i64
  %iok = sea.icmp ult, %i, %c16 : i64
  sea.assume %iok
  %m1 = sea.store %m0[%c], %a inplace : !m, !sea.ptr<64>
  %q = sea.load %m1[%c] : !m -> !sea.ptr<64>
  %o = sea.const 1 : i64
  %j = sea.sub %i, %o : i64
  %qi = sea.ptr.add %q, %i : !sea.ptr<64>, i64
  %ai = sea.ptr.add %a, %i : !sea.ptr<64>, i64
  %x = sea.load %m1[%ai] : !m -> i8
  %y = sea.load %m1[%qi] : !m -> i8
  %w = sea.nondet "w" [4] : i1
  %z = sea.const 0 : i8
  %one = sea.const 1 : i8
  %v = sea.select %w, %z, %one : i8
  %m2 = sea.store %m1[%qi], %v inplace : !m, i8
  %x0 = sea.load %m2[%a] : !m -> i8
  %jz = sea.icmp eq, %j, %c16 : i64
  %ok0 = sea.icmp eq, %x0, %z : i8
  %ok = sea.or %ok0, %jz : i1
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
