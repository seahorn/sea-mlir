// RUN: sea-opt %s --canonicalize --split-input-file | FileCheck %s
// RUN: sea-opt %s --sccp --split-input-file | FileCheck %s
// RUN: sea-opt %s --sea-canonicalize --split-input-file | FileCheck %s

// A load of a sea.mem.const is the value of its cells, little-endian: a
// constant cell gives the constant (one cell or several), a non-constant
// cell stays a load. Data and shadow memories alike. Each result is
// observed by a print.

// CHECK-LABEL: @byte
// CHECK-NOT: sea.load
// CHECK: sea.print "r" %{{.*}} : i8
sea.program @byte {
  %a = sea.nondet "a" [1] : i64
  %a0 = sea.addr.from_int %a : i64 to !sea.addr<64>
  %c = sea.const 7 : i8
  %m = sea.mem.const %c : !sea.mem<!sea.addr<64>, i8>
  %r = sea.load %m[%a0] : !sea.mem<!sea.addr<64>, i8> -> i8
  sea.print "r" %r : i8
  sea.halt
}

// -----

// four cells of 0x12: 0x12121212
// CHECK-LABEL: @wide
// CHECK: %[[K:.*]] = sea.const 303174162 : i32
// CHECK-NOT: sea.load
// CHECK: sea.print "r" %[[K]] : i32
sea.program @wide {
  %a = sea.nondet "a" [1] : i64
  %a0 = sea.addr.from_int %a : i64 to !sea.addr<64>
  %c = sea.const 18 : i8
  %m = sea.mem.const %c : !sea.mem<!sea.addr<64>, i8>
  %r = sea.load %m[%a0] : !sea.mem<!sea.addr<64>, i8> -> i32
  sea.print "r" %r : i32
  sea.halt
}

// -----

// CHECK-LABEL: @shadow
// CHECK: %[[Z:.*]] = sea.const 0 : i8
// CHECK-NOT: sea.load
// CHECK: sea.print "r" %[[Z]] : i8
sea.program @shadow {
  %a = sea.nondet "a" [1] : i64
  %a0 = sea.addr.from_int %a : i64 to !sea.addr<64>
  %c = sea.const 0 : i8
  %m = sea.mem.const %c shadow : !sea.mem<!sea.addr<64>, i8>
  %r = sea.load %m[%a0] : !sea.mem<!sea.addr<64>, i8> -> i8
  sea.print "r" %r : i8
  sea.halt
}

// -----

// a keyed cell, non-constant: the load stays (the value may carry a
// pointer's bits)
// CHECK-LABEL: @keyed
// CHECK: sea.load
sea.program @keyed {
  %a = sea.nondet "a" [1] : i64
  %v = sea.nondet "v" [2] : i64
  %a0 = sea.addr.from_int %a : i64 to !sea.addr<64>
  %m = sea.mem.const %v : !sea.mem<!sea.addr<64>, i64, keyed>
  %r = sea.load %m[%a0] : !sea.mem<!sea.addr<64>, i64, keyed> -> i64
  sea.print "r" %r : i64
  sea.halt
}

// -----

// several cells of a non-constant value: the load stays
// CHECK-LABEL: @wide_nonconst
// CHECK: sea.load
sea.program @wide_nonconst {
  %a = sea.nondet "a" [1] : i64
  %v = sea.nondet "v" [2] : i8
  %a0 = sea.addr.from_int %a : i64 to !sea.addr<64>
  %m = sea.mem.const %v : !sea.mem<!sea.addr<64>, i8>
  %r = sea.load %m[%a0] : !sea.mem<!sea.addr<64>, i8> -> i16
  sea.print "r" %r : i16
  sea.halt
}

// -----

// an address result is not folded
// CHECK-LABEL: @addr_result
// CHECK: sea.load {{.*}} -> !sea.addr<64>
sea.program @addr_result {
  %a = sea.nondet "a" [1] : i64
  %a0 = sea.addr.from_int %a : i64 to !sea.addr<64>
  %c = sea.const 0 : i8
  %m = sea.mem.const %c : !sea.mem<!sea.addr<64>, i8>
  %r = sea.load %m[%a0] : !sea.mem<!sea.addr<64>, i8> -> !sea.addr<64>
  %i = sea.addr.to_int %r : !sea.addr<64> to i64
  sea.print "r" %i : i64
  sea.halt
}

// -----

// an abstract memory is not folded: the load checks memory safety
// CHECK-LABEL: @abstract
// CHECK: sea.load
sea.program @abstract {
  %p = sea.ptr.null : !sea.ptr<64>
  %c = sea.const 0 : i8
  %m = sea.mem.const %c : !sea.mem<!sea.ptr<64>, i8>
  %r = sea.load %m[%p] : !sea.mem<!sea.ptr<64>, i8> -> i8
  sea.print "r" %r : i8
  sea.halt
}

// -----

// a word layout is not folded: the load checks its alignment
// CHECK-LABEL: @word
// CHECK: sea.load
sea.program @word {
  %a = sea.nondet "a" [1] : i64
  %a0 = sea.addr.from_int %a : i64 to !sea.addr<64>
  %c = sea.const 0 : i32
  %m = sea.mem.const %c : !sea.mem<!sea.addr<64>, i32, aligned>
  %r = sea.load %m[%a0] : !sea.mem<!sea.addr<64>, i32, aligned> -> i32
  sea.print "r" %r : i32
  sea.halt
}

// -----

// pointer bits through a one-cell load: from_bits(load(const(to_bits a)))
// is not from_bits(to_bits a); the load stays
// CHECK-LABEL: @ptrbits
// CHECK: sea.load
// CHECK: sea.addr.from_bits
sea.program @ptrbits {
  %a = sea.segment "heap.1" base 16 : i8 size 16 : i8 align 1 kind "heap" : !sea.addr<8>
  %bits = sea.addr.to_bits %a : !sea.addr<8> to i8
  %m0 = sea.mem.const %bits : !sea.mem<!sea.addr<8>, i8>
  %x = sea.nondet "x" [1] : i8
  %p = sea.addr.add %a, %x : !sea.addr<8>, i8
  %v = sea.load %m0[%p] : !sea.mem<!sea.addr<8>, i8> -> i8
  %r = sea.addr.from_bits %v : i8 to !sea.addr<8>
  sea.print "r" %r : !sea.addr<8>
  sea.halt
}

// -----

// a promise the paranoid jobs check is not folded away: `align` above 1
// (sea-check-align), a flagged GEP on the address chain (sea-check-ptr-index)
// CHECK-LABEL: @promises
// CHECK: sea.load {{.*}} align 4
// CHECK: sea.load
sea.program @promises {
  %a = sea.nondet "a" [1] : i64
  %i = sea.nondet "i" [2] : i64
  %a0 = sea.addr.from_int %a : i64 to !sea.addr<64>
  %c = sea.const 0 : i8
  %m = sea.mem.const %c : !sea.mem<!sea.addr<64>, i8>
  %r = sea.load %m[%a0] align 4 : !sea.mem<!sea.addr<64>, i8> -> i8
  sea.print "r" %r : i8
  %g = sea.ptr.index %a0 [%i] strides [1] offset 0 nusw : !sea.addr<64>, i64
  %s = sea.load %m[%g] : !sea.mem<!sea.addr<64>, i8> -> i8
  sea.print "s" %s : i8
  sea.halt
}

// -----

// an in-place consumer of the sea.mem.const that may run before the load
// (before it in the block, or in a block that reaches the load's) keeps
// the load: the in-place interpreter would read what it wrote (a broken
// no-clobber claim, which the replay reports). A consumer after the load,
// or in a block the load's block does not reach from it, does not.
// CHECK-LABEL: @clobber
// CHECK: ^bb1:
// CHECK: sea.load
// CHECK: ^bb2:
// CHECK-NOT: sea.load
// CHECK: sea.store
// CHECK: ^bb3:
// CHECK-NOT: sea.load
// CHECK: sea.halt
sea.program @clobber {
^bb0:
  %a = sea.nondet "a" [1] : i64
  %b = sea.nondet "b" [2] : i1
  %a0 = sea.addr.from_int %a : i64 to !sea.addr<64>
  %c = sea.const 0 : i8
  %k = sea.const 5 : i8
  %m = sea.mem.const %c : !sea.mem<!sea.addr<64>, i8>
  %n = sea.mem.const %c : !sea.mem<!sea.addr<64>, i8>
  %o = sea.mem.const %c : !sea.mem<!sea.addr<64>, i8>
  sea.cond_br %b, ^bb1, ^bb2
^bb1:
  // %m consumed before the load in its block
  %m1 = sea.store %m[%a0], %k inplace : !sea.mem<!sea.addr<64>, i8>, i8
  %r = sea.load %m[%a0] : !sea.mem<!sea.addr<64>, i8> -> i8
  sea.print "r" %r : i8
  sea.br ^bb3
^bb2:
  // %n consumed after the load
  %s = sea.load %n[%a0] : !sea.mem<!sea.addr<64>, i8> -> i8
  sea.print "s" %s : i8
  %n1 = sea.store %n[%a0], %k inplace : !sea.mem<!sea.addr<64>, i8>, i8
  %o1 = sea.store %o[%a0], %k inplace : !sea.mem<!sea.addr<64>, i8>, i8
  sea.br ^bb3
^bb3:
  sea.halt
}

// -----

// a consumer in a block that reaches the load's block keeps the load
// CHECK-LABEL: @clobber_reach
// CHECK: sea.load
sea.program @clobber_reach {
^bb0:
  %a = sea.nondet "a" [1] : i64
  %a0 = sea.addr.from_int %a : i64 to !sea.addr<64>
  %c = sea.const 0 : i8
  %k = sea.const 5 : i8
  %m = sea.mem.const %c : !sea.mem<!sea.addr<64>, i8>
  %m1 = sea.store %m[%a0], %k inplace : !sea.mem<!sea.addr<64>, i8>, i8
  sea.br ^bb1
^bb1:
  %r = sea.load %m[%a0] : !sea.mem<!sea.addr<64>, i8> -> i8
  sea.print "r" %r : i8
  sea.halt
}

// -----

// a consumer before the load that provably writes other cells (the same
// root plus a constant offset, ranges disjoint) does not keep the load;
// one whose range overlaps the load's does
// CHECK-LABEL: @clobber_disjoint
// CHECK-NOT: -> i16
// CHECK: sea.load %{{.*}} -> i24
// CHECK: sea.halt
sea.program @clobber_disjoint {
^bb0:
  %a = sea.nondet "a" [1] : i64
  %a0 = sea.addr.from_int %a : i64 to !sea.addr<64>
  %c2 = sea.const 2 : i64
  %a2 = sea.addr.add %a0, %c2 : !sea.addr<64>, i64
  %c = sea.const 0 : i8
  %k = sea.const 5 : i8
  %m = sea.mem.const %c : !sea.mem<!sea.addr<64>, i8>
  %m1 = sea.store %m[%a2], %k inplace : !sea.mem<!sea.addr<64>, i8>, i8
  %r = sea.load %m[%a0] : !sea.mem<!sea.addr<64>, i8> -> i16
  sea.print "r" %r : i16
  %n = sea.mem.const %c : !sea.mem<!sea.addr<64>, i8>
  %n1 = sea.store %n[%a2], %k inplace : !sea.mem<!sea.addr<64>, i8>, i8
  %s = sea.load %n[%a0] : !sea.mem<!sea.addr<64>, i8> -> i24
  sea.print "s" %s : i24
  sea.halt
}

// -----

// in a loop, a store at the load's root plus 1 is no proof of disjointness:
// it runs in an earlier iteration, when the root (a block argument) had
// another value, and wrote the cell the load reads now; the load stays
// CHECK-LABEL: @clobber_loop
// CHECK: sea.load
sea.program @clobber_loop {
  %c0 = sea.const 0 : i8
  %k = sea.const 7 : i8
  %base = sea.const 16 : i64
  %p0 = sea.addr.from_int %base : i64 to !sea.addr<64>
  %c1 = sea.const 1 : i64
  %m = sea.mem.const %c0 : !sea.mem<!sea.addr<64>, i8>
  sea.br ^h(%m, %p0 : !sea.mem<!sea.addr<64>, i8>, !sea.addr<64>)
^h(%x: !sea.mem<!sea.addr<64>, i8>, %p: !sea.addr<64>):
  %r = sea.load %m[%p] : !sea.mem<!sea.addr<64>, i8> -> i8
  sea.print "r" %r : i8
  %p1 = sea.addr.add %p, %c1 : !sea.addr<64>, i64
  %y = sea.store %x[%p1], %k inplace : !sea.mem<!sea.addr<64>, i8>, i8
  %lim = sea.const 18 : i64
  %pl = sea.addr.from_int %lim : i64 to !sea.addr<64>
  %c = sea.addr.cmp ult, %p1, %pl : !sea.addr<64>
  sea.cond_br %c, ^h(%y, %p1 : !sea.mem<!sea.addr<64>, i8>, !sea.addr<64>), ^e
^e:
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
