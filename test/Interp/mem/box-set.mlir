// RUN: sea-run %s --program=stride1 --missing=zero | FileCheck %s --check-prefix=OK
// RUN: sea-run %s --program=keyed_stride --missing=zero | FileCheck %s --check-prefix=OK
// RUN: sea-run %s --program=empty --missing=zero | FileCheck %s --check-prefix=OK
// RUN: sea-run %s --program=clamp --missing=zero | FileCheck %s --check-prefix=OK
// RUN: sea-run %s --program=wrap --missing=zero | FileCheck %s --check-prefix=OK
// RUN: sea-run %s --program=ptr_piece --missing=zero | FileCheck %s --check-prefix=OK
// RUN: sea-run %s --program=shadow_stride --missing=zero | FileCheck %s --check-prefix=OK
// RUN: sea-opt %s --sea-apply-tracking | sea-run - --program=tracked --missing=zero | FileCheck %s --check-prefix=OK
// RUN: sea-opt %s --sea-apply-tracking | sea-run - --program=tracked_empty --missing=zero | FileCheck %s --check-prefix=OK
// RUN: not sea-run %s --program=out_of_bounds --missing=zero 2>&1 | FileCheck %s --check-prefix=OOB
// RUN: sea-run %s --program=out_of_bounds_empty --missing=zero | FileCheck %s --check-prefix=OK
// RUN: not sea-run %s --program=null --missing=zero 2>&1 | FileCheck %s --check-prefix=NULL
// RUN: not sea-run %s --program=limit --missing=zero 2>&1 | FileCheck %s --check-prefix=LIMIT
// RUN: not sea-run %s --program=not_inplace --missing=zero 2>&1 | FileCheck %s --check-prefix=INPLACE
// RUN: not sea-run %s --program=stride_exact --missing=zero 2>&1 | FileCheck %s --check-prefix=STRIDE
// RUN: sea-run %s --program=freed_shadow --missing=zero | FileCheck %s --check-prefix=OK
// RUN: not sea-run %s --program=freed_data --missing=zero 2>&1 | FileCheck %s --check-prefix=FREED

// sea.box.set (docs/design/BoxSet.md): cell p + s*t := f(t) for t < n,
// the clamp min(n, 2^(w-a)), data-memory checks as memset, none on a
// shadow memory.

// OK: status: halted
// OOB: out of bounds
// NULL: through the null pointer
// LIMIT: exceeds the interpreter limit
// INPLACE: in place only
// STRIDE: box-set.stride-layout
// FREED: after it was freed

!m8 = !sea.mem<!sea.addr<8>, i8>
!k8 = !sea.mem<!sea.addr<8>, i16, keyed>
!m4 = !sea.mem<!sea.addr<4>, i8>
!m = !sea.mem<!sea.ptr<64>, i8>
!s = !sea.mem<!sea.ptr<64>, i8, keyed>

// cells 10, 11, 12 := 3t + 1 = 1, 4, 7; 9 and 13 stay 0
sea.program @stride1 {
  %m0 = sea.mem.nondet "m" [0] : !m8
  %c10 = sea.const 10 : i8
  %a = sea.addr.from_int %c10 : i8 to !sea.addr<8>
  %n = sea.const 3 : i64
  %k3 = sea.const 3 : i64
  %k1 = sea.const 1 : i64
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n {
    %x = sea.mul %t, %k3 : i64
    %y = sea.add %x, %k1 : i64
    %v = sea.trunc %y : i64 to i8
    sea.yield %v : i8
  } inplace : !m8
  %c9 = sea.const 9 : i8
  %p9 = sea.addr.from_int %c9 : i8 to !sea.addr<8>
  %r = sea.load %m1[%p9] : !m8 -> i40
  // bytes 9..13 = 0, 1, 4, 7, 0
  %e = sea.const 117702912 : i40
  %ok = sea.icmp eq, %r, %e : i40
  sea.assert %ok
  sea.halt
}

// stride 4 on a keyed memory: cells 20, 24 := t + 5; 21..23 untouched
sea.program @keyed_stride {
  %z = sea.const 9 : i16
  %m0 = sea.mem.const %z : !k8
  %c20 = sea.const 20 : i8
  %a = sea.addr.from_int %c20 : i8 to !sea.addr<8>
  %n = sea.const 2 : i64
  %k5 = sea.const 5 : i64
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n stride 4 {
    %y = sea.add %t, %k5 : i64
    %v = sea.trunc %y : i64 to i16
    sea.yield %v : i16
  } inplace : !k8
  %c24 = sea.const 24 : i8
  %p24 = sea.addr.from_int %c24 : i8 to !sea.addr<8>
  %c22 = sea.const 22 : i8
  %p22 = sea.addr.from_int %c22 : i8 to !sea.addr<8>
  %x0 = sea.load %m1[%a] : !k8 -> i16
  %x1 = sea.load %m1[%p24] : !k8 -> i16
  %x2 = sea.load %m1[%p22] : !k8 -> i16
  %e5 = sea.const 5 : i16
  %e6 = sea.const 6 : i16
  %e9 = sea.const 9 : i16
  %o0 = sea.icmp eq, %x0, %e5 : i16
  %o1 = sea.icmp eq, %x1, %e6 : i16
  %o2 = sea.icmp eq, %x2, %e9 : i16
  %o = sea.and %o0, %o1 : i1
  %ok = sea.and %o, %o2 : i1
  sea.assert %ok
  sea.halt
}

// n = 0: nothing written, nothing checked (the address is null)
sea.program @empty {
  %m0 = sea.mem.nondet "m" [0] : !m
  %p = sea.ptr.null : !sea.ptr<64>
  %n = sea.const 0 : i64
  %m1 = sea.box.set %m0[%p] (%t) = 0 to %n {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  sea.halt
}

// w = 4, stride 4 (a = 2): at most 2^(4-2) = 4 cells, n = 100 clamps;
// cell 3 + 4t := t + 1, the first write of each cell wins (no wrap-around
// overwrite): cell 3 = 1, 7 = 2, 11 = 3, 15 = 4
sea.program @clamp {
  %z = sea.const 0 : i16
  %m0 = sea.mem.const %z : !sea.mem<!sea.addr<4>, i16, keyed>
  %c3 = sea.const 3 : i4
  %a = sea.addr.from_int %c3 : i4 to !sea.addr<4>
  %n = sea.const 100 : i64
  %k1 = sea.const 1 : i64
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n stride 4 {
    %y = sea.add %t, %k1 : i64
    %v = sea.trunc %y : i64 to i16
    sea.yield %v : i16
  } inplace : !sea.mem<!sea.addr<4>, i16, keyed>
  %x0 = sea.load %m1[%a] : !sea.mem<!sea.addr<4>, i16, keyed> -> i16
  %c15 = sea.const 15 : i4
  %p15 = sea.addr.from_int %c15 : i4 to !sea.addr<4>
  %x3 = sea.load %m1[%p15] : !sea.mem<!sea.addr<4>, i16, keyed> -> i16
  %e1 = sea.const 1 : i16
  %e4 = sea.const 4 : i16
  %o0 = sea.icmp eq, %x0, %e1 : i16
  %o3 = sea.icmp eq, %x3, %e4 : i16
  %ok = sea.and %o0, %o3 : i1
  sea.assert %ok
  sea.halt
}

// stride 1 from 14 in a 4-bit space, 3 cells: 14, 15, 0 (the index wraps)
sea.program @wrap {
  %m0 = sea.mem.nondet "m" [0] : !m4
  %c14 = sea.const 14 : i4
  %a = sea.addr.from_int %c14 : i4 to !sea.addr<4>
  %n = sea.const 3 : i64
  %k7 = sea.const 7 : i64
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n {
    %y = sea.add %t, %k7 : i64
    %v = sea.trunc %y : i64 to i8
    sea.yield %v : i8
  } inplace : !m4
  %c0 = sea.const 0 : i4
  %p0 = sea.addr.from_int %c0 : i4 to !sea.addr<4>
  %x = sea.load %m1[%p0] : !m4 -> i8
  %e = sea.const 9 : i8
  %ok = sea.icmp eq, %x, %e : i8
  sea.assert %ok
  sea.halt
}

// a pointer stored in an object, then box.set over its bytes: the cells
// hold integers again (a pointer piece there is gone, as under memset)
sea.program @ptr_piece {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c16 = sea.const 16 : i64
  %a = sea.alloca %c16 align 8 [1] : i64 -> !sea.ptr<64>
  %m1 = sea.store %m0[%a], %a inplace : !m, !sea.ptr<64>
  %n = sea.const 8 : i64
  %m2 = sea.box.set %m1[%a] (%t) = 0 to %n {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  %x = sea.load %m2[%a] : !m -> i64
  %e = sea.const 506097522914230528 : i64
  %ok = sea.icmp eq, %x, %e : i64
  sea.assert %ok
  sea.halt
}

// a pointer-indexed shadow memory, stride 8 past the object: no check
sea.program @shadow_stride {
  %z = sea.const 0 : i8
  %s0 = sea.mem.const %z shadow : !s
  %c4 = sea.const 4 : i64
  %a = sea.alloca %c4 align 8 [1] : i64 -> !sea.ptr<64>
  %n = sea.const 3 : i64
  %s1 = sea.box.set %s0[%a] (%t) = 0 to %n stride 8 {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !s
  %c16 = sea.const 16 : i64
  %q = sea.ptr.add %a, %c16 : !sea.ptr<64>, i64
  %x = sea.load %s1[%q] : !s -> i8
  %e = sea.const 2 : i8
  %ok = sea.icmp eq, %x, %e : i8
  sea.assert %ok
  sea.halt
}

// a tracked set marks its object
sea.program @tracked {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c4 = sea.const 4 : i64
  %a = sea.alloca %c4 align 8 [1] : i64 -> !sea.ptr<64>
  sea.tracking_on
  %n = sea.const 2 : i64
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  sea.tracking_off
  %mod = sea.mem.is_modified %m1[%a] : !m
  sea.assert %mod
  sea.halt
}

// n = 0 writes nothing: no mark
sea.program @tracked_empty {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c4 = sea.const 4 : i64
  %a = sea.alloca %c4 align 8 [1] : i64 -> !sea.ptr<64>
  sea.tracking_on
  %n = sea.const 0 : i64
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  sea.tracking_off
  %mod = sea.mem.is_modified %m1[%a] : !m
  %f = sea.const false
  %ok = sea.icmp eq, %mod, %f : i1
  sea.assert %ok
  sea.halt
}

// 5 cells of a 4-byte object: an error, before any cell is written
sea.program @out_of_bounds {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c4 = sea.const 4 : i64
  %a = sea.alloca %c4 align 8 [1] : i64 -> !sea.ptr<64>
  %n = sea.const 5 : i64
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  sea.halt
}

// one past the end, no cell: fine
sea.program @out_of_bounds_empty {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c4 = sea.const 4 : i64
  %a = sea.alloca %c4 align 8 [1] : i64 -> !sea.ptr<64>
  %q = sea.ptr.add %a, %c4 : !sea.ptr<64>, i64
  %n = sea.const 0 : i64
  %m1 = sea.box.set %m0[%q] (%t) = 0 to %n {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  sea.halt
}

sea.program @null {
  %m0 = sea.mem.nondet "m" [0] : !m
  %p = sea.ptr.null : !sea.ptr<64>
  %n = sea.const 1 : i64
  %m1 = sea.box.set %m0[%p] (%t) = 0 to %n {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  sea.halt
}

// 2^21 cells of a placed memory: over the interpreter's limit
sea.program @limit {
  %m0 = sea.mem.nondet "m" [0] : !sea.mem<!sea.addr<64>, i8>
  %c = sea.const 0 : i64
  %a = sea.addr.from_int %c : i64 to !sea.addr<64>
  %n = sea.const 2097152 : i64
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !sea.mem<!sea.addr<64>, i8>
  sea.halt
}

sea.program @not_inplace {
  %m0 = sea.mem.nondet "m" [0] : !m8
  %c10 = sea.const 10 : i8
  %a = sea.addr.from_int %c10 : i8 to !sea.addr<8>
  %n = sea.const 1 : i64
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } : !m8
  sea.halt
}

// a stride on a data memory of the exact layout: refused before the run
sea.program @stride_exact {
  %m0 = sea.mem.nondet "m" [0] : !m8
  %c10 = sea.const 10 : i8
  %a = sea.addr.from_int %c10 : i8 to !sea.addr<8>
  %n = sea.const 1 : i64
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n stride 2 {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !m8
  sea.halt
}

// a shadow memory: a freed object is no error
sea.program @freed_shadow {
  %z = sea.const 0 : i8
  %s0 = sea.mem.const %z shadow : !s
  %c4 = sea.const 4 : i64
  %a = sea.malloc %c4 align 8 [1] : i64 -> !sea.ptr<64>
  sea.free %a : !sea.ptr<64>
  %n = sea.const 2 : i64
  %s1 = sea.box.set %s0[%a] (%t) = 0 to %n {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !s
  sea.halt
}

// a data memory: a set in a freed object is a memory error
sea.program @freed_data {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c8 = sea.const 8 : i64
  %a = sea.malloc %c8 align 8 [1] : i64 -> !sea.ptr<64>
  sea.free %a : !sea.ptr<64>
  %n = sea.const 3 : i64
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
