// RUN: sea-vc %s --lower --program=wide --replay-original 2>&1 | FileCheck %s
// RUN: sea-vc %s --lower --program=symset --replay-original 2>&1 | FileCheck %s
// Keys made by sea-lower-shadow (zero-extended w-bit offsets) step through
// the cells of an access or a range without carry (sea-split-wide-access,
// sea-expand-memset without --seam; docs/design/ShadowMemories.md).
// CHECK-NOT: shadow.key-step
// CHECK: replay.original: status=assert-failed {{.*}}match=yes
// CHECK: result: sat
!m = !sea.mem<!sea.ptr<8>, i8>

// A two-byte tag written at offset 255 of a one-byte object, read back at
// its second byte's neighbour object: the split access steps the key
// within its spare bit.
sea.program @wide {
  %c1 = sea.const 1 : i8
  %c255 = sea.const 255 : i8
  %z = sea.const 0 : i8
  %v = sea.const 772 : i16
  %a = sea.alloca %c1 align 1 [0] : i8 -> !sea.ptr<8>
  %b = sea.alloca %c1 align 1 [1] : i8 -> !sea.ptr<8>
  %q = sea.ptr.add %a, %c255 : !sea.ptr<8>, i8
  %S0 = sea.mem.const %z shadow : !m
  %S1 = sea.store %S0[%q], %v inplace : !m, i16
  %t = sea.load %S1[%b] : !m -> i8
  %ok = sea.icmp ne, %t, %z : i8
  sea.assert %ok
  sea.halt
}

// A memset of a symbolic length up to 2 from offset 255 (expanded into a
// bounded store chain without --seam); b's tag stays 0.
sea.program @symset {
  %c1 = sea.const 1 : i8
  %c2 = sea.const 2 : i8
  %c255 = sea.const 255 : i8
  %z = sea.const 0 : i8
  %v = sea.const 7 : i8
  %a = sea.alloca %c1 align 1 [0] : i8 -> !sea.ptr<8>
  %b = sea.alloca %c1 align 1 [1] : i8 -> !sea.ptr<8>
  %n = sea.nondet "n" [2] : i8
  %r = sea.icmp ule, %n, %c2 : i8
  sea.assume %r
  %q = sea.ptr.add %a, %c255 : !sea.ptr<8>, i8
  %S0 = sea.mem.const %z shadow : !m
  %S1 = sea.memset %S0[%q], %v, %n inplace : !m
  %t = sea.load %S1[%b] : !m -> i8
  %ok = sea.icmp ne, %t, %z : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
