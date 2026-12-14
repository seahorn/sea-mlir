// sea-promote-allocas (docs/design/PromoteAllocas.md): private cells ->
// one seaimp variable per slot, then sea-lower-seaimp makes SSA values.
// RUN: sea-opt --mlir-disable-threading --sea-promote-allocas %s 2>%t.err | FileCheck %s
// RUN: FileCheck %s --check-prefix=STAT < %t.err
// RUN: FileCheck %s --check-prefix=WARN < %t.err
// WARN: [promote.weak-print-mem]
// RUN: sea-opt --sea-promote-allocas --sea-lower-seaimp --canonicalize %s 2>/dev/null | FileCheck %s --check-prefix=LOWER

!m = !sea.mem<!sea.ptr<64>, i8>

// A struct-like object with three disjoint slots (i32 at 0 and 4, i64 at
// 8; reached by ptr.add and a constant ptr.index): three variables. The
// root is nondet and the alloca in the entry block: a slot starts as its
// variable's initial value (no set; after the lowering a sea.nondet with
// the variable's name), read here for offsets 0 and 8 only.
// STAT: promote: program=fields objects=1 promoted=1 kept=0 slots=3
// CHECK-LABEL: sea.program @fields
// CHECK-DAG: %[[V0:.*]] = seaimp.var "s.0" [{{[0-9]+}}] : !seaimp.var<i32>
// CHECK-DAG: %[[V4:.*]] = seaimp.var "s.4" [{{[0-9]+}}] : !seaimp.var<i32>
// CHECK-DAG: %[[V8:.*]] = seaimp.var "s.8" [{{[0-9]+}}] : !seaimp.var<i64>
// CHECK: sea.alloca
// CHECK-NOT: sea.nondet "s.
// CHECK: seaimp.set %[[V4]]
// CHECK-NOT: sea.store
// CHECK-NOT: sea.load
// CHECK: sea.halt
// LOWER-LABEL: sea.program @fields
// LOWER-DAG: sea.nondet "s.0"
// LOWER-DAG: sea.nondet "s.8"
// LOWER-NOT: sea.nondet "s.4"
// LOWER: sea.halt
sea.program @fields {
  %c16 = sea.const 16 : i64
  %c4 = sea.const 4 : i64
  %m0 = sea.mem.nondet "m" [0] : !m
  %s = sea.alloca %c16 align 8 [1] label "s" : i64 -> !sea.ptr<64>
  %v = sea.nondet "v" [2] : i32
  %s4 = sea.ptr.add %s, %c4 : !sea.ptr<64>, i64
  %m1 = sea.store %m0[%s4], %v inplace : !m, i32
  %c1 = sea.const 1 : i64
  %s8 = sea.ptr.index %s [%c1] strides [8] offset 0 inbounds : !sea.ptr<64>, i64
  %x = sea.load %m1[%s] : !m -> i32
  %y = sea.load %m1[%s8] : !m -> i64
  sea.print "x" %x : i32
  sea.print "y" %y : i64
  sea.halt
}

// A constant root: a slot starts as the cell repeated over its width
// (0xAB -> 0xABABABAB as an i32), the only memory left is unused.
// STAT: promote: program=splat objects=1 promoted=1 kept=0 slots=1
// LOWER-LABEL: sea.program @splat
// LOWER: %[[K:.*]] = sea.const -1414812757 : i32
// LOWER: sea.print "x" %[[K]] : i32
sea.program @splat {
  %c4 = sea.const 4 : i64
  %ab = sea.const 171 : i8
  %m0 = sea.mem.const %ab : !m
  %a = sea.alloca %c4 align 4 [1] : i64 -> !sea.ptr<64>
  %x = sea.load %m0[%a] : !m -> i32
  sea.print "x" %x : i32
  sea.halt
}

// A counter cell in a CFG loop: after the lowering the counter is a block
// argument of the loop head, and no memory access is left.
// STAT: promote: program=counter objects=1 promoted=1 kept=0 slots=1
// LOWER-LABEL: sea.program @counter
// LOWER-NOT: sea.load
// LOWER-NOT: sea.store
// LOWER: ^bb1(%[[I:.*]]: i32):
// LOWER: sea.add %[[I]]
sea.program @counter {
  %c4 = sea.const 4 : i64
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %n = sea.nondet "n" [0] : i32
  %m0 = sea.mem.nondet "m" [1] : !m
  %a = sea.alloca %c4 align 4 [2] : i64 -> !sea.ptr<64>
  %m1 = sea.store %m0[%a], %z inplace : !m, i32
  sea.br ^head(%m1 : !m)
^head(%m: !m):
  %i = sea.load %m[%a] : !m -> i32
  %lt = sea.icmp ult, %i, %n : i32
  sea.cond_br %lt, ^body, ^done
^body:
  %i1 = sea.add %i, %one : i32
  %m2 = sea.store %m[%a], %i1 inplace : !m, i32
  sea.br ^head(%m2 : !m)
^done:
  %e = sea.icmp eq, %i, %n : i32
  sea.assert %e
  sea.halt
}

// An object allocated in a CFG loop is a new object in each iteration: its
// slot starts again at the alloca (a fresh nondet per execution), not with
// the previous iteration's value.
// STAT: promote: program=inloop objects=1 promoted=1 kept=0 slots=1
// CHECK-LABEL: sea.program @inloop
// CHECK: {{^}}  ^bb1(
// CHECK-NEXT: sea.alloca
// CHECK-NEXT: %[[I:.*]] = sea.nondet
// CHECK-NEXT: seaimp.set %{{.*}}, %[[I]]
sea.program @inloop {
  %c4 = sea.const 4 : i64
  %m0 = sea.mem.nondet "m" [0] : !m
  sea.br ^head(%m0 : !m)
^head(%m: !m):
  %a = sea.alloca %c4 align 4 [1] : i64 -> !sea.ptr<64>
  %x = sea.load %m[%a] : !m -> i32
  sea.print "x" %x : i32
  %m1 = sea.store %m[%a], %x inplace : !m, i32
  %k = sea.nondet "k" [2] : i1
  sea.cond_br %k, ^head(%m1 : !m), ^done
^done:
  sea.halt
}

// Aligned i32 words, an object aligned to the word: an i64 slot over two
// words starts as the constant word repeated (0x01020304 twice).
// STAT: promote: program=words objects=1 promoted=1 kept=0 slots=1
// LOWER-LABEL: sea.program @words
// LOWER: %[[K:.*]] = sea.const 72623859723010820 : i64
// LOWER: sea.print "x" %[[K]] : i64
sea.program @words {
  %c8 = sea.const 8 : i64
  %w = sea.const 16909060 : i32
  %m0 = sea.mem.const %w : !sea.mem<!sea.ptr<64>, i32, aligned>
  %a = sea.alloca %c8 align 4 [1] : i64 -> !sea.ptr<64>
  %x = sea.load %m0[%a] : !sea.mem<!sea.ptr<64>, i32, aligned> -> i64
  sea.print "x" %x : i64
  sea.halt
}

// A weak print.mem (by name) in a program with a promoted object shows the
// memory, which no longer holds the promoted stores: warned.
// STAT: promote: program=weakprint objects=1 promoted=1 kept=0 slots=1
sea.program @weakprint {
  %c4 = sea.const 4 : i64
  %v = sea.const 9 : i32
  %m0 = sea.mem.nondet "mem" [0] : !m
  %a = sea.alloca %c4 align 4 [1] : i64 -> !sea.ptr<64>
  %m1 = sea.store %m0[%a], %v inplace : !m, i32
  sea.print.mem "a" = "mem"["a"] : i32
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
