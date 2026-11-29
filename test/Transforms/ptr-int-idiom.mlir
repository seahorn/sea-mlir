// RUN: sea-opt %s --sea-ptr-int-idiom | FileCheck %s
// RUN: sea-opt %s --sea-ptr-int-idiom --sea-ptr-int-idiom | FileCheck %s --check-prefix=TWICE

// A choice between a pointer and null written through integers becomes a
// pointer select (with p's object: the assumption ptrint-provenance); every
// other sea.ptr.from_int stays.
!m = !sea.mem<!sea.ptr<64>, i8>

// select form, the 0 in the true arm (fd_bits.h's branchless select)
// CHECK-LABEL: sea.program @select_zero_true
// CHECK-SAME: sea.ptr_int_idiom = {"from-int-left" = 0 : i64, mask = 0 : i64, select = 1 : i64}
// CHECK: %[[P:.*]] = sea.alloca
// CHECK: %[[C:.*]] = sea.nondet "c"
// CHECK: %[[N:.*]] = sea.ptr.null : !sea.ptr<64>
// CHECK: %[[Q:.*]] = sea.select %[[C]], %[[N]], %[[P]] : !sea.ptr<64>
// CHECK: sea.load %{{.*}}[%[[Q]]]
// CHECK-NOT: sea.ptr.to_int
// CHECK-NOT: sea.ptr.from_int
sea.program @select_zero_true {
  %m0 = sea.mem.nondet "m" [0] : !m
  %n = sea.const 8 : i64
  %p = sea.alloca %n align 8 [1] : i64 -> !sea.ptr<64>
  %c = sea.nondet "c" [2] : i1
  %a = sea.ptr.to_int %p : !sea.ptr<64> to i64
  %z = sea.const 0 : i64
  %s = sea.select %c, %z, %a : i64
  %q = sea.ptr.from_int %s : i64 to !sea.ptr<64>
  %x = sea.load %m0[%q] : !m -> i8
  sea.halt
}

// select form, the 0 in the false arm; a 0 the folders compute counts
// CHECK-LABEL: sea.program @select_zero_false
// CHECK: %[[P:.*]] = sea.alloca
// CHECK: %[[C:.*]] = sea.nondet "c"
// CHECK: %[[N:.*]] = sea.ptr.null : !sea.ptr<64>
// CHECK: sea.select %[[C]], %[[P]], %[[N]] : !sea.ptr<64>
// CHECK-NOT: sea.ptr.from_int
sea.program @select_zero_false {
  %m0 = sea.mem.nondet "m" [0] : !m
  %n = sea.const 8 : i64
  %p = sea.alloca %n align 8 [1] : i64 -> !sea.ptr<64>
  %c = sea.nondet "c" [2] : i1
  %a = sea.ptr.to_int %p : !sea.ptr<64> to i64
  %z = sea.sub %n, %n : i64
  %s = sea.select %c, %a, %z : i64
  %q = sea.ptr.from_int %s : i64 to !sea.ptr<64>
  %x = sea.load %m0[%q] : !m -> i8
  sea.halt
}

// mask form, the mask first (aws byte_buf.c's speculation barrier)
// CHECK-LABEL: sea.program @mask_lhs
// CHECK-SAME: sea.ptr_int_idiom = {"from-int-left" = 0 : i64, mask = 1 : i64, select = 0 : i64}
// CHECK: %[[P:.*]] = sea.alloca
// CHECK: %[[B:.*]] = sea.nondet "b"
// CHECK: %[[N:.*]] = sea.ptr.null : !sea.ptr<64>
// CHECK: sea.select %[[B]], %[[P]], %[[N]] : !sea.ptr<64>
// CHECK-NOT: sea.sext
// CHECK-NOT: sea.and
// CHECK-NOT: sea.ptr.from_int
sea.program @mask_lhs {
  %m0 = sea.mem.nondet "m" [0] : !m
  %n = sea.const 8 : i64
  %p = sea.alloca %n align 8 [1] : i64 -> !sea.ptr<64>
  %b = sea.nondet "b" [2] : i1
  %mk = sea.sext %b : i1 to i64
  %a = sea.ptr.to_int %p : !sea.ptr<64> to i64
  %x = sea.and %mk, %a : i64
  %q = sea.ptr.from_int %x : i64 to !sea.ptr<64>
  %v = sea.load %m0[%q] : !m -> i8
  sea.halt
}

// mask form, the mask second; the address has another use: it stays
// CHECK-LABEL: sea.program @mask_rhs
// CHECK: %[[P:.*]] = sea.alloca
// CHECK: %[[B:.*]] = sea.nondet "b"
// CHECK: %[[A:.*]] = sea.ptr.to_int %[[P]]
// CHECK: %[[N:.*]] = sea.ptr.null : !sea.ptr<64>
// CHECK: sea.select %[[B]], %[[P]], %[[N]] : !sea.ptr<64>
// CHECK: sea.print "a" %[[A]]
// CHECK-NOT: sea.ptr.from_int
sea.program @mask_rhs {
  %m0 = sea.mem.nondet "m" [0] : !m
  %n = sea.const 8 : i64
  %p = sea.alloca %n align 8 [1] : i64 -> !sea.ptr<64>
  %b = sea.nondet "b" [2] : i1
  %mk = sea.sext %b : i1 to i64
  %a = sea.ptr.to_int %p : !sea.ptr<64> to i64
  %x = sea.and %a, %mk : i64
  %q = sea.ptr.from_int %x : i64 to !sea.ptr<64>
  %v = sea.load %m0[%q] : !m -> i8
  sea.print "a" %a : i64
  sea.halt
}

// An idiom whose pointer is the result of another idiom
// CHECK-LABEL: sea.program @nested
// CHECK-SAME: sea.ptr_int_idiom = {"from-int-left" = 0 : i64, mask = 0 : i64, select = 2 : i64}
// CHECK: %[[P:.*]] = sea.alloca
// CHECK: %[[C:.*]] = sea.nondet "c"
// CHECK: %[[C2:.*]] = sea.nondet "c2"
// CHECK: %[[N1:.*]] = sea.ptr.null : !sea.ptr<64>
// CHECK: %[[I:.*]] = sea.select %[[C]], %[[N1]], %[[P]] : !sea.ptr<64>
// CHECK: %[[N2:.*]] = sea.ptr.null : !sea.ptr<64>
// CHECK: %[[R:.*]] = sea.select %[[C2]], %[[N2]], %[[I]] : !sea.ptr<64>
// CHECK: sea.load %{{.*}}[%[[R]]]
// CHECK-NOT: sea.ptr.from_int
// CHECK-NOT: sea.ptr.to_int
sea.program @nested {
  %m0 = sea.mem.nondet "m" [0] : !m
  %n = sea.const 8 : i64
  %p = sea.alloca %n align 8 [1] : i64 -> !sea.ptr<64>
  %c = sea.nondet "c" [2] : i1
  %c2 = sea.nondet "c2" [3] : i1
  %a = sea.ptr.to_int %p : !sea.ptr<64> to i64
  %z = sea.const 0 : i64
  %s = sea.select %c, %z, %a : i64
  %q = sea.ptr.from_int %s : i64 to !sea.ptr<64>
  %a2 = sea.ptr.to_int %q : !sea.ptr<64> to i64
  %s2 = sea.select %c2, %z, %a2 : i64
  %r = sea.ptr.from_int %s2 : i64 to !sea.ptr<64>
  %x = sea.load %m0[%r] : !m -> i8
  sea.halt
}

// Not the idiom: each from_int stays, counted as left.
// CHECK-LABEL: sea.program @negative
// CHECK-SAME: sea.ptr_int_idiom = {"from-int-left" = 5 : i64, mask = 0 : i64, select = 0 : i64}
// CHECK-COUNT-5: sea.ptr.from_int
// CHECK-NOT: sea.ptr.null
sea.program @negative {
  %m0 = sea.mem.nondet "m" [0] : !m
  %n = sea.const 8 : i64
  %p = sea.alloca %n align 8 [1] : i64 -> !sea.ptr<64>
  %c = sea.nondet "c" [2] : i1
  %a = sea.ptr.to_int %p : !sea.ptr<64> to i64
  // a non-zero constant arm
  %one = sea.const 1 : i64
  %s1 = sea.select %c, %one, %a : i64
  %q1 = sea.ptr.from_int %s1 : i64 to !sea.ptr<64>
  // a mask that is not a sext of an i1: a sext of an i8
  %k8 = sea.nondet "k8" [3] : i8
  %mk8 = sea.sext %k8 : i8 to i64
  %x2 = sea.and %mk8, %a : i64
  %q2 = sea.ptr.from_int %x2 : i64 to !sea.ptr<64>
  // an arbitrary mask
  %mk = sea.nondet "mk" [4] : i64
  %x3 = sea.and %a, %mk : i64
  %q3 = sea.ptr.from_int %x3 : i64 to !sea.ptr<64>
  // no to_int
  %i = sea.nondet "i" [5] : i64
  %z = sea.const 0 : i64
  %s4 = sea.select %c, %z, %i : i64
  %q4 = sea.ptr.from_int %s4 : i64 to !sea.ptr<64>
  // a sext-of-i1 mask whose other operand is not a to_int
  %b = sea.nondet "b" [6] : i1
  %mkb = sea.sext %b : i1 to i64
  %x5 = sea.and %mkb, %i : i64
  %q5 = sea.ptr.from_int %x5 : i64 to !sea.ptr<64>
  %v1 = sea.load %m0[%q1] : !m -> i8
  %v2 = sea.load %m0[%q2] : !m -> i8
  %v3 = sea.load %m0[%q3] : !m -> i8
  %v4 = sea.load %m0[%q4] : !m -> i8
  %v5 = sea.load %m0[%q5] : !m -> i8
  sea.halt
}

// A second run finds nothing left to rewrite.
// TWICE-LABEL: sea.program @select_zero_true
// TWICE-SAME: "from-int-left" = 0 : i64, mask = 0 : i64, select = 0 : i64
// TWICE-LABEL: sea.program @mask_lhs
// TWICE-SAME: "from-int-left" = 0 : i64, mask = 0 : i64, select = 0 : i64
// TWICE-LABEL: sea.program @nested
// TWICE-SAME: "from-int-left" = 0 : i64, mask = 0 : i64, select = 0 : i64
// TWICE-LABEL: sea.program @negative
// TWICE-SAME: "from-int-left" = 5 : i64, mask = 0 : i64, select = 0 : i64

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
