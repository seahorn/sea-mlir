// RUN: sea-run %s --program=key --missing=zero | FileCheck %s --check-prefix=KEY
// RUN: sea-run %s --program=key_other --missing=zero | FileCheck %s --check-prefix=OTHER
// RUN: not sea-run %s --program=base_offset 2>&1 | FileCheck %s --check-prefix=BASE
// RUN: not sea-run %s --program=step 2>&1 | FileCheck %s --check-prefix=STEP
// RUN: not sea-run %s --program=many 2>&1 | FileCheck %s --check-prefix=MANY
// A sea.shadow.key in a sea.box.all body is the key outside the box,
// (object << (w + 1)) | offset, with the same refusals
// (docs/design/ShadowMemories.md, 3.1). Before, the body dropped the
// base's object: the keys were plain offsets, cells of no object.

// A 1 stored at key (p, 3) outside the box is read by the body at index
// 3: the conjunction "every cell is 0" is false there.
// KEY: status: assert-failed
// KEY: box-all-false: index=(3)
!k = !sea.key<64>
!m = !sea.mem<!sea.key<64>, i8>
sea.program @key {
  %c8 = sea.const 8 : i64
  %z = sea.const 0 : i8
  %one = sea.const 1 : i8
  %p = sea.alloca %c8 align 8 [3] : i64 -> !sea.ptr<64>
  %S0 = sea.mem.const %z shadow : !m
  %o3 = sea.const 3 : i65
  %k3 = sea.shadow.key %p, %o3 : !sea.ptr<64>, i65 -> !k
  %S1 = sea.store %S0[%k3], %one inplace : !m, i8
  %all = sea.box.all (%i) = (0) to (%c8) {
    %o = sea.zext %i : i64 to i65
    %k = sea.shadow.key %p, %o : !sea.ptr<64>, i65 -> !k
    %x = sea.load %S1[%k] : !m -> i8
    %e = sea.icmp eq, %x, %z : i8
    sea.yield %e
  }
  sea.assert %all
  sea.halt
}

// The keys of another object are other cells: the body reads q's keys,
// all 0, while p's key 3 holds 1.
// OTHER: status: halted
sea.program @key_other {
  %c8 = sea.const 8 : i64
  %z = sea.const 0 : i8
  %one = sea.const 1 : i8
  %p = sea.alloca %c8 align 8 [3] : i64 -> !sea.ptr<64>
  %q = sea.alloca %c8 align 8 [4] : i64 -> !sea.ptr<64>
  %S0 = sea.mem.const %z shadow : !m
  %o3 = sea.const 3 : i65
  %k3 = sea.shadow.key %p, %o3 : !sea.ptr<64>, i65 -> !k
  %S1 = sea.store %S0[%k3], %one inplace : !m, i8
  %all = sea.box.all (%i) = (0) to (%c8) {
    %o = sea.zext %i : i64 to i65
    %k = sea.shadow.key %q, %o : !sea.ptr<64>, i65 -> !k
    %x = sea.load %S1[%k] : !m -> i8
    %e = sea.icmp eq, %x, %z : i8
    sea.yield %e
  }
  sea.assert %all
  sea.halt
}

// A base past the start of its object, in the body: refused as outside.
// BASE: message: sea.shadow.key: the base is not the start of an object (offset 4 in stack.0)
!k8 = !sea.key<8>
!m8 = !sea.mem<!sea.key<8>, i8>
sea.program @base_offset {
  %c8 = sea.const 8 : i8
  %c4 = sea.const 4 : i8
  %c1 = sea.const 1 : i64
  %z = sea.const 0 : i8
  %p = sea.alloca %c8 align 1 [0] : i8 -> !sea.ptr<8>
  %q = sea.ptr.add %p, %c4 : !sea.ptr<8>, i8
  %S0 = sea.mem.const %z shadow : !m8
  %all = sea.box.all (%i) = (0) to (%c1) {
    %o = sea.trunc %i : i64 to i9
    %k = sea.shadow.key %q, %o : !sea.ptr<8>, i9 -> !k8
    %x = sea.load %S0[%k] : !m8 -> i8
    %e = sea.icmp eq, %x, %z : i8
    sea.yield %e
  }
  sea.assert %all
  sea.halt
}

// A two-cell load at offset 511, the largest 9-bit offset, in the body:
// its second cell would carry into the base.
// STEP: message: shadow key step: offset 511 + 1 carries out of the key's 9 offset bits into its base
sea.program @step {
  %c8 = sea.const 8 : i8
  %c1 = sea.const 1 : i64
  %z = sea.const 0 : i16
  %z8 = sea.const 0 : i8
  %p = sea.alloca %c8 align 1 [0] : i8 -> !sea.ptr<8>
  %S0 = sea.mem.const %z8 shadow : !m8
  %all = sea.box.all (%i) = (0) to (%c1) {
    %o = sea.const 511 : i9
    %k = sea.shadow.key %p, %o : !sea.ptr<8>, i9 -> !k8
    %x = sea.load %S0[%k] : !m8 -> i16
    %e = sea.icmp eq, %x, %z : i16
    sea.yield %e
  }
  sea.assert %all
  sea.halt
}

// Four objects at a 2-bit base: the fourth has no key, in the body as
// outside.
// MANY: message: sea.shadow.key: object 4 has no key in 2 base bits
!m2 = !sea.mem<!sea.key<2>, i8>
sea.program @many {
  %c1 = sea.const 1 : i2
  %one = sea.const 1 : i64
  %z = sea.const 0 : i8
  %a1 = sea.alloca %c1 align 1 [1] : i2 -> !sea.ptr<2>
  %a2 = sea.alloca %c1 align 1 [2] : i2 -> !sea.ptr<2>
  %a3 = sea.alloca %c1 align 1 [3] : i2 -> !sea.ptr<2>
  %a4 = sea.alloca %c1 align 1 [4] : i2 -> !sea.ptr<2>
  %S0 = sea.mem.const %z shadow : !m2
  %all = sea.box.all (%i) = (0) to (%one) {
    %o = sea.trunc %i : i64 to i3
    %k = sea.shadow.key %a4, %o : !sea.ptr<2>, i3 -> !sea.key<2>
    %x = sea.load %S0[%k] : !m2 -> i8
    %e = sea.icmp eq, %x, %z : i8
    sea.yield %e
  }
  sea.assert %all
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
