// RUN: sea-run %s --program=abstract | FileCheck %s
// RUN: sea-run %s --program=placed --trace | FileCheck %s --check-prefix=PLACED
// sea.shadow.key (docs/design/ShadowMemories.md): keys of a key-indexed
// shadow memory. Abstract: (object, offset), so the same offset of two
// objects is two cells; placed: concat(base address, offset).
!k = !sea.key<64>
!m = !sea.mem<!sea.key<64>, i8>

// CHECK: status: halted
sea.program @abstract {
  %c8 = sea.const 8 : i64
  %o3 = sea.const 3 : i65
  %z = sea.const 0 : i8
  %one = sea.const 1 : i8
  %p = sea.alloca %c8 align 1 [0] : i64 -> !sea.ptr<64>
  %q = sea.alloca %c8 align 1 [1] : i64 -> !sea.ptr<64>
  %kp = sea.shadow.key %p, %o3 : !sea.ptr<64>, i65 -> !k
  %kq = sea.shadow.key %q, %o3 : !sea.ptr<64>, i65 -> !k
  %S0 = sea.mem.const %z shadow : !m
  %S1 = sea.store %S0[%kp], %one inplace : !m, i8
  %a = sea.load %S1[%kp] : !m -> i8
  %b = sea.load %S1[%kq] : !m -> i8
  %ea = sea.icmp eq, %a, %one : i8
  %eb = sea.icmp eq, %b, %z : i8
  %ok = sea.and %ea, %eb : i1
  sea.assert %ok
  sea.halt
}

// 4 above 3 in 9 bits: 4 * 512 + 3.
// PLACED: sea.shadow.key {{.*}} : !sea.key<8> = 2051
// PLACED: status: halted
sea.program @placed {
  %c4 = sea.const 4 : i8
  %o3 = sea.const 3 : i9
  %a = sea.addr.from_int %c4 : i8 to !sea.addr<8>
  %k = sea.shadow.key %a, %o3 : !sea.addr<8>, i9 -> !sea.key<8>
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
