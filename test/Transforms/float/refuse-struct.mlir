// RUN: not sea-opt %s --pass-pipeline='builtin.module(sea.program(sea-promote-allocas))' 2>&1 | FileCheck %s --check-prefix=PROMOTE
// RUN: not sea-opt %s --pass-pipeline='builtin.module(sea.program(sea-isolate-allocas))' 2>&1 | FileCheck %s --check-prefix=ISOLATE
// RUN: not sea-opt %s --pass-pipeline='builtin.module(sea.program(sea-erase-mem-ssa))' 2>&1 | FileCheck %s --check-prefix=ERASE
// RUN: not sea-opt %s --pass-pipeline='builtin.module(sea-summarize-loops)' 2>&1 | FileCheck %s --check-prefix=SUMMARIZE
// RUN: not sea-opt %s --pass-pipeline='builtin.module(sea-instantiate-assumes{manifest=%t.json})' 2>&1 | FileCheck %s --check-prefix=INSTANCES
// RUN: not sea-opt %s --pass-pipeline='builtin.module(sea-test-loop-writes)' 2>&1 | FileCheck %s --check-prefix=WRITES

// A struct with a float leaf is a float value too: the only float below is the
// f32 field of the struct (docs/design/FloatingPoint.md, 7.1 item 8).
// PROMOTE: [promote.float-value]
// ISOLATE: [isolate.float-value]
// ERASE: [erase-mem-ssa.float-value]
// SUMMARIZE: [summarize.float-value]
// INSTANCES: [instances.float-value]
// WRITES: [loop-writes.float-value]

!s = !sea.struct<f32, i8>

sea.program @p {
  %st = sea.struct.nondet "s" [0] : !s
  %c = sea.const 3 : i8
  %st2 = sea.struct.insert %c, %st[1] : i8 into !s
  sea.print "s" %st2 : !s
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
