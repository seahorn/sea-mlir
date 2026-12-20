// RUN: sea-opt %s | sea-opt | FileCheck %s
// RUN: sea-opt %s --mlir-print-op-generic | sea-opt | FileCheck %s

// Procedures (docs/design/Procedures.md): seaimp.proc, seaimp.return,
// seaimp.call print as they parse.

// CHECK-LABEL: seaimp.proc @clamp(%arg0: i32, %arg1: i32) -> i32
seaimp.proc @clamp(%x: i32, %hi: i32) -> i32 {
  // CHECK: seaimp.var "t" [0] : !seaimp.var<i32>
  %t = seaimp.var "t" [0] : !seaimp.var<i32>
  %gt = sea.icmp sgt, %x, %hi : i32
  sea.cond_br %gt, ^big, ^small
^big:
  // CHECK: seaimp.return %arg1 : i32
  seaimp.return %hi : i32
^small:
  %n = sea.nondet "nd_int" [1] : i32
  %le = sea.icmp sle, %n, %x : i32
  sea.assume %le
  seaimp.set %t, %n : !seaimp.var<i32>
  %v = seaimp.get %t : !seaimp.var<i32>
  seaimp.return %v : i32
}

// No results, a pointer and a float argument, a loop, a macro call.
// CHECK-LABEL: seaimp.proc private @check(%arg0: !sea.ptr<64>, %arg1: f32, %arg2: i8)
seaimp.proc private @check(%p: !sea.ptr<64>, %f: f32, %n: i8) {
  %z = sea.const 0 : i8
  sea.br ^head(%z : i8)
^head(%i: i8):
  %lt = sea.icmp ult, %i, %n : i8
  sea.cond_br %lt, ^body, ^done
^body:
  %one = sea.const 1 : i8
  %j = sea.call @inc(%i, %one) : (i8, i8) -> i8
  sea.br ^head(%j : i8)
^done:
  %ok = sea.icmp ule, %i, %n : i8
  sea.assert %ok
  // CHECK: seaimp.return{{$}}
  seaimp.return
}

// A procedure that always blocks: no seaimp.return.
// CHECK-LABEL: seaimp.proc @stop()
seaimp.proc @stop() {
  %f = sea.const 0 : i1
  sea.assume %f
  sea.br ^loop
^loop:
  sea.br ^loop
}

sea.func @inc(%a: i8, %b: i8) -> i8 {
  %s = sea.add %a, %b : i8
  sea.return %s : i8
}

// CHECK-LABEL: sea.program @main
sea.program @main {
  %a = sea.nondet "nd_int" [0] : i32
  %b = sea.nondet "nd_int" [1] : i32
  // CHECK: %[[R:.*]] = seaimp.call @clamp(%{{.*}}, %{{.*}}) : (i32, i32) -> i32
  %r = seaimp.call @clamp(%a, %b) : (i32, i32) -> i32
  %p = sea.ptr.null : !sea.ptr<64>
  %f = sea.nondet "nd_float" [2] : f32
  %n = sea.const 3 : i8
  // CHECK: seaimp.call @check(%{{.*}}, %{{.*}}, %{{.*}}) : (!sea.ptr<64>, f32, i8) -> ()
  seaimp.call @check(%p, %f, %n) : (!sea.ptr<64>, f32, i8) -> ()
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
