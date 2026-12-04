// RUN: sea-opt %s | sea-opt | FileCheck %s
// The shadow key (docs/design/ShadowMemories.md): a base and a (w + 1)-bit
// offset; a key-indexed memory. Round-trips.

// CHECK-LABEL: sea.program @keys
// CHECK: sea.shadow.key %{{.*}}, %{{.*}} : !sea.ptr<64>, i65 -> !sea.key<64>
// CHECK: sea.shadow.key %{{.*}}, %{{.*}} : !sea.addr<8>, i9 -> !sea.key<8>
// CHECK: sea.mem.const %{{.*}} shadow : !sea.mem<!sea.key<64>, i8>
// CHECK: sea.load %{{.*}}[%{{.*}}] : !sea.mem<!sea.key<64>, i8> -> i8
// CHECK: sea.memset %{{.*}}[%{{.*}}], %{{.*}}, %{{.*}} inplace : !sea.mem<!sea.key<64>, i8>
sea.program @keys {
  %c8 = sea.const 8 : i64
  %o = sea.const 3 : i65
  %n = sea.const 2 : i129
  %z = sea.const 0 : i8
  %p = sea.alloca %c8 align 1 [0] : i64 -> !sea.ptr<64>
  %k = sea.shadow.key %p, %o : !sea.ptr<64>, i65 -> !sea.key<64>
  %c4 = sea.const 4 : i8
  %o8 = sea.const 3 : i9
  %a = sea.addr.from_int %c4 : i8 to !sea.addr<8>
  %k8 = sea.shadow.key %a, %o8 : !sea.addr<8>, i9 -> !sea.key<8>
  %m = sea.mem.const %z shadow : !sea.mem<!sea.key<64>, i8>
  %v = sea.load %m[%k] : !sea.mem<!sea.key<64>, i8> -> i8
  %m1 = sea.memset %m[%k], %z, %n inplace : !sea.mem<!sea.key<64>, i8>
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
