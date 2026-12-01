// RUN: sea-opt %s --split-input-file --sea-lower-fat-pointers --log=warn.fat.ptr-load-unwritten:2 2>&1 >/dev/null | FileCheck %s --check-prefix=WARN
// RUN: sea-opt %s --split-input-file --sea-lower-fat-pointers | FileCheck %s --check-prefix=COUNT
// RUN: sea-opt %s --split-input-file --sea-lower-fat-pointers="ptr-meta-root=free" --log=warn.fat.ptr-load-unwritten:2 2>&1 >/dev/null | FileCheck %s --check-prefix=FREE --allow-empty

// fat.ptr-load-unwritten (ptr-meta-root=zero, the default): a pointer load
// from a memory value no pointer store, memset or fill reaches through
// def-use (memory operands, memmove sources, block arguments) reads the
// root's companions (0, 0), or zeros, over bytes no write gave a value:
// the loaded pointer has size 0. Warned at each such load, counted as
// unwritten_loads in sea.ptr_meta. A memset or a fill gives the bytes a
// value (a zero-initialized global is a memset over a nondet root: a
// pointer loaded there is a genuine null); a root and a memhavoc do not.
// A load from a memory some such write reaches is not warned, even at
// another address (conservative). With free roots: no warning.

// FREE-NOT: fat.ptr-load-unwritten

// root: a load straight from the root, after an integer store, and after
// a memhavoc is warned; a load after a memset or a pointer store is not.
// WARN: no object (size 0): any assume that it is dereferenceable is false{{.*}}unwritten.mlir":[[@LINE+16]]:{{.*}}[fat.ptr-load-unwritten]
// WARN: lower-fat-pointers-unwritten.mlir":[[@LINE+17]]:{{.*}}[fat.ptr-load-unwritten]
// WARN: lower-fat-pointers-unwritten.mlir":[[@LINE+18]]:{{.*}}[fat.ptr-load-unwritten]
// WARN-NOT: unwritten.mlir":[[@LINE+19]]:{{.*}}[fat.ptr-load-unwritten]
// WARN-NOT: unwritten.mlir":[[@LINE+20]]:{{.*}}[fat.ptr-load-unwritten]
// COUNT-LABEL: sea.program @root
// COUNT-SAME: unwritten_loads = 3 : i64
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @root {
  %z = sea.const 0 : i8
  %m0 = sea.mem.nondet "m" [7] : !m
  %c1 = sea.const 1 : i64
  %c8 = sea.const 8 : i64
  %a = sea.malloc %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %c = sea.malloc %c8 align 8 [4] : i64 -> !sea.ptr<64>
  %i = sea.const 7 : i64
  %p = sea.load %m0[%c] align 8 : !m -> !sea.ptr<64>
  %m1 = sea.store %m0[%c], %i inplace align 8 : !m, i64
  %q = sea.load %m1[%c] align 8 : !m -> !sea.ptr<64>
  %m2 = sea.memhavoc %m1[%c], %c8 [9] inplace : !m
  %h = sea.load %m2[%c] align 8 : !m -> !sea.ptr<64>
  %m3 = sea.memset %m2[%c], %z, %c8 inplace : !m
  %s = sea.load %m3[%c] align 8 : !m -> !sea.ptr<64>
  %m4 = sea.store %m0[%a], %a inplace align 8 : !m, !sea.ptr<64>
  %r = sea.load %m4[%c] align 8 : !m -> !sea.ptr<64>
  %ok = sea.ptr.dereferenceable %p, %c1 : !sea.ptr<64>, i64
  sea.assume %ok
  %ok2 = sea.ptr.dereferenceable %q, %c1 : !sea.ptr<64>, i64
  sea.assume %ok2
  %ok3 = sea.ptr.dereferenceable %h, %c1 : !sea.ptr<64>, i64
  sea.assume %ok3
  %ok4 = sea.ptr.dereferenceable %s, %c1 : !sea.ptr<64>, i64
  sea.assume %ok4
  %ok5 = sea.ptr.dereferenceable %r, %c1 : !sea.ptr<64>, i64
  sea.assume %ok5
  sea.halt
}

// -----

// Block arguments and memmove: a pointer store on one incoming edge
// reaches the join; a memmove from a written source makes its result
// written, one between unwritten memories does not.
// WARN-NOT: lower-fat-pointers-unwritten.mlir":[[@LINE+21]]:{{.*}}[fat.ptr-load-unwritten]
// WARN: lower-fat-pointers-unwritten.mlir":[[@LINE+21]]:{{.*}}[fat.ptr-load-unwritten]
// WARN-NOT: lower-fat-pointers-unwritten.mlir":[[@LINE+21]]:{{.*}}[fat.ptr-load-unwritten]
// COUNT-LABEL: sea.program @flow
// COUNT-SAME: unwritten_loads = 1 : i64
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @flow {
  %m0 = sea.mem.nondet "m" [7] : !m
  %n0 = sea.mem.nondet "n" [8] : !m
  %c1 = sea.const 1 : i64
  %c8 = sea.const 8 : i64
  %a = sea.malloc %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %c = sea.malloc %c8 align 8 [4] : i64 -> !sea.ptr<64>
  %b = sea.nondet "b" [9] : i1
  sea.cond_br %b, ^w, ^j(%m0 : !m)
^w:
  %m1 = sea.store %m0[%a], %a inplace align 8 : !m, !sea.ptr<64>
  sea.br ^j(%m1 : !m)
^j(%mj : !m):
  %n1 = sea.memmove %n0[%c], %m0[%c], %c8 inplace align 8 src_align 8 : !m
  %n2 = sea.memmove %n0[%c], %mj[%c], %c8 inplace align 8 src_align 8 : !m
  %p = sea.load %mj[%c] align 8 : !m -> !sea.ptr<64>
  %q = sea.load %n1[%c] align 8 : !m -> !sea.ptr<64>
  %r = sea.load %n2[%c] align 8 : !m -> !sea.ptr<64>
  %ok = sea.ptr.dereferenceable %p, %c1 : !sea.ptr<64>, i64
  sea.assume %ok
  %ok2 = sea.ptr.dereferenceable %q, %c1 : !sea.ptr<64>, i64
  sea.assume %ok2
  %ok3 = sea.ptr.dereferenceable %r, %c1 : !sea.ptr<64>, i64
  sea.assume %ok3
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
