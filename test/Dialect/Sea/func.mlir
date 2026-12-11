// RUN: sea-opt %s | sea-opt | FileCheck %s
// RUN: sea-opt %s --mlir-print-op-generic | sea-opt | FileCheck %s

// Macros (docs/design/PureFunctions.md): sea.func, a named expression over
// integers, called with sea.call from a program block, a sea.box.all body,
// a sea.loop summary (inv) and another macro. The custom form roundtrips,
// and the generic form parses back to it.

// CHECK-LABEL: sea.func @in_range(%{{.*}}: i32, %{{.*}}: i32, %{{.*}}: i32) -> i1
// CHECK: sea.return %{{.*}} : i1
sea.func @in_range(%i: i32, %lo: i32, %hi: i32) -> i1 {
  %a = sea.icmp ule, %lo, %i : i32
  %b = sea.icmp ule, %i, %hi : i32
  %ok = sea.and %a, %b : i1
  sea.return %ok : i1
}

// a select is the conditional; two results; a call of another macro
// CHECK-LABEL: sea.func private @clamp
// CHECK: sea.call @in_range(%{{.*}}, %{{.*}}, %{{.*}}) : (i32, i32, i32) -> i1
// CHECK: sea.return %{{.*}}, %{{.*}} : i32, i1
sea.func private @clamp(%x: i32, %hi: i32) -> (i32, i1) {
  %z = sea.const 0 : i32
  %in = sea.call @in_range(%x, %z, %hi) : (i32, i32, i32) -> i1
  %v = sea.select %in, %x, %hi : i32
  sea.return %v, %in : i32, i1
}

// i64 macro for a box index
sea.func @small(%t: i64) -> i1 {
  %c = sea.const 100 : i64
  %ok = sea.icmp ult, %t, %c : i64
  sea.return %ok : i1
}

// CHECK-LABEL: sea.program @uses
sea.program @uses {
  %n = sea.nondet "n" [0] : i32
  %x = sea.nondet "x" [1] : i32
  // CHECK: sea.call @clamp(%{{.*}}, %{{.*}}) : (i32, i32) -> (i32, i1)
  %v:2 = sea.call @clamp(%x, %n) : (i32, i32) -> (i32, i1)
  sea.assume %v#1
  // CHECK: sea.box.all
  // CHECK: sea.call @small
  %n64 = sea.const 10 : i64
  %all = sea.box.all (%t) = (0) to (%n64) {
    %s = sea.call @small(%t) : (i64) -> i1
    sea.yield %s
  }
  sea.assert %all
  // CHECK: sea.loop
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
    // CHECK: inv
    // CHECK: sea.call @in_range
    %z = sea.const 0 : i32
    %ok = sea.call @in_range(%i, %z, %n_) : (i32, i32, i32) -> i1
    sea.yield %ok
  }
^done:
  sea.halt
}

// a program function's address: the name need not resolve
// CHECK-LABEL: sea.program @addr
sea.program @addr {
  // CHECK: sea.func_addr @abort
  %f = sea.func_addr @abort : !sea.ptr<64>
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
