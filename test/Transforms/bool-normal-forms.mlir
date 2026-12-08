// RUN: sea-opt %s --canonicalize --cse --split-input-file \
// RUN:   | FileCheck %s --check-prefixes=CHECK,CANON
// RUN: sea-opt %s --sea-normalize-bool --cse --split-input-file \
// RUN:   | FileCheck %s
// cse after either: one negation form, so the copies merge.
// The i1 normal forms (docs/design/FactFolds.md, K8): folders and
// canonicalization patterns of sea.select / sea.icmp / sea.xor, and the
// pass that applies them early in the VC lowering. Every result is
// observed by a strong print.

// select x, true, false is x; with other constant arms it stays a select
// or folds by the existing rules.
// CHECK-LABEL: sea.program @select_identity
// CHECK: %[[X:.*]] = sea.nondet "x"
// CHECK-NEXT: sea.print "id" %[[X]] : i1
// CHECK-NEXT: %[[N:.*]] = sea.select %[[X]], %{{.*}}, %{{.*}} : i1
// CHECK-NEXT: sea.print "neg" %[[N]] : i1
sea.program @select_identity {
  %t = sea.const true
  %f = sea.const false
  %x = sea.nondet "x" [0] : i1
  %a = sea.select %x, %t, %f : i1
  sea.print "id" %a : i1
  %b = sea.select %x, %f, %t : i1
  sea.print "neg" %b : i1
  sea.halt
}

// -----

// icmp of an i1, its zext or its sext with a constant: 0, 1, x or the one
// negation form icmp ne x, true.
// CHECK-LABEL: sea.program @icmp_of_bool
// CANON-DAG: %[[F:.*]] = sea.const false
// CANON-DAG: %[[T:.*]] = sea.const true
// CHECK-DAG: %[[X:.*]] = sea.nondet "x"
// CHECK: sea.print "ne-z" %[[X]] : i1
// CHECK: %[[N1:.*]] = sea.icmp ne, %[[X]], %[[T:.*]] : i1
// CHECK: sea.print "eq-z" %[[N1]] : i1
// CHECK: sea.print "eq-1" %[[X]] : i1
// CHECK: sea.print "ult-1" %[[N1]] : i1
// CHECK: sea.print "ule-1" %[[T]] : i1
// CHECK: sea.print "eq-2" %[[F:.*]] : i1
// CHECK: sea.print "sext-eq-m1" %[[X]] : i1
// CHECK: sea.print "sext-slt-z" %[[X]] : i1
// CHECK: sea.print "k-left" %[[X]] : i1
// CHECK: sea.print "i1-eq-t" %[[X]] : i1
// CHECK: sea.print "i1-eq-f" %[[N1]] : i1
// CHECK: sea.print "canonical" %[[N1]] : i1
sea.program @icmp_of_bool {
  %f = sea.const false
  %t = sea.const true
  %z = sea.const 0 : i8
  %one = sea.const 1 : i8
  %two = sea.const 2 : i8
  %m1 = sea.const -1 : i8
  %x = sea.nondet "x" [0] : i1
  %e = sea.zext %x : i1 to i8
  %s = sea.sext %x : i1 to i8
  %a = sea.icmp ne, %e, %z : i8
  sea.print "ne-z" %a : i1
  %b = sea.icmp eq, %e, %z : i8
  sea.print "eq-z" %b : i1
  %c = sea.icmp eq, %e, %one : i8
  sea.print "eq-1" %c : i1
  %d = sea.icmp ult, %e, %one : i8
  sea.print "ult-1" %d : i1
  %g = sea.icmp ule, %e, %one : i8
  sea.print "ule-1" %g : i1
  %h = sea.icmp eq, %e, %two : i8
  sea.print "eq-2" %h : i1
  %i = sea.icmp eq, %s, %m1 : i8
  sea.print "sext-eq-m1" %i : i1
  %j = sea.icmp slt, %s, %z : i8
  sea.print "sext-slt-z" %j : i1
  %k = sea.icmp ult, %z, %e : i8
  sea.print "k-left" %k : i1
  %l = sea.icmp eq, %x, %t : i1
  sea.print "i1-eq-t" %l : i1
  %m = sea.icmp eq, %x, %f : i1
  sea.print "i1-eq-f" %m : i1
  %n = sea.icmp ne, %x, %t : i1
  sea.print "canonical" %n : i1
  sea.halt
}

// -----

// Not a function of one i1: an icmp of a wider value, of two
// non-constant operands, of a zext of a non-i1.
// CHECK-LABEL: sea.program @icmp_stays
// CHECK: sea.icmp eq, %{{.*}}, %{{.*}} : i8
// CHECK: sea.icmp ne, %{{.*}}, %{{.*}} : i8
// CHECK: sea.icmp eq, %{{.*}}, %{{.*}} : i16
sea.program @icmp_stays {
  %z = sea.const 0 : i8
  %z16 = sea.const 0 : i16
  %x = sea.nondet "x" [0] : i1
  %y = sea.nondet "y" [1] : i8
  %w = sea.nondet "w" [2] : i2
  %e = sea.zext %x : i1 to i8
  %a = sea.icmp eq, %y, %z : i8
  sea.print "wide" %a : i1
  %b = sea.icmp ne, %e, %y : i8
  sea.print "two" %b : i1
  %we = sea.zext %w : i2 to i16
  %c = sea.icmp eq, %we, %z16 : i16
  sea.print "i2" %c : i1
  sea.halt
}

// -----

// xor c, true of a comparison with no other use: the inverse comparison
// (icmp and addr.cmp, the constant on either side). A comparison with
// another use stays, and so does the xor.
// CHECK-LABEL: sea.program @negate_compare
// CHECK: %[[A:.*]] = sea.nondet "a"
// CHECK: %[[B:.*]] = sea.nondet "b"
// CHECK: %[[U:.*]] = sea.icmp uge, %[[A]], %[[B]] : i32
// CHECK-NEXT: sea.assume %[[U]]
// CHECK-NEXT: %[[S:.*]] = sea.icmp sgt, %[[A]], %[[B]] : i32
// CHECK-NEXT: sea.assume %[[S]]
// CHECK: %[[P:.*]] = sea.addr.cmp ne, %{{.*}}, %{{.*}} : !sea.addr<64>
// CHECK-NEXT: sea.assume %[[P]]
// CHECK: %[[M:.*]] = sea.icmp eq, %[[A]], %[[B]] : i32
// CHECK-NEXT: %[[MX:.*]] = sea.xor %[[M]], %{{.*}} : i1
// CHECK-NEXT: sea.assume %[[MX]]
// CHECK-NEXT: %[[SEL:.*]] = sea.select %[[M]], %[[A]], %[[B]] : i32
// CHECK-NEXT: sea.print "m" %[[SEL]] : i32
// A strong print is no use here: it keeps the comparison it shows, and
// the negation is the inverse comparison (cse: %[[M]]).
// CHECK-NEXT: %[[PR:.*]] = sea.icmp ne, %[[A]], %[[B]] : i32
// CHECK-NEXT: sea.print "p" %[[PR]] : i1
// CHECK-NEXT: sea.assume %[[M]]
sea.program @negate_compare {
  %t = sea.const true
  %a = sea.nondet "a" [0] : i32
  %b = sea.nondet "b" [1] : i32
  %pa = sea.nondet "pa" [2] : i64
  %pb = sea.nondet "pb" [3] : i64
  %lt = sea.icmp ult, %a, %b : i32
  %n1 = sea.xor %lt, %t : i1
  sea.assume %n1
  %le = sea.icmp sle, %a, %b : i32
  %n2 = sea.xor %t, %le : i1
  sea.assume %n2
  %p = sea.addr.from_int %pa : i64 to !sea.addr<64>
  %q = sea.addr.from_int %pb : i64 to !sea.addr<64>
  %eqp = sea.addr.cmp eq, %p, %q : !sea.addr<64>
  %n3 = sea.xor %eqp, %t : i1
  sea.assume %n3
  %m = sea.icmp eq, %a, %b : i32
  %n4 = sea.xor %m, %t : i1
  sea.assume %n4
  %sel = sea.select %m, %a, %b : i32
  sea.print "m" %sel : i32
  %pr = sea.icmp ne, %a, %b : i32
  sea.print "p" %pr : i1
  %n5 = sea.xor %pr, %t : i1
  sea.assume %n5
  sea.halt
}

// -----

// The negation sea-prune-edges makes of a pruned merged assert (`assume
// (xor P, true)` before the marked br into the landing block) stays: the
// replay reads P from it (prunedAssertCond).
// CHECK-LABEL: sea.program @pruned_assert
// CHECK: %[[P:.*]] = sea.icmp ult
// CHECK-NEXT: %[[N:.*]] = sea.xor %[[P]], %{{.*}} : i1
// CHECK-NEXT: sea.assume %[[N]]
// CHECK-NEXT: sea.br ^bb1
sea.program @pruned_assert {
  %t = sea.const true
  %f = sea.const false
  %c10 = sea.const 10 : i8
  %x = sea.nondet "x" [0] : i8
  %p = sea.icmp ult, %x, %c10 : i8
  %n = sea.xor %p, %t : i1
  sea.assume %n
  sea.br ^land loc("sea.assert"("x.c":3:3))
^land:
  sea.assert %f
  sea.halt
}

// -----

// The same with a second use of the xor (cse merged J1's xor with an
// identical one before it): any J1 use keeps the xor.
// CHECK-LABEL: sea.program @pruned_assert_shared
// CHECK: %[[P:.*]] = sea.icmp ult
// CHECK-NEXT: %[[N:.*]] = sea.xor %[[P]], %{{.*}} : i1
// CHECK-NEXT: sea.assume %[[N]]
// CHECK-NEXT: sea.assume %[[N]]
// CHECK-NEXT: sea.br ^bb1
sea.program @pruned_assert_shared {
  %t = sea.const true
  %f = sea.const false
  %c10 = sea.const 10 : i8
  %x = sea.nondet "x" [0] : i8
  %p = sea.icmp ult, %x, %c10 : i8
  %n = sea.xor %p, %t : i1
  sea.assume %n
  sea.assume %n
  sea.br ^land loc("sea.assert"("x.c":3:3))
^land:
  sea.assert %f
  sea.halt
}

// -----

// Not an i1 result: a select of i8 constants 1 / 0 stays a select.
// CHECK-LABEL: sea.program @select_i8
// CHECK: %[[S:.*]] = sea.select %{{.*}}, %{{.*}}, %{{.*}} : i8
// CHECK-NEXT: sea.print "s" %[[S]] : i8
sea.program @select_i8 {
  %c1_i8 = sea.const 1 : i8
  %c0_i8 = sea.const 0 : i8
  %x = sea.nondet "x" [0] : i1
  %s = sea.select %x, %c1_i8, %c0_i8 : i8
  sea.print "s" %s : i8
  sea.halt
}

// -----

// The negation of a comparison whose other use goes away during the pass:
// a dead select the driver erases, or an icmp of it that folds to a
// constant. The xor is rewritten all the same (the pass runs rounds until
// nothing changes).
// CHECK-LABEL: sea.program @negation_after_dead_use
// CHECK-NOT: sea.select
// CHECK: %[[N:.*]] = sea.icmp ne, %{{.*}}, %{{.*}} : i32
// CHECK-NEXT: sea.print "n" %[[N]] : i1
sea.program @negation_after_dead_use {
  %t = sea.const true
  %x = sea.nondet "x" [0] : i32
  %y = sea.nondet "y" [1] : i1
  %z = sea.const 0 : i32
  %p = sea.icmp eq, %x, %z : i32
  %s = sea.select %p, %t, %y : i1
  %n = sea.xor %p, %t : i1
  sea.print "n" %n : i1
  sea.halt
}

// -----

// CHECK-LABEL: sea.program @negation_after_fold
// CHECK: sea.print "u" %{{.*}} : i1
// CHECK-NEXT: %[[N:.*]] = sea.icmp ne, %{{.*}}, %{{.*}} : i32
// CHECK-NEXT: sea.print "n" %[[N]] : i1
sea.program @negation_after_fold {
  %t = sea.const true
  %x = sea.nondet "x" [0] : i32
  %z = sea.const 0 : i32
  %p = sea.icmp eq, %x, %z : i32
  %u = sea.icmp ule, %p, %t : i1
  sea.print "u" %u : i1
  %n = sea.xor %p, %t : i1
  sea.print "n" %n : i1
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
