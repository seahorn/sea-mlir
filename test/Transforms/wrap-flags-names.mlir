// RUN: sea-opt %s --pass-pipeline='builtin.module(sea.program(sea-wrap-flags{mode=assume}))' --mlir-print-debuginfo | FileCheck %s
// RUN: sea-opt %s --pass-pipeline='builtin.module(sea.program(sea-wrap-flags{mode=assume},cse,canonicalize))' --mlir-print-debuginfo | sea-run - --program=shl --input=0=3 | FileCheck %s --check-prefix=PRINT
// The ops sea-wrap-flags builds to test a promise compute other values
// than the flagged op (an overflow bit, its negation, shl's shift back):
// their location is the op's without its name, so a weak print of the
// op's name (docs/design/Print.md) does not show them. The shift of shl's
// test computes the op's own value and keeps the name; the assume keeps
// the op's location.

// CHECK-LABEL: sea.program @add
// CHECK: sea.saddo {{.*}} loc(#[[A:[a-z0-9]+]])
// CHECK: sea.xor {{.*}} loc(#[[A]])
// CHECK: sea.assume {{.*}} loc(#[[YA:[a-z0-9]+]])
// CHECK: sea.add {{.*}} loc(#[[YA]])
// CHECK-LABEL: sea.program @shl
// CHECK: sea.shl {{.*}} loc(#[[YS:[a-z0-9]+]])
// CHECK: sea.ashr {{.*}} loc(#[[S:[a-z0-9]+]])
// CHECK: sea.icmp ne, {{.*}} loc(#[[S]])
// CHECK: sea.xor {{.*}} loc(#[[S]])
// CHECK: sea.assume {{.*}} loc(#[[YS]])
// CHECK-DAG: #[[A]] = loc("w.c":2:3)
// CHECK-DAG: #[[YA]] = loc("y"(#[[A]]))
// CHECK-DAG: #[[S]] = loc("w.c":3:3)
// CHECK-DAG: #[[YS]] = loc("y"(#[[S]]))

// After cse merges the flagged shl into the test's shift, the print of y
// shows y (3 << 1), not the shift back or a test bit.
// PRINT-NOT: <dangling
// PRINT: print: y = 6 : ui8
sea.program @add {
  %x = sea.nondet "x" [0] : i8
  %one = sea.const 1 : i8
  %y = sea.add %x, %one nsw : i8 loc("y"("w.c":2:3))
  %c = sea.icmp sgt, %y, %x : i8
  sea.assert %c
  sea.halt
}

sea.program @shl {
  %x = sea.nondet "x" [0] : i8
  %s = sea.const 1 : i8
  %y = sea.shl %x, %s nsw : i8 loc("y"("w.c":3:3))
  sea.print "y" = "y" : i8
  %k = sea.const 0 : i8
  %c = sea.icmp ne, %y, %k : i8
  sea.assert %c
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
