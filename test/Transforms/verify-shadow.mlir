// RUN: not sea-opt %s --sea-verify-shadow 2>&1 | FileCheck %s
// RUN: not sea-run %s --program=mixed 2>&1 | FileCheck %s --check-prefix=INTERP
// RUN: sea-run %s --program=fine --input=0=1 2>&1 | FileCheck %s --check-prefix=OK
// The shadow-memory refusals (docs/design/ShadowMemories.md, section 4):
// sea-vc's lowering (sea-verify-shadow) and the interpreter refuse the same
// programs.

!m = !sea.mem<!sea.ptr<64>, i8>

// A memory value that is a shadow memory on one path and a data memory on
// the other.
// CHECK-DAG: shadow memory {{.*}}on one path and a data memory on another{{.*}}[shadow.mixed-chain]
// INTERP-DAG: [shadow.mixed-chain]
// INTERP-DAG: status: error
sea.program @mixed {
  %z = sea.const 0 : i8
  %c = sea.nondet "c" [0] : i1
  %s = sea.mem.const %z shadow : !m
  %d = sea.mem.nondet "d" [1] : !m
  sea.cond_br %c, ^a, ^b
^a:
  sea.br ^j(%s : !m)
^b:
  sea.br ^j(%d : !m)
^j(%x: !m):
  sea.halt
}

// A memmove from a shadow memory into a data memory.
// CHECK-DAG: memmove between a shadow memory and a data memory{{.*}}[shadow.memmove-mixed]
sea.program @memmove {
  %z = sea.const 0 : i8
  %n = sea.const 4 : i64
  %p = sea.alloca %n align 1 [0] : i64 -> !sea.ptr<64>
  %s = sea.mem.const %z shadow : !m
  %d = sea.mem.nondet "d" [1] : !m
  %d1 = sea.memmove %d[%p], %s[%p], %n inplace : !m
  sea.halt
}

// A pointer stored into a shadow memory.
// CHECK-DAG: a pointer or address in a shadow memory{{.*}}[shadow.pointer-cell]
sea.program @pointer {
  %z = sea.const 0 : i8
  %n = sea.const 8 : i64
  %p = sea.alloca %n align 8 [0] : i64 -> !sea.ptr<64>
  %s = sea.mem.const %z shadow : !m
  %s1 = sea.store %s[%p], %p inplace : !m, !sea.ptr<64>
  sea.halt
}

// Accepted: a shadow memory through a join of shadow versions, a memmove
// within it, integer cells.
// OK-NOT: [shadow.
// OK: status: halted
sea.program @fine {
  %z = sea.const 0 : i8
  %v = sea.const 1 : i8
  %n = sea.const 4 : i64
  %c = sea.nondet "c" [0] : i1
  %p = sea.alloca %n align 1 [1] : i64 -> !sea.ptr<64>
  %s = sea.mem.const %z shadow : !m
  sea.cond_br %c, ^a, ^b
^a:
  %s1 = sea.store %s[%p], %v inplace : !m, i8
  sea.br ^j(%s1 : !m)
^b:
  sea.br ^j(%s : !m)
^j(%x: !m):
  %one = sea.const 1 : i64
  %q = sea.ptr.add %p, %one : !sea.ptr<64>, i64
  %x1 = sea.memmove %x[%q], %x[%p], %one inplace : !m
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
