// sea-isolate-allocas moves a private stack object into a memory of its own
// (docs/design/PromoteAllocas.md, section 6): its loads and stores become
// region ops on a seaimp variable, and sea-lower-seaimp builds the new
// memory's chain.
// RUN: sea-opt --mlir-disable-threading --sea-isolate-allocas=symbolic-offsets=true %s 2>%t.err | FileCheck %s
// RUN: FileCheck %s --check-prefix=STAT < %t.err
// RUN: sea-opt --mlir-disable-threading --sea-isolate-allocas=symbolic-offsets=true --sea-lower-seaimp %s 2>/dev/null | FileCheck %s --check-prefix=LOWER
// Without the option an object accessed at a symbolic offset stays.
// RUN: sea-opt --mlir-disable-threading --sea-isolate-allocas %s 2>&1 >/dev/null | FileCheck %s --check-prefix=DEFAULT
// RUN: sea-opt --sea-isolate-allocas=symbolic-offsets=true --sea-lower-seaimp %s | sea-run --program=loop --input=1=5 - | FileCheck %s --check-prefix=EXEC

// The documented order (docs/design/PromoteAllocas.md, 6.5): promotion
// first takes the scalar cells (constroot, inloop), isolation the rest;
// one lowering, the same run.
// RUN: sea-opt --mlir-disable-threading --sea-promote-allocas --sea-isolate-allocas=symbolic-offsets=true --sea-lower-seaimp %s 2>%t.order.err | FileCheck %s --check-prefix=ORDER
// RUN: FileCheck %s --check-prefix=ORDERSTAT < %t.order.err
// RUN: sea-opt --sea-promote-allocas --sea-isolate-allocas=symbolic-offsets=true --sea-lower-seaimp %s 2>/dev/null | sea-run --program=loop --input=1=5 - | FileCheck %s --check-prefix=EXEC
// ORDERSTAT-DAG: promote: program=constroot objects=1 promoted=1
// ORDERSTAT-DAG: promote: program=inloop objects=1 promoted=1
// ORDERSTAT-DAG: promote.kept: program=widths reason=width count=1
// ORDERSTAT-DAG: promote.kept: program=loop reason=symbolic-offset count=1
// ORDERSTAT-DAG: isolate: program=loop objects=2 isolated=1 kept=1 memories=1 symbolic=1
// ORDERSTAT-DAG: isolate: program=widths objects=1 isolated=1 kept=0 memories=1
// ORDERSTAT-DAG: isolate: program=constroot objects=1 isolated=1 kept=0 memories=0
// ORDERSTAT-DAG: isolate: program=inloop objects=1 isolated=1 kept=0 memories=0
// ORDER-NOT: seaimp.
// ORDER-LABEL: sea.program @loop
// ORDER: sea.mem.nondet "buf.mem"
// ORDER-LABEL: sea.program @widths
// ORDER: sea.mem.nondet "alloca.1.mem"
// ORDER-LABEL: sea.program @constroot
// ORDER-NOT: sea.load
// ORDER-LABEL: sea.program @inloop
// ORDER-NOT: sea.load
// ORDER: sea.halt

// STAT-DAG: isolate: program=loop objects=2 isolated=1 kept=1 memories=1 symbolic=1
// STAT-DAG: isolate.kept: program=loop reason=range-op count=1
// STAT-DAG: isolate: program=widths objects=1 isolated=1 kept=0 memories=1 symbolic=0
// STAT-DAG: isolate: program=constroot objects=1 isolated=1 kept=0 memories=1 symbolic=0
// STAT-DAG: isolate: program=inloop objects=1 isolated=1 kept=0 memories=1 symbolic=0
// DEFAULT-DAG: [isolate.kept-symbolic-offset]
// DEFAULT-DAG: isolate: program=loop objects=2 isolated=0 kept=2 memories=0 symbolic=0
// DEFAULT-DAG: isolate.kept: program=loop reason=symbolic-offset count=1
// DEFAULT-DAG: isolate: program=widths objects=1 isolated=1 kept=0 memories=1 symbolic=0

!m = !sea.mem<!sea.ptr<64>, i8>

// An array written in a CFG loop at the symbolic offset 4 i, then read at
// 4 (n - 1); the object %d beside it is set by a memset and stays.
// CHECK-LABEL: sea.program @loop
// CHECK: %[[V:.*]] = seaimp.var "buf.mem" [[[S:[0-9]+]]] : !seaimp.var<!sea.mem<!sea.ptr<64>, i8>>
// CHECK: ^bb1(%{{.*}}: i64, %[[M:.*]]: !sea.mem
// CHECK: seaimp.store %[[V]][%{{.*}}], %{{.*}} align 4
// CHECK: sea.store %[[M]]
// CHECK: seaimp.load %[[V]][%{{.*}}] align 4
// LOWER-LABEL: sea.program @loop
// LOWER: %[[R:.*]] = sea.mem.nondet "buf.mem"
// LOWER: sea.br ^bb1(%{{.*}}, %{{.*}}, %[[R]] :
// LOWER: ^bb1(%{{.*}}: i64, %[[M:.*]]: !sea.mem<!sea.ptr<64>, i8>, %[[B:.*]]: !sea.mem<!sea.ptr<64>, i8>):
// LOWER: %[[B1:.*]] = sea.store %[[B]][%{{.*}}], %{{.*}} inplace align 4
// LOWER: %[[M1:.*]] = sea.store %[[M]][%{{.*}}], %{{.*}} inplace
// LOWER: sea.br ^bb1(%{{.*}}, %[[M1]], %[[B1]] :
// LOWER: sea.load %[[B]][%{{.*}}] align 4
// EXEC: print: x = 4
sea.program @loop {
  %n = sea.nondet "n" [1] : i64
  %c1 = sea.const 1 : i64
  %c8 = sea.const 8 : i64
  %ge = sea.icmp uge, %n, %c1 : i64
  %le = sea.icmp ule, %n, %c8 : i64
  %ok = sea.and %ge, %le : i1
  sea.assume %ok
  %sz = sea.const 32 : i64
  %buf = sea.alloca %sz align 4 [2] label "buf" : i64 -> !sea.ptr<64>
  %d = sea.alloca %sz align 1 [3] label "d" : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [4] : !m
  %z8 = sea.const 0 : i8
  %m1 = sea.memset %m0[%d], %z8, %sz inplace : !m
  %c0 = sea.const 0 : i64
  sea.br ^head(%c0, %m1 : i64, !m)
^head(%i: i64, %m: !m):
  %lt = sea.icmp ult, %i, %n : i64
  sea.cond_br %lt, ^body, ^done
^body:
  %c4 = sea.const 4 : i64
  %o = sea.mul %i, %c4 : i64
  %p = sea.ptr.add %buf, %o : !sea.ptr<64>, i64
  %v = sea.trunc %i : i64 to i32
  %m2 = sea.store %m[%p], %v inplace align 4 : !m, i32
  %q = sea.ptr.add %d, %i : !sea.ptr<64>, i64
  %one = sea.const 1 : i8
  %m3 = sea.store %m2[%q], %one inplace : !m, i8
  %i1 = sea.add %i, %c1 : i64
  sea.br ^head(%i1, %m3 : i64, !m)
^done:
  %l = sea.sub %n, %c1 : i64
  %k4 = sea.const 4 : i64
  %lo = sea.mul %l, %k4 : i64
  %pl = sea.ptr.add %buf, %lo : !sea.ptr<64>, i64
  %x = sea.load %m[%pl] align 4 : !m -> i32
  sea.print "x" %x : i32
  sea.halt
}

// Constant offsets at overlapping widths (no slots): isolated.
// CHECK-LABEL: sea.program @widths
// CHECK: %[[V:.*]] = seaimp.var "alloca.1.mem"
// CHECK: seaimp.store %[[V]]
// CHECK: seaimp.load %[[V]]{{.*}} -> i8
// CHECK: seaimp.load %[[V]]{{.*}} -> i64
// CHECK-NOT: sea.store
sea.program @widths {
  %c16 = sea.const 16 : i64
  %c1 = sea.const 1 : i64
  %c4 = sea.const 4 : i64
  %m0 = sea.mem.nondet "m" [0] : !m
  %a = sea.alloca %c16 align 8 [1] : i64 -> !sea.ptr<64>
  %v = sea.const 258 : i32
  %m1 = sea.store %m0[%a], %v inplace : !m, i32
  %a1 = sea.ptr.add %a, %c1 : !sea.ptr<64>, i64
  %x = sea.load %m1[%a1] : !m -> i8
  %a4 = sea.ptr.add %a, %c4 : !sea.ptr<64>, i64
  %y = sea.load %m1[%a4] : !m -> i64
  sea.print "x" %x : i8
  sea.print "y" %y : i64
  sea.halt
}

// A constant root: the new memory starts as the same constant.
// CHECK-LABEL: sea.program @constroot
// CHECK: %[[C:.*]] = sea.const 7 : i8
// CHECK: seaimp.var "c.mem" init %[[C]] : !seaimp.var<!sea.mem<!sea.ptr<64>, i8>>
// LOWER-LABEL: sea.program @constroot
// LOWER: sea.mem.const %{{.*}} : !sea.mem<!sea.ptr<64>, i8>
// LOWER: sea.mem.const %{{.*}} : !sea.mem<!sea.ptr<64>, i8>
sea.program @constroot {
  %c8 = sea.const 8 : i64
  %k = sea.const 7 : i8
  %m0 = sea.mem.const %k : !m
  %a = sea.alloca %c8 align 8 [1] label "c" : i64 -> !sea.ptr<64>
  %x = sea.load %m0[%a] : !m -> i32
  sea.print "x" %x : i32
  sea.halt
}

// An object allocated in a loop: each execution a new object, whose cells
// start as the new memory's root.
// CHECK-LABEL: sea.program @inloop
// CHECK: seaimp.var "o.mem"
// CHECK: ^bb1(%{{.*}}: i32, %{{.*}}: !sea.mem
// CHECK: sea.alloca
// CHECK: seaimp.load
// CHECK: seaimp.store
sea.program @inloop {
  %c4 = sea.const 4 : i64
  %c0 = sea.const 0 : i32
  %c3 = sea.const 3 : i32
  %one = sea.const 1 : i32
  %m0 = sea.mem.nondet "m" [0] : !m
  sea.br ^head(%c0, %m0 : i32, !m)
^head(%i: i32, %m: !m):
  %lt = sea.icmp slt, %i, %c3 : i32
  sea.cond_br %lt, ^body, ^done
^body:
  %o = sea.alloca %c4 align 4 [1] label "o" : i64 -> !sea.ptr<64>
  %x = sea.load %m[%o] : !m -> i32
  sea.print "x" %x : i32
  %m1 = sea.store %m[%o], %i inplace : !m, i32
  %i1 = sea.add %i, %one : i32
  sea.br ^head(%i1, %m1 : i32, !m)
^done:
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
