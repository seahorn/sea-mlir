// A kept object whose counted reason is an array reason (range-op, size)
// still warns on a reason that is none (docs/design/PromoteAllocas.md,
// section 1): the first such reason, here out-of-bounds behind a memset
// and a stored pointer behind a size that is not a constant. The count
// lines keep the counted reason. The same in sea-isolate-allocas.
// RUN: sea-opt --mlir-disable-threading --sea-promote-allocas %s -o /dev/null 2>&1 | FileCheck %s --check-prefix=PROMOTE
// RUN: sea-opt --mlir-disable-threading --sea-isolate-allocas %s -o /dev/null 2>&1 | FileCheck %s --check-prefix=ISOLATE

// PROMOTE-DAG: alloca.1 stays in memory: sea.load of bytes outside the object {{.*}}(counted as range-op) {{.*}}[promote.kept-out-of-bounds]
// PROMOTE-DAG: promote.kept: program=rangeoob reason=range-op count=1
// PROMOTE-DAG: alloca.2 stays in memory: the object's pointer is stored (counted as size) {{.*}}[promote.kept-stored]
// PROMOTE-DAG: promote.kept: program=sizestored reason=size count=1
// ISOLATE-DAG: alloca.1 stays in its memory: sea.load of bytes outside the object {{.*}}(counted as range-op) {{.*}}[isolate.kept-out-of-bounds]
// ISOLATE-DAG: isolate.kept: program=rangeoob reason=range-op count=1
// ISOLATE-DAG: alloca.2 stays in its memory: the object's pointer is stored (counted as size) {{.*}}[isolate.kept-stored]
// ISOLATE-DAG: isolate.kept: program=sizestored reason=size count=1

!m = !sea.mem<!sea.ptr<64>, i8>

// A memset of the object, then a 4-byte load at offset 6 of 8.
sea.program @rangeoob {
  %c8 = sea.const 8 : i64
  %c6 = sea.const 6 : i64
  %z = sea.const 0 : i8
  %m0 = sea.mem.nondet "m" [0] : !m
  %a = sea.alloca %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %m1 = sea.memset %m0[%a], %z, %c8 inplace : !m
  %a6 = sea.ptr.add %a, %c6 : !sea.ptr<64>, i64
  %x = sea.load %m1[%a6] : !m -> i32
  sea.print "x" %x : i32
  sea.halt
}

// An object of a nondet size whose pointer is stored into another.
sea.program @sizestored {
  %n = sea.nondet "n" [0] : i64
  %c8 = sea.const 8 : i64
  %m0 = sea.mem.nondet "m" [1] : !m
  %a = sea.alloca %n align 8 [2] : i64 -> !sea.ptr<64>
  %s = sea.alloca %c8 align 8 [3] : i64 -> !sea.ptr<64>
  %m1 = sea.store %m0[%s], %a : !m, !sea.ptr<64>
  %x = sea.load %m1[%a] : !m -> i8
  sea.print "x" %x : i8
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
