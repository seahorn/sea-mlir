// RUN: sea-opt %s | sea-opt | FileCheck %s
// RUN: sea-opt %s --mlir-print-op-generic | sea-opt | FileCheck %s

// The context of a site (docs/design/Unroll.md, "Names"): `ctx [...]`
// after the site, on every site op; one site in two contexts is two
// sites; the empty context prints nothing.

// CHECK-LABEL: sea.program @sites
sea.program @sites {
  // CHECK: sea.nondet "nd" [7] ctx [3, 0] : i32
  %x = sea.nondet "nd" [7] ctx [3, 0] : i32
  // CHECK: sea.nondet "nd" [7] ctx [3, 1] : i32
  %y = sea.nondet "nd" [7] ctx [3, 1] : i32
  // CHECK: sea.nondet "nd" [7] : i32
  %z = sea.nondet "nd" [7] : i32
  // CHECK: sea.struct.nondet "u" [8] ctx [1] :
  %s = sea.struct.nondet "u" [8] ctx [1] : !sea.struct<i16, i32>
  // CHECK: sea.mem.nondet "heap" [9] ctx [2] :
  %m = sea.mem.nondet "heap" [9] ctx [2] : !sea.mem<!sea.addr<64>, i8>
  %i = sea.nondet "nd" [1] : i64
  %p = sea.addr.from_int %i : i64 to !sea.addr<64>
  %n = sea.const 4 : i64
  // CHECK: sea.memhavoc {{.*}} [10] ctx [0] inplace tracked :
  %h = sea.memhavoc %m[%p], %n [10] ctx [0] inplace tracked : !sea.mem<!sea.addr<64>, i8>
  // CHECK: sea.alloca {{.*}} [11] ctx [4, 5] label "o" :
  %a = sea.alloca %n align 4 [11] ctx [4, 5] label "o" : i64 -> !sea.ptr<64>
  // CHECK: sea.malloc {{.*}} [12] ctx [0] :
  %b = sea.malloc %n align 8 [12] ctx [0] : i64 -> !sea.ptr<64>
  // CHECK: sea.ptr.nondet "q" [13] ctx [6] :
  %q = sea.ptr.nondet "q" [13] ctx [6] : !sea.ptr<64>
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
