// RUN: sea-opt %s | sea-opt | FileCheck %s
// RUN: sea-opt %s --mlir-print-op-generic | sea-opt | FileCheck %s

// A sea.loop summary (docs/design/PureLoops.md, "Formal semantics and
// summaries"): `inv` over (state, ins), `post j` over (ins, s0, v_j) for
// some exits; a memory state with an integer invariant; the summary entry
// `*` of a site context. The custom form roundtrips, and the generic form
// parses back to it.

!m = !sea.mem<!sea.addr<64>, i8>

// CHECK-LABEL: sea.program @count
// CHECK: sea.loop iter(
// CHECK: sea.loop.exit 1(
// CHECK: } inv {
// CHECK-NEXT: ^{{.*}}(%{{.*}}: i32, %{{.*}}: !sea.mem<!sea.addr<64>, i8>, %{{.*}}: i32):
// CHECK: sea.yield
// CHECK-NOT: post 0
// CHECK: } post 1 {
// CHECK-NEXT: ^{{.*}}(%{{.*}}: i32, %{{.*}}: i32, %{{.*}}: !sea.mem<!sea.addr<64>, i8>, %{{.*}}: i32):
// CHECK: sea.yield
// CHECK: sea.nondet "y" [9] ctx [*] : i32
// CHECK: sea.nondet "z" [9] ctx [2, *] : i32
sea.program @count {
  %n = sea.nondet "n" [1] : i32
  %m0 = sea.mem.nondet "m" [2] : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %m0 : i32, !m) ins(%n : i32) exits [^done, ^brk] {
  ^head(%i: i32, %m: !m, %n_: i32):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %x = sea.nondet "x" [3] : i32
    %b = sea.trunc %x : i32 to i1
    sea.cond_br %b, ^stop, ^go
  ^stop:
    sea.loop.exit 1 (%i : i32)
  ^go:
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  } inv {
  ^bb0(%i: i32, %m: !m, %n_: i32):
    %ok = sea.icmp ule, %i, %n_ : i32
    sea.yield %ok
  } post 1 {
  ^bb0(%n_: i32, %i0: i32, %m0_: !m, %v: i32):
    %ok = sea.icmp ult, %v, %n_ : i32
    sea.yield %ok
  }
^done(%m2: !m):
  %y = sea.nondet "y" [9] ctx [*] : i32
  %z = sea.nondet "z" [9] ctx [2, *] : i32
  sea.halt
^brk(%r: i32):
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
