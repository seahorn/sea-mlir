// RUN: not sea-opt %s --pass-pipeline='builtin.module(sea.program(sea-promote-allocas))' 2>&1 | FileCheck %s --check-prefix=PROMOTE
// RUN: not sea-opt %s --pass-pipeline='builtin.module(sea.program(sea-isolate-allocas))' 2>&1 | FileCheck %s --check-prefix=ISOLATE
// RUN: not sea-opt %s --pass-pipeline='builtin.module(sea.program(sea-erase-mem-ssa))' 2>&1 | FileCheck %s --check-prefix=ERASE
// RUN: not sea-opt %s --pass-pipeline='builtin.module(sea-summarize-loops)' 2>&1 | FileCheck %s --check-prefix=SUMMARIZE
// RUN: not sea-opt %s --pass-pipeline='builtin.module(sea-instantiate-assumes{manifest=%t.json})' 2>&1 | FileCheck %s --check-prefix=INSTANCES
// RUN: not sea-opt %s --pass-pipeline='builtin.module(sea-test-loop-writes)' 2>&1 | FileCheck %s --check-prefix=WRITES

// The passes not audited for float values (docs/design/FloatingPoint.md,
// 7.1 item 8) refuse a program with one, at the first: <kind>.float-value.
// PROMOTE: sea-promote-allocas is not audited for floating point: a value of type f32 in 'sea.nondet' {{.*}}[promote.float-value]
// ISOLATE: [isolate.float-value]
// ERASE: [erase-mem-ssa.float-value]
// SUMMARIZE: [summarize.float-value]
// INSTANCES: [instances.float-value]
// WRITES: [loop-writes.float-value]

!m = !sea.mem<!sea.ptr<64>, i8>

sea.program @p {
  %m0 = sea.mem.nondet "m" [0] : !m
  %n = sea.const 4 : i64
  %a = sea.alloca %n align 4 [1] : i64 -> !sea.ptr<64>
  %x = sea.nondet "x" [2] : f32
  %b = sea.bitcast %x : f32 to i32
  %m1 = sea.store %m0[%a], %b inplace : !m, i32
  %l = sea.load %m1[%a] : !m -> i32
  %ok = sea.icmp eq, %l, %b : i32
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
