// RUN: sea-opt %s --pass-pipeline='builtin.module(sea.program(sea-promote-allocas))' -o %t.promoted.mlir 2>%t.promote.err
// RUN: FileCheck %s --check-prefix=PROMOTE < %t.promoted.mlir
// RUN: sea-vc --lower --program=p %t.promoted.mlir | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc --lower --program=bad %t.promoted.mlir | FileCheck %s --check-prefix=SAT
// RUN: sea-opt %s --pass-pipeline='builtin.module(sea.program(sea-isolate-allocas))' -o %t.isolated.mlir 2>%t.isolate.err
// RUN: FileCheck %s --check-prefix=ISOLATE < %t.isolated.mlir
// RUN: sea-vc --lower --program=p %t.isolated.mlir | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc --lower --program=bad %t.isolated.mlir | FileCheck %s --check-prefix=SAT
// RUN: sea-opt %s --pass-pipeline='builtin.module(sea.program(sea-erase-mem-ssa))' -o %t.erased.mlir
// RUN: FileCheck %s --check-prefix=ERASE < %t.erased.mlir
// RUN: sea-vc --lower --program=p %t.erased.mlir | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc --lower --program=bad %t.erased.mlir | FileCheck %s --check-prefix=SAT
// RUN: sea-vc --lower --program=p %s | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc --lower --program=bad %s | FileCheck %s --check-prefix=SAT

// The memory passes on programs with float values
// (docs/design/FloatingPoint.md, "As implemented (passes)"): a float
// reaches memory only as the integer of a sea.bitcast, so the passes see
// integer loads and stores; the floats and a struct with a float leaf
// around them are moved as they are. @p stores the bits of x, reads them
// back as a float and checks x + 0 against it (unordered for a NaN);
// @bad compares with x + 1. Each pass's output answers as the input.

// PROMOTE: seaimp.var "{{[^"]*}}" [{{[0-9]+}}] : !seaimp.var<i32>
// ISOLATE: seaimp.var "{{[^"]*}}.mem" [{{[0-9]+}}] : !seaimp.var<!sea.mem
// ERASE: seaimp.var "m" [0] : !seaimp.var<!sea.mem
// UNSAT: result: unsat
// SAT: validate: {{.*}} mismatches=0
// SAT: result: sat

!m = !sea.mem<!sea.ptr<64>, i8>
module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
sea.program @p {
  %m0 = sea.mem.nondet "m" [0] : !m
  %n = sea.const 4 : i64
  %a = sea.alloca %n align 4 [1] : i64 -> !sea.ptr<64>
  %x = sea.nondet "x" [2] : f32
  %s = sea.struct.nondet "s" [3] : !sea.struct<f32, i8>
  %b = sea.bitcast %x : f32 to i32
  %m1 = sea.store %m0[%a], %b inplace : !m, i32
  %l = sea.load %m1[%a] : !m -> i32
  %y = sea.bitcast %l : i32 to f32
  %z = sea.const 0.0 : f32
  %y0 = sea.fp.add to_nearest_even %y, %z : f32
  %x0 = sea.fp.add to_nearest_even %x, %z : f32
  %eq = sea.fp.cmp oeq, %y0, %x0 : f32
  %un = sea.fp.cmp uno, %y0, %x0 : f32
  %ok = sea.or %eq, %un : i1
  sea.print "s" %s : !sea.struct<f32, i8>
  sea.assert %ok
  sea.halt
}

sea.program @bad {
  %m0 = sea.mem.nondet "m" [0] : !m
  %n = sea.const 4 : i64
  %a = sea.alloca %n align 4 [1] : i64 -> !sea.ptr<64>
  %x = sea.nondet "x" [2] : f32
  %b = sea.bitcast %x : f32 to i32
  %m1 = sea.store %m0[%a], %b inplace : !m, i32
  %l = sea.load %m1[%a] : !m -> i32
  %y = sea.bitcast %l : i32 to f32
  %one = sea.const 1.0 : f32
  %x1 = sea.fp.add to_nearest_even %x, %one : f32
  %ok = sea.fp.cmp oeq, %y, %x1 : f32
  sea.assert %ok
  sea.halt
}
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
