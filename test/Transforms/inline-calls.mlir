// RUN: sea-opt %s --sea-inline-calls | FileCheck %s
// RUN: sea-opt %s --sea-inline-calls --mlir-print-debuginfo | FileCheck %s --check-prefix=LOC
// RUN: printf 'sea.func @f(%%%%x: i1) -> i1 {\n  sea.return %%%%x : i1\n}\nsea.program @q {\n  %%%%t = sea.const 1 : i1\n  %%%%c = sea.call @f(%%%%t) : (i1) -> i1\n  sea.assert %%%%c\n  sea.halt\n}\n' > %t.call.mlir
// RUN: not sea-opt %t.call.mlir --sea-vc-lower 2>&1 | FileCheck %s --check-prefix=REFUSE

// sea-inline-calls (docs/design/PureFunctions.md, section 3): every
// sea.call in a program, also in a sea.loop summary, a box body and in a
// copied macro body, becomes a copy of the callee's body; the copies are
// located callsite(<macro op> at <call>); the macros stay. The VC
// lowering refuses a call that was not inlined.

// REFUSE: [lower.call-op]

sea.func @in_range(%i: i32, %lo: i32, %hi: i32) -> i1 {
  %a = sea.icmp ule, %lo, %i : i32
  %b = sea.icmp ule, %i, %hi : i32
  %ok = sea.and %a, %b : i1 loc("specs.mlir":3:9)
  sea.return %ok : i1
}

sea.func @clamp(%x: i32, %hi: i32) -> (i32, i1) {
  %z = sea.const 0 : i32
  %in = sea.call @in_range(%x, %z, %hi) : (i32, i32, i32) -> i1 loc("specs.mlir":10:9)
  %v = sea.select %in, %x, %hi : i32
  sea.return %v, %in : i32, i1
}

sea.func @small(%t: i64) -> i1 {
  %c = sea.const 100 : i64
  %ok = sea.icmp ult, %t, %c : i64
  sea.return %ok : i1
}

// the macros stay; their bodies keep their calls
// CHECK: sea.func @clamp
// CHECK: sea.call @in_range

// CHECK-LABEL: sea.program @p
// CHECK-NOT: sea.call
// CHECK: %[[X:.*]] = sea.nondet "x"
// CHECK: %[[N:.*]] = sea.nondet "n"
// CHECK: %[[Z:.*]] = sea.const 0 : i32
// CHECK: %[[A:.*]] = sea.icmp ule, %[[Z]], %[[X]]
// CHECK: %[[B:.*]] = sea.icmp ule, %[[X]], %[[N]]
// CHECK: %[[IN:.*]] = sea.and %[[A]], %[[B]]
// CHECK: %[[V:.*]] = sea.select %[[IN]], %[[X]], %[[N]]
// CHECK: sea.assume %[[IN]]
// CHECK: sea.icmp ne, %[[V]], %[[N]]
// CHECK: sea.box.all
// CHECK-NOT: sea.call
// CHECK: sea.icmp ult
// CHECK: sea.yield
// CHECK: inv
// CHECK-NOT: sea.call
// CHECK: sea.and
// CHECK: sea.yield
// CHECK-NOT: sea.call
sea.program @p {
  %x = sea.nondet "x" [0] : i32
  %n = sea.nondet "n" [1] : i32
  %r:2 = sea.call @clamp(%x, %n) : (i32, i32) -> (i32, i1) loc("main.mlir":40:3)
  sea.assume %r#1
  %ne = sea.icmp ne, %r#0, %n : i32
  sea.assert %ne
  %n64 = sea.const 10 : i64
  %all = sea.box.all (%t) = (0) to (%n64) {
    %s = sea.call @small(%t) : (i64) -> i1
    sea.yield %s
  }
  sea.assert %all
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) ins(%n : i32) exits [^done] {
  ^h(%i: i32, %n_: i32):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^b, ^x
  ^b:
    %one = sea.const 1 : i32
    %i1 = sea.add %i, %one : i32
    sea.loop.next %i1 : i32
  ^x:
    sea.loop.exit 0
  } inv {
  ^bb0(%i: i32, %n_: i32):
    %z = sea.const 0 : i32
    %ok = sea.call @in_range(%i, %z, %n_) : (i32, i32, i32) -> i1
    sea.yield %ok
  }
^done:
  sea.halt
}

// the and of @in_range, inlined into @clamp's copy at the call of @p:
// LOC-DAG: #[[AND:loc[0-9]+]] = loc("specs.mlir":3:9)
// LOC-DAG: #[[CIN:loc[0-9]+]] = loc("specs.mlir":10:9)
// LOC-DAG: #[[CALL:loc[0-9]+]] = loc("main.mlir":40:3)
// LOC-DAG: #[[INNER:loc[0-9]+]] = loc(callsite(#[[CIN]] at #[[CALL]]))
// LOC-DAG: loc(callsite(#[[AND]] at #[[INNER]]))

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
