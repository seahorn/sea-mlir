// A firing whose premise is false on every execution, at a live access
// that leaves its object: the store at b + 16 * zext(x * x != 2) (b has 8
// bytes; x * x == 2 has no solution mod 2^64, so the offset is 16) is out of
// b on every execution, an A-INB violation (it lands in c, placed at
// b + 16), but not a numeral offset the rules would flag statically. The
// rules take the address to be in b and skip the store for the read of c
// (row.store-skip, cmp.diff-base): valid under the premise (the address in
// b), which no execution satisfies, and only a solver finds that out. --seam-check reports it as premise-false (exit 5),
// not as a vacuous premise.
// RUN: bash -c 'sea-vc %s --lower --seam --seam-check --brunch-stats > %t 2>&1; test $? -eq 5'
// RUN: FileCheck %s < %t
// The premise check bounded by an rlimit it cannot finish in: undecided, so
// the validity query (vacuous if the premise is unsat) is not run and the
// firing is unknown, never valid; status 0 (unknown firings do not change it).
// RUN: bash -c 'sea-vc %s --lower --seam --seam-check --seam-check-rlimit=1 > %t.rl 2>&1; test $? -eq 0'
// RUN: FileCheck %s --check-prefix=RL < %t.rl
// RL: seam-check-unknown: id={{[0-9]+}} rules={{.*}}row.store-skip,cmp.diff-base reason=premise-unknown premise-reason=rlimit{{$}}
// RL: seam-check: {{.*}}unknown=1 {{.*}}unknown-rlimit=1 premise-false=0{{$}}
// CHECK: [seam.check-premise-false]
// CHECK: {{^}}result: unknown
// CHECK-NOT: vacuous premise
// CHECK: seam-check-premise-false: id={{[0-9]+}} rules=row.store-skip,cmp.diff-base premises=A-SEP op=load loc={{.*}}check-premise-false.mlir:{{[0-9:]+}}{{$}}
// CHECK-NEXT: seam-check-lhs: select(store(
// CHECK-NEXT: seam-check-rhs: select(const-array(
// CHECK: seam-check: {{.*}}invalid=0 {{.*}}unexpressible=0 {{.*}}premise-false=1{{$}}
// CHECK-NOT: [seam.check-invalid]
// CHECK: [seam.check-premise-false]
// CHECK: BRUNCH_STAT status 5
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @premise_false {
  %z = sea.const 0 : i8
  %m0 = sea.mem.const %z : !m
  %c8 = sea.const 8 : i64
  %c16 = sea.const 16 : i64
  %b = sea.malloc %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %c = sea.malloc %c8 align 8 [2] : i64 -> !sea.ptr<64>
  %x = sea.nondet "x" [3] : i64
  %xx = sea.mul %x, %x : i64
  %c2 = sea.const 2 : i64
  %ne = sea.icmp ne, %xx, %c2 : i64
  %nz = sea.zext %ne : i1 to i64
  %o = sea.mul %nz, %c16 : i64
  %p = sea.ptr.add %b, %o : !sea.ptr<64>, i64
  %v9 = sea.const 9 : i8
  %m1 = sea.store %m0[%p], %v9 inplace : !m, i8
  %y = sea.load %m1[%c] : !m -> i8
  %ok = sea.icmp eq, %y, %z : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
