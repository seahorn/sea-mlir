// RUN: sea-opt %s --sea-drop-fresh-memhavoc | FileCheck %s

// Memhavocs whose answer depends on what is before what in the CFG: an
// access before the allocation, after it, or on another path
// (lib/Transforms/DropFreshMemHavoc.cpp, FreshIndex).
!m = !sea.mem<!sea.ptr<64>, i8>

// The allocation is in one branch, a write through an unknown pointer in the
// other: it does not happen before the allocation, so the memhavoc at the
// join stays. Both orders of the branches.
// CHECK-LABEL: sea.program @write_in_other_branch
// CHECK: = sea.memhavoc
sea.program @write_in_other_branch {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c4 = sea.const 4 : i64
  %v = sea.const 1 : i8
  %q = sea.ptr.nondet "q" [1] : !sea.ptr<64>
  %null = sea.ptr.null : !sea.ptr<64>
  %c = sea.nondet "c" [2] : i1
  sea.cond_br %c, ^l, ^r
^l:
  %a = sea.malloc %c4 align 4 [3] : i64 -> !sea.ptr<64>
  sea.br ^j(%a, %m0 : !sea.ptr<64>, !m)
^r:
  %m1 = sea.store %m0[%q], %v inplace : !m, i8
  sea.br ^j(%null, %m1 : !sea.ptr<64>, !m)
^j(%p: !sea.ptr<64>, %m2: !m):
  %m3 = sea.memhavoc %m2[%p], %c4 [4] inplace : !m
  sea.halt
}

// CHECK-LABEL: sea.program @write_in_first_branch
// CHECK: = sea.memhavoc
sea.program @write_in_first_branch {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c4 = sea.const 4 : i64
  %v = sea.const 1 : i8
  %q = sea.ptr.nondet "q" [1] : !sea.ptr<64>
  %null = sea.ptr.null : !sea.ptr<64>
  %c = sea.nondet "c" [2] : i1
  sea.cond_br %c, ^r, ^l
^l:
  %a = sea.malloc %c4 align 4 [3] : i64 -> !sea.ptr<64>
  sea.br ^j(%a, %m0 : !sea.ptr<64>, !m)
^r:
  %m1 = sea.store %m0[%q], %v inplace : !m, i8
  sea.br ^j(%null, %m1 : !sea.ptr<64>, !m)
^j(%p: !sea.ptr<64>, %m2: !m):
  %m3 = sea.memhavoc %m2[%p], %c4 [4] inplace : !m
  sea.halt
}

// The same write before the branches happens before the allocation.
// CHECK-LABEL: sea.program @write_before_branches
// CHECK-NOT: = sea.memhavoc
// CHECK: sea.halt
sea.program @write_before_branches {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c4 = sea.const 4 : i64
  %v = sea.const 1 : i8
  %q = sea.ptr.nondet "q" [1] : !sea.ptr<64>
  %null = sea.ptr.null : !sea.ptr<64>
  %c = sea.nondet "c" [2] : i1
  %m1 = sea.store %m0[%q], %v inplace : !m, i8
  sea.cond_br %c, ^l, ^r
^l:
  %a = sea.malloc %c4 align 4 [3] : i64 -> !sea.ptr<64>
  sea.br ^j(%a : !sea.ptr<64>)
^r:
  sea.br ^j(%null : !sea.ptr<64>)
^j(%p: !sea.ptr<64>):
  %m2 = sea.memhavoc %m1[%p], %c4 [4] inplace : !m
  sea.halt
}

// A read of the object on a path that does not reach the memhavoc.
// CHECK-LABEL: sea.program @read_on_other_path
// CHECK-NOT: = sea.memhavoc
// CHECK: sea.halt
// CHECK-NOT: = sea.memhavoc
// CHECK: sea.halt
sea.program @read_on_other_path {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c4 = sea.const 4 : i64
  %a = sea.malloc %c4 align 4 [1] : i64 -> !sea.ptr<64>
  %c = sea.nondet "c" [2] : i1
  sea.cond_br %c, ^l, ^r
^l:
  %x = sea.load %m0[%a] : !m -> i8
  sea.halt
^r:
  %m1 = sea.memhavoc %m0[%a], %c4 [3] inplace : !m
  sea.halt
}

// A read in a region, through an unknown pointer: it counts as a read of the
// object even before the allocation (coarse; only ops of the program's own
// blocks are ordered against an allocation).
// CHECK-LABEL: sea.program @nested_read
// CHECK: = sea.memhavoc
sea.program @nested_read {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c4 = sea.const 4 : i64
  %v = sea.const 1 : i8
  %q = sea.ptr.nondet "q" [1] : !sea.ptr<64>
  %all = sea.box.all (%i) = (0) to (%c4) {
    %qi = sea.ptr.add %q, %i : !sea.ptr<64>, i64
    %x = sea.load %m0[%qi] : !m -> i8
    %e = sea.icmp eq, %x, %v : i8
    sea.yield %e
  }
  %a = sea.malloc %c4 align 4 [2] : i64 -> !sea.ptr<64>
  %m1 = sea.memhavoc %m0[%a], %c4 [3] inplace : !m
  sea.halt
}

// A pointer that may point into one of two objects: a write to one of them
// is no write of one known object, so it keeps the memhavoc of a third one
// allocated before it, not of one allocated after it.
// CHECK-LABEL: sea.program @write_to_one_of_two
// CHECK: = sea.memhavoc {{.*}}[6]
// CHECK-NOT: = sea.memhavoc
// CHECK: sea.halt
sea.program @write_to_one_of_two {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c4 = sea.const 4 : i64
  %v = sea.const 1 : i8
  %a = sea.malloc %c4 align 4 [1] : i64 -> !sea.ptr<64>
  %b = sea.malloc %c4 align 4 [2] : i64 -> !sea.ptr<64>
  %d = sea.malloc %c4 align 4 [3] : i64 -> !sea.ptr<64>
  %c = sea.nondet "c" [4] : i1
  %p = sea.select %c, %a, %b : !sea.ptr<64>
  %m1 = sea.store %m0[%p], %v inplace : !m, i8
  %e = sea.malloc %c4 align 4 [5] : i64 -> !sea.ptr<64>
  %m2 = sea.memhavoc %m1[%d], %c4 [6] inplace : !m
  %m3 = sea.memhavoc %m2[%e], %c4 [7] inplace : !m
  sea.halt
}

// A copy of the memory made before the memhavoc and read after it: the read
// sees the cells as they were.
// CHECK-LABEL: sea.program @read_of_copy
// CHECK: = sea.memhavoc
sea.program @read_of_copy {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c4 = sea.const 4 : i64
  %v = sea.const 1 : i8
  %b = sea.malloc %c4 align 4 [1] : i64 -> !sea.ptr<64>
  %a = sea.malloc %c4 align 4 [2] : i64 -> !sea.ptr<64>
  %m1 = sea.store %m0[%b], %v : !m, i8
  %m2 = sea.memhavoc %m0[%a], %c4 [3] : !m
  %x = sea.load %m1[%a] : !m -> i8
  sea.halt
}

// Dead blocks: one that only ends the program, and one that passes the
// object to a live block before the allocation (on no run: the read there
// happens before the allocation).
// CHECK-LABEL: sea.program @dead_block
// CHECK-NOT: = sea.memhavoc
// CHECK: sea.halt
sea.program @dead_block {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c4 = sea.const 4 : i64
  %a = sea.malloc %c4 align 4 [1] : i64 -> !sea.ptr<64>
  %m1 = sea.memhavoc %m0[%a], %c4 [2] inplace : !m
  sea.halt
^dead:
  %x = sea.load %m0[%a] : !m -> i8
  sea.halt
}

// CHECK-LABEL: sea.program @dead_edge
// CHECK-NOT: = sea.memhavoc
// CHECK: sea.halt
sea.program @dead_edge {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c4 = sea.const 4 : i64
  %b = sea.malloc %c4 align 4 [1] : i64 -> !sea.ptr<64>
  sea.br ^j(%b : !sea.ptr<64>)
^j(%p: !sea.ptr<64>):
  %x = sea.load %m0[%p] : !m -> i8
  %a = sea.malloc %c4 align 4 [2] : i64 -> !sea.ptr<64>
  %m1 = sea.memhavoc %m0[%a], %c4 [3] inplace : !m
  sea.halt
^dead:
  sea.br ^j(%a : !sea.ptr<64>)
}

// A kept memhavoc of a pointer into one of two objects is a write of both:
// the next memhavoc stays.
// CHECK-LABEL: sea.program @kept_two {
// CHECK: = sea.memhavoc {{.*}}[5]
// CHECK: = sea.memhavoc {{.*}}[6]
sea.program @kept_two {
  %m0 = sea.mem.nondet "m" [0] : !m
  %n = sea.const 4 : i64
  %v = sea.const 1 : i8
  %a = sea.malloc %n align 4 [1] : i64 -> !sea.ptr<64>
  %b = sea.malloc %n align 4 [2] : i64 -> !sea.ptr<64>
  %c = sea.nondet "c" [3] : i1
  %p = sea.select %c, %a, %b : !sea.ptr<64>
  %m1 = sea.store %m0[%b], %v : !m, i8
  %m2 = sea.memhavoc %m1[%p], %n [5] inplace : !m
  %m3 = sea.memhavoc %m2[%a], %n [6] inplace : !m
  sea.halt
}

// The write through an unknown pointer is in a block that no path from or to
// the allocation passes, whatever the order of the blocks: it does not happen
// before the allocation, so the memhavoc at the join stays.
// CHECK-LABEL: sea.program @false_order
// CHECK: = sea.memhavoc
sea.program @false_order {
  %m0 = sea.mem.nondet "m" [0] : !m
  %n = sea.const 4 : i64
  %v = sea.const 1 : i8
  %q = sea.ptr.nondet "q" [90] : !sea.ptr<64>
  %null = sea.ptr.null : !sea.ptr<64>
  %c = sea.nondet "c" [3] : i1
  %d = sea.nondet "d" [4] : i1
  sea.cond_br %c, ^one, ^two
^one:
  sea.cond_br %d, ^two, ^three
^two:
  %e = sea.malloc %n align 4 [7] : i64 -> !sea.ptr<64>
  sea.br ^j(%e, %m0 : !sea.ptr<64>, !m)
^three:
  %m1 = sea.store %m0[%q], %v inplace : !m, i8
  sea.br ^j(%null, %m1 : !sea.ptr<64>, !m)
^j(%pp: !sea.ptr<64>, %k: !m):
  %y = sea.memhavoc %k[%pp], %n [8] inplace : !m
  sea.halt
}

// The second memhavoc is first in the text, so it is decided while the first
// is still there: one drop rests on A-SEP.
// CHECK-LABEL: sea.program @any_order attributes {sea.a_inb.drop_fresh_memhavoc = 1 : i64}
// CHECK-NOT: = sea.memhavoc
// CHECK: sea.halt
sea.program @any_order {
  %m0 = sea.mem.nondet "m" [0] : !m
  %n = sea.const 4 : i64
  %a = sea.malloc %n align 4 [1] : i64 -> !sea.ptr<64>
  %b = sea.malloc %n align 4 [2] : i64 -> !sea.ptr<64>
  sea.br ^x
^y:
  %m2 = sea.memhavoc %m1[%a], %n [5] inplace : !m
  sea.halt
^x:
  %m1 = sea.memhavoc %m0[%b], %n [6] inplace : !m
  sea.br ^y
^dummy:
  sea.halt
}

// A dropped memhavoc is no write any more: the second one is dropped as well,
// and neither rests on A-SEP.
// CHECK-LABEL: sea.program @dropped_then {
// CHECK-NOT: = sea.memhavoc
// CHECK: sea.halt
sea.program @dropped_then {
  %m0 = sea.mem.nondet "m" [0] : !m
  %n = sea.const 4 : i64
  %a = sea.malloc %n align 4 [1] : i64 -> !sea.ptr<64>
  %m1 = sea.memhavoc %m0[%a], %n [5] inplace : !m
  %m2 = sea.memhavoc %m1[%a], %n [6] inplace : !m
  sea.halt
}

// sea.mem.reset_modified changes no cell: no access, no A-SEP.
// CHECK-LABEL: sea.program @any_branch {
// CHECK-NOT: = sea.memhavoc
// CHECK: sea.halt
sea.program @any_branch {
  %m0 = sea.mem.nondet "m" [0] : !m
  %n = sea.const 4 : i64
  %a = sea.malloc %n align 4 [1] : i64 -> !sea.ptr<64>
  %b = sea.malloc %n align 4 [2] : i64 -> !sea.ptr<64>
  %r = sea.mem.nondet "s" [8] : !m
  %r0 = sea.mem.reset_modified %r[%a] : !m
  %r1 = sea.memhavoc %r0[%b], %n [5] inplace : !m
  sea.halt
}

// The write makes a copy that no one uses; the memhavoc at the join is of the
// version before it, passed to a block argument.
// CHECK-LABEL: sea.program @stale_arg attributes {sea.a_inb.drop_fresh_memhavoc = 1 : i64}
// CHECK-NOT: = sea.memhavoc
// CHECK: sea.halt
sea.program @stale_arg {
  %m0 = sea.mem.nondet "m" [0] : !m
  %n = sea.const 4 : i64
  %v = sea.const 1 : i8
  %a = sea.malloc %n align 4 [1] : i64 -> !sea.ptr<64>
  %c = sea.nondet "c" [3] : i1
  sea.cond_br %c, ^l, ^r
^l:
  %m1 = sea.store %m0[%a], %v : !m, i8
  sea.br ^j(%m0 : !m)
^r:
  sea.br ^j(%m0 : !m)
^j(%x: !m):
  %y = sea.memhavoc %x[%a], %n [5] inplace : !m
  sea.halt
}

// The same, with the version used directly after the join.
// CHECK-LABEL: sea.program @stale_join attributes {sea.a_inb.drop_fresh_memhavoc = 1 : i64}
// CHECK-NOT: = sea.memhavoc
// CHECK: sea.halt
sea.program @stale_join {
  %m0 = sea.mem.nondet "m" [0] : !m
  %n = sea.const 4 : i64
  %v = sea.const 1 : i8
  %a = sea.malloc %n align 4 [1] : i64 -> !sea.ptr<64>
  %c = sea.nondet "c" [3] : i1
  sea.cond_br %c, ^l, ^r
^l:
  %m1 = sea.store %m0[%a], %v : !m, i8
  sea.br ^j
^r:
  sea.br ^j
^j:
  %y = sea.memhavoc %m0[%a], %n [5] inplace : !m
  sea.halt
}

// A read through an unknown pointer on a path that ends without the memhavoc.
// CHECK-LABEL: sea.program @open_halts0
// CHECK-NOT: = sea.memhavoc
// CHECK: sea.halt
// CHECK-NOT: = sea.memhavoc
// CHECK: sea.halt
sea.program @open_halts0 {
  %m0 = sea.mem.nondet "m" [0] : !m
  %n = sea.const 4 : i64
  %q = sea.ptr.nondet "q" [90] : !sea.ptr<64>
  %null = sea.ptr.null : !sea.ptr<64>
  %c = sea.nondet "c" [3] : i1
  %d = sea.nondet "d" [4] : i1
  sea.cond_br %c, ^j(%null, %m0 : !sea.ptr<64>, !m), ^k
^k:
  sea.cond_br %d, ^l, ^s
^s:
  %x = sea.load %m0[%q] : !m -> i8
  sea.halt
^l:
  %e = sea.malloc %n align 4 [7] : i64 -> !sea.ptr<64>
  sea.br ^j(%e, %m0 : !sea.ptr<64>, !m)
^j(%pp: !sea.ptr<64>, %k: !m):
  %y = sea.memhavoc %k[%pp], %n [8] inplace : !m
  sea.halt
}

// A write through an unknown pointer that happens before the allocation in the
// same branch.
// CHECK-LABEL: sea.program @open_then_alloc
// CHECK-NOT: = sea.memhavoc
// CHECK: sea.halt
sea.program @open_then_alloc {
  %m0 = sea.mem.nondet "m" [0] : !m
  %n = sea.const 4 : i64
  %v = sea.const 1 : i8
  %q = sea.ptr.nondet "q" [90] : !sea.ptr<64>
  %null = sea.ptr.null : !sea.ptr<64>
  %c = sea.nondet "c" [3] : i1
  sea.cond_br %c, ^l, ^j(%null, %m0 : !sea.ptr<64>, !m)
^l:
  %m1 = sea.store %m0[%q], %v inplace : !m, i8
  %e = sea.malloc %n align 4 [7] : i64 -> !sea.ptr<64>
  sea.br ^j(%e, %m1 : !sea.ptr<64>, !m)
^j(%pp: !sea.ptr<64>, %k: !m):
  %y = sea.memhavoc %k[%pp], %n [8] inplace : !m
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
