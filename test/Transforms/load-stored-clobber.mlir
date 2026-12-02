// load(store(m, a, v), a) -> v is not made when an in-place consumer of the
// store's result may run before the load and may write the cells it reads
// (the in-place interpreter would read what that consumer wrote: a broken
// Mem-SSA no-clobber claim the replay reports, which forwarding would
// hide). A consumer that provably writes elsewhere (same SSA root plus
// constant offsets, or constant addresses, with ranges disjoint mod 2^w)
// does not block.
// RUN: sea-opt %s --split-input-file --canonicalize 2>/dev/null | FileCheck %s
// RUN: sea-opt %s --split-input-file --sea-canonicalize 2>/dev/null | FileCheck %s

!am = !sea.mem<!sea.addr<64>, i8>

// Every consumer before the load writes outside [a, a + 4): forwarded.
// CHECK-LABEL: sea.program @fold_disjoint
// CHECK-NOT: sea.load
sea.program @fold_disjoint {
  %m = sea.mem.nondet "m" [0] : !am
  %v = sea.nondet "v" [1] : i32
  %k = sea.nondet "k" [2] : i64
  %a = sea.addr.from_int %k : i64 to !sea.addr<64>
  %c4 = sea.const 4 : i64
  %c8 = sea.const 8 : i64
  %c12 = sea.const 12 : i64
  %cm4 = sea.const -4 : i64
  %z = sea.const 0 : i8
  %a4 = sea.addr.add %a, %c4 : !sea.addr<64>, i64
  %a8 = sea.addr.add %a, %c8 : !sea.addr<64>, i64
  %a12 = sea.addr.add %a, %c12 : !sea.addr<64>, i64
  %am4 = sea.addr.add %a, %cm4 : !sea.addr<64>, i64
  %m1 = sea.store %m[%a], %v inplace : !am, i32
  %m2 = sea.store %m1[%a4], %v inplace : !am, i32
  %m3 = sea.memset %m2[%a8], %z, %c4 inplace : !am
  %m4 = sea.memhavoc %m3[%am4], %c4 [3] inplace : !am
  %m5 = sea.mem.fill %m4[%a12], dense<[1, 2]> : tensor<2xi8> inplace : !am
  %m6 = sea.memmove %m5[%a12], %m5[%a], %c4 inplace : !am
  %x = sea.load %m1[%a] : !am -> i32
  sea.print "x" %x : i32
  sea.print.mem "m" %m6[%a] : !am -> i32
  sea.halt
}

// -----
!am = !sea.mem<!sea.addr<64>, i8>

// Constant addresses: two objects, a store into the other one first.
// CHECK-LABEL: sea.program @fold_const
// CHECK-NOT: sea.load
sea.program @fold_const {
  %a = sea.segment "heap.1" base 16 : i64 size 16 : i64 align 1 kind "heap" : !sea.addr<64>
  %b = sea.segment "heap.2" base 48 : i64 size 16 : i64 align 1 kind "heap" : !sea.addr<64>
  %m = sea.mem.nondet "m" [0] : !am
  %v = sea.nondet "v" [1] : i32
  %m1 = sea.store %m[%a], %v inplace : !am, i32
  %m2 = sea.store %m1[%b], %v inplace : !am, i32
  %x = sea.load %m1[%a] : !am -> i32
  sea.print "x" %x : i32
  sea.print.mem "m" %m2[%a] : !am -> i32
  sea.halt
}

// -----
!am8 = !sea.mem<!sea.addr<8>, i8>

// Index width 8: [a + 252, a + 256) ends where [a, a + 4) starts.
// CHECK-LABEL: sea.program @fold_wrap_edge
// CHECK-NOT: sea.load
sea.program @fold_wrap_edge {
  %m = sea.mem.nondet "m" [0] : !am8
  %v = sea.nondet "v" [1] : i32
  %k = sea.nondet "k" [2] : i8
  %a = sea.addr.from_int %k : i8 to !sea.addr<8>
  %c = sea.const 252 : i8
  %b = sea.addr.add %a, %c : !sea.addr<8>, i8
  %m1 = sea.store %m[%a], %v inplace : !am8, i32
  %m2 = sea.store %m1[%b], %v inplace : !am8, i32
  %x = sea.load %m1[%a] : !am8 -> i32
  sea.print "x" %x : i32
  sea.print.mem "m" %m2[%a] : !am8 -> i32
  sea.halt
}

// -----
!am8 = !sea.mem<!sea.addr<8>, i8>

// Index width 8: [a + 253, a + 257) wraps over a.
// CHECK-LABEL: sea.program @kept_wrap
// CHECK: sea.load
sea.program @kept_wrap {
  %m = sea.mem.nondet "m" [0] : !am8
  %v = sea.nondet "v" [1] : i32
  %k = sea.nondet "k" [2] : i8
  %a = sea.addr.from_int %k : i8 to !sea.addr<8>
  %c = sea.const 253 : i8
  %b = sea.addr.add %a, %c : !sea.addr<8>, i8
  %m1 = sea.store %m[%a], %v inplace : !am8, i32
  %m2 = sea.store %m1[%b], %v inplace : !am8, i32
  %x = sea.load %m1[%a] : !am8 -> i32
  sea.print "x" %x : i32
  sea.print.mem "m" %m2[%a] : !am8 -> i32
  sea.halt
}

// -----
!am = !sea.mem<!sea.addr<64>, i8>

// A store at a + 2 overlaps [a, a + 4).
// CHECK-LABEL: sea.program @kept_overlap
// CHECK: sea.load
sea.program @kept_overlap {
  %m = sea.mem.nondet "m" [0] : !am
  %v = sea.nondet "v" [1] : i32
  %k = sea.nondet "k" [2] : i64
  %a = sea.addr.from_int %k : i64 to !sea.addr<64>
  %c2 = sea.const 2 : i64
  %a2 = sea.addr.add %a, %c2 : !sea.addr<64>, i64
  %m1 = sea.store %m[%a], %v inplace : !am, i32
  %m2 = sea.store %m1[%a2], %v inplace : !am, i32
  %x = sea.load %m1[%a] : !am -> i32
  sea.print "x" %x : i32
  sea.print.mem "m" %m2[%a] : !am -> i32
  sea.halt
}

// -----
!am = !sea.mem<!sea.addr<64>, i8>

// Another SSA root (no object reasoning), a symbolic length: kept.
// CHECK-LABEL: sea.program @kept_unknown
// CHECK-COUNT-2: sea.load
sea.program @kept_unknown {
  %m = sea.mem.nondet "m" [0] : !am
  %v = sea.nondet "v" [1] : i32
  %k = sea.nondet "k" [2] : i64
  %j = sea.nondet "j" [3] : i64
  %a = sea.addr.from_int %k : i64 to !sea.addr<64>
  %b = sea.addr.from_int %j : i64 to !sea.addr<64>
  %c8 = sea.const 8 : i64
  %a8 = sea.addr.add %a, %c8 : !sea.addr<64>, i64
  %z = sea.const 0 : i8
  %m1 = sea.store %m[%a], %v inplace : !am, i32
  %m2 = sea.store %m1[%b], %v inplace : !am, i32
  %x = sea.load %m1[%a] : !am -> i32
  %m3 = sea.store %m2[%a], %v inplace : !am, i32
  %m4 = sea.memset %m3[%a8], %z, %j inplace : !am
  %y = sea.load %m3[%a] : !am -> i32
  sea.print "x" %x : i32
  sea.print "y" %y : i32
  sea.print.mem "m" %m4[%a] : !am -> i32
  sea.halt
}

// -----
!am = !sea.mem<!sea.addr<64>, i8>

// A disjoint store, then one of its result that writes the cells read,
// both before the load (one buffer): kept.
// CHECK-LABEL: sea.program @kept_chain
// CHECK: sea.load
sea.program @kept_chain {
  %m = sea.mem.nondet "m" [0] : !am
  %v = sea.nondet "v" [1] : i32
  %k = sea.nondet "k" [2] : i64
  %a = sea.addr.from_int %k : i64 to !sea.addr<64>
  %c8 = sea.const 8 : i64
  %a8 = sea.addr.add %a, %c8 : !sea.addr<64>, i64
  %m1 = sea.store %m[%a], %v inplace : !am, i32
  %m2 = sea.store %m1[%a8], %v inplace : !am, i32
  %m3 = sea.store %m2[%a], %v inplace : !am, i32
  %x = sea.load %m1[%a] : !am -> i32
  sea.print "x" %x : i32
  sea.print.mem "m" %m3[%a] : !am -> i32
  sea.halt
}

// -----
!am = !sea.mem<!sea.addr<64>, i8>

// A consumer that writes the cells read, in a block that reaches the
// load's: kept; the same write after the load, no path to it: forwarded.
// CHECK-LABEL: sea.program @kept_reach
// CHECK-COUNT-1: sea.load
// CHECK-NOT: sea.load
sea.program @kept_reach {
  %m = sea.mem.nondet "m" [0] : !am
  %v = sea.nondet "v" [1] : i32
  %k = sea.nondet "k" [2] : i64
  %c = sea.nondet "c" [3] : i1
  %a = sea.addr.from_int %k : i64 to !sea.addr<64>
  %m1 = sea.store %m[%a], %v inplace : !am, i32
  sea.cond_br %c, ^t, ^e
^t:
  %m2 = sea.store %m1[%a], %v inplace : !am, i32
  sea.br ^j
^e:
  sea.br ^j
^j:
  %x = sea.load %m1[%a] : !am -> i32
  sea.print "x" %x : i32
  %n = sea.mem.nondet "n" [4] : !am
  %n1 = sea.store %n[%a], %v inplace : !am, i32
  %y = sea.load %n1[%a] : !am -> i32
  %n2 = sea.store %n1[%a], %v inplace : !am, i32
  sea.print "y" %y : i32
  sea.print.mem "n" %n2[%a] : !am -> i32
  sea.halt
}

// -----
!am = !sea.mem<!sea.addr<64>, i8>

// A branch writes nothing: the store's result passed to a block argument
// on one edge, while the other edge reaches the load, does not keep the
// load (no consumer of the argument writes before it).
// CHECK-LABEL: sea.program @fold_branch
// CHECK-NOT: sea.load
sea.program @fold_branch {
  %m = sea.mem.nondet "m" [0] : !am
  %v = sea.nondet "v" [1] : i32
  %k = sea.nondet "k" [2] : i64
  %c = sea.nondet "c" [3] : i1
  %a = sea.addr.from_int %k : i64 to !sea.addr<64>
  %m1 = sea.store %m[%a], %v inplace : !am, i32
  sea.cond_br %c, ^x(%m1 : !am), ^l
^l:
  %x = sea.load %m1[%a] : !am -> i32
  sea.print "x" %x : i32
  sea.br ^x(%m1 : !am)
^x(%n: !am):
  %n1 = sea.store %n[%a], %v inplace : !am, i32
  sea.print.mem "n" %n1[%a] : !am -> i32
  sea.halt
}

// -----
!am = !sea.mem<!sea.addr<64>, i8>

// The block argument a branch passes the store's result to is consumed by
// a store over the cells read, in a block that reaches the load: kept.
// CHECK-LABEL: sea.program @kept_branch
// CHECK: sea.load
sea.program @kept_branch {
  %m = sea.mem.nondet "m" [0] : !am
  %v = sea.nondet "v" [1] : i32
  %k = sea.nondet "k" [2] : i64
  %a = sea.addr.from_int %k : i64 to !sea.addr<64>
  %m1 = sea.store %m[%a], %v inplace : !am, i32
  sea.br ^s(%m1 : !am)
^s(%n: !am):
  %n1 = sea.store %n[%a], %v inplace : !am, i32
  sea.br ^l
^l:
  %x = sea.load %m1[%a] : !am -> i32
  sea.print "x" %x : i32
  sea.print.mem "n" %n1[%a] : !am -> i32
  sea.halt
}

// -----
!am = !sea.mem<!sea.addr<64>, i8>

// print.mem is a reader: a strong print of the store's result before the
// load does not keep it.
// CHECK-LABEL: sea.program @fold_print
// CHECK-NOT: sea.load
sea.program @fold_print {
  %m = sea.mem.nondet "m" [0] : !am
  %v = sea.nondet "v" [1] : i32
  %k = sea.nondet "k" [2] : i64
  %a = sea.addr.from_int %k : i64 to !sea.addr<64>
  %m1 = sea.store %m[%a], %v inplace : !am, i32
  sea.print.mem "m" %m1[%a] : !am -> i32
  %x = sea.load %m1[%a] : !am -> i32
  sea.print "x" %x : i32
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
