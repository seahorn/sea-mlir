// RUN: sea-opt %s --sea-lower-shadow --sea-lower-fat-pointers --canonicalize | sea-run - | FileCheck %s
// RUN: sea-opt %s --sea-lower-shadow --sea-lower-fat-pointers --canonicalize | FileCheck %s --check-prefix=IR
// A key base made by the lowering is the start of its object even when it
// is written as sea.ptr.add of a nonzero constant: sea-lower-fat-pointers
// turns sea.ptr.base p into p + (0 - off(p)), which canonicalize folds to
// (p + 4) + -4. sea-run runs it (no static refusal of such a base;
// docs/design/ShadowMemories.md, 3.1).
!m = !sea.mem<!sea.ptr<8>, i8>

// IR: %[[M4:.*]] = sea.const -4 : i8
// IR: %[[B:.*]] = sea.ptr.add %{{.*}}, %[[M4]]
// IR: sea.shadow.key %[[B]],
// CHECK: status: halted
sea.program @main {
  %c8 = sea.const 8 : i8
  %c4 = sea.const 4 : i8
  %z = sea.const 0 : i8
  %one = sea.const 1 : i8
  %p = sea.alloca %c8 align 1 [0] : i8 -> !sea.ptr<8>
  %q = sea.ptr.add %p, %c4 : !sea.ptr<8>, i8
  %S0 = sea.mem.const %z shadow : !m
  %S1 = sea.store %S0[%q], %one inplace : !m, i8
  %x = sea.load %S1[%q] : !m -> i8
  %ok = sea.icmp eq, %x, %one : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
