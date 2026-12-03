// RUN: sea-opt %s | sea-opt | FileCheck %s
// RUN: sea-opt %s --mlir-print-op-generic | sea-opt | FileCheck %s

// sea.loop (docs/design/PureLoops.md): state, inputs, several exits, a
// nested loop, memory state; the custom form roundtrips, and the generic
// form parses back to it.

!m = !sea.mem<!sea.ptr<64>, i8>

// CHECK-LABEL: sea.program @fill
// CHECK: sea.loop iter(%{{.*}}, %{{.*}} : i32, !sea.mem<!sea.ptr<64>, i8>) ins(%{{.*}}, %{{.*}} : i32, !sea.ptr<64>) exits[^{{[a-z0-9]+}}, ^{{[a-z0-9]+}}] {
// CHECK: sea.loop.exit 1(%{{.*}} : i32)
// CHECK: sea.loop.next %{{.*}}, %{{.*}} : i32, !sea.mem<!sea.ptr<64>, i8>
// CHECK: sea.loop.exit 0(%{{.*}} : !sea.mem<!sea.ptr<64>, i8>)
// CHECK: ^{{.*}}(%{{.*}}: !sea.mem<!sea.ptr<64>, i8>):
sea.program @fill {
  %n = sea.nondet "n" [1] : i32
  %m0 = sea.mem.nondet "m" [2] : !m
  %s = sea.const 8 : i64
  %a = sea.alloca %s align 1 [3] : i64 -> !sea.ptr<64>
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %m0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>)
      exits [^done, ^brk] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %x = sea.nondet "x" [4] : i8
    %i64 = sea.zext %i : i32 to i64
    %p = sea.ptr.add %a_, %i64 : !sea.ptr<64>, i64
    %m1 = sea.store %m[%p], %x inplace : !m, i8
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    %z = sea.const 0 : i8
    %e = sea.icmp eq, %x, %z : i8
    sea.cond_br %e, ^b, ^nx
  ^b:
    sea.loop.exit 1 (%i1 : i32)
  ^nx:
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  }
^done(%m2: !m):
  sea.halt
^brk(%k: i32):
  sea.halt
}

// CHECK-LABEL: sea.program @nested
// CHECK: sea.loop iter(%{{.*}} : i32) exits[^{{.*}}] {
// CHECK: sea.loop iter(%{{.*}} : i32) ins(%{{.*}} : i32) exits[^{{.*}}] {
// CHECK: sea.loop.exit 0
// CHECK: sea.loop.next
sea.program @nested {
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) exits [^done] {
  ^h(%i: i32):
    %k = sea.const 2 : i32
    %lt = sea.icmp ult, %i, %k : i32
    sea.cond_br %lt, ^b, ^o
  ^b:
    %z = sea.const 0 : i32
    sea.loop iter(%z : i32) ins(%i : i32) exits [^next] {
    ^h2(%j: i32, %i_: i32):
      %l = sea.icmp ult, %j, %i_ : i32
      sea.cond_br %l, ^b2, ^o2
    ^b2:
      %one = sea.const 1 : i32
      %j1 = sea.add %j, %one : i32
      sea.loop.next %j1 : i32
    ^o2:
      sea.loop.exit 0
    }
  ^next:
    %one = sea.const 1 : i32
    %i1 = sea.add %i, %one : i32
    sea.loop.next %i1 : i32
  ^o:
    sea.loop.exit 0
  }
^done:
  sea.halt
}

// A loop without state, inputs or exits (it never ends normally).
// CHECK-LABEL: sea.program @forever
// CHECK: sea.loop exits[] {
// CHECK-NEXT: sea.loop.next
sea.program @forever {
  sea.loop exits [] {
    sea.loop.next
  }
}

// A branch consumes a memory version only on the edge that carries it:
// the state goes to ^x on one edge, and ^y exits with it (linear).
// CHECK-LABEL: sea.program @edge
// CHECK: sea.loop.exit 0(%{{.*}} : !sea.mem<!sea.addr<64>, i8>)
!a = !sea.mem<!sea.addr<64>, i8>
sea.program @edge {
  %m0 = sea.mem.nondet "m" [1] : !a
  %c = sea.nondet "c" [2] : i1
  sea.loop iter(%m0 : !a) ins(%c : i1) exits [^done] {
  ^h(%m: !a, %c_: i1):
    sea.cond_br %c_, ^x(%m : !a), ^y
  ^x(%p: !a):
    %z = sea.const 0 : i64
    %ad = sea.addr.from_int %z : i64 to !sea.addr<64>
    %v = sea.const 1 : i8
    %m2 = sea.store %p[%ad], %v inplace : !a, i8
    sea.loop.exit 0 (%m2 : !a)
  ^y:
    sea.loop.exit 0 (%m : !a)
  }
^done(%r: !a):
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
