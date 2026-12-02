// RUN: not sea-opt --sea-unroll %s 2>&1 | FileCheck %s
// RUN: not sea-opt --sea-unroll=bound=0 %s 2>&1 | FileCheck %s

// The bound has no default: it must be given, at least 1.
// CHECK: [unroll.bound]
sea.program @p {
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
