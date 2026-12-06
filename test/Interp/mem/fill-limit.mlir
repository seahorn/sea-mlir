// RUN: sea-run %s --program=at_limit --missing=zero | FileCheck %s --check-prefix=OK
// RUN: not sea-run %s --program=over_limit --missing=zero 2>&1 | FileCheck %s --check-prefix=OVER
// RUN: not sea-run %s --program=huge --missing=zero 2>&1 | FileCheck %s --check-prefix=HUGE
// RUN: not sea-run %s --program=over_limit --missing=zero --defer-memory-errors 2>&1 | FileCheck %s --check-prefix=DEFER

// sea.mem.fill is bounded like memset and memhavoc: more than the
// interpreter's 2^20 cells is refused (kind limit), not run.

// OK: status: halted
// OVER: status: error
// OVER: message: fill of 1048577 cells exceeds the interpreter limit
// A limit is never deferred.
// DEFER: status: error
// DEFER-NOT: deferred:
// HUGE: status: error
// HUGE: message: fill of 1099511627776 cells exceeds the interpreter limit

!m = !sea.mem<!sea.ptr<64>, i8>

sea.program @at_limit {
  %m0 = sea.mem.nondet "m" [0] : !m
  %n = sea.const 0x100000 : i64
  %p = sea.malloc %n align 8 [1] : i64 -> !sea.ptr<64>
  %m1 = sea.mem.fill %m0[%p], dense<7> : tensor<1048576xi8> inplace : !m
  sea.halt
}

sea.program @over_limit {
  %m0 = sea.mem.nondet "m" [0] : !m
  %n = sea.const 0x100001 : i64
  %p = sea.malloc %n align 8 [1] : i64 -> !sea.ptr<64>
  %m1 = sea.mem.fill %m0[%p], dense<7> : tensor<1048577xi8> inplace : !m
  sea.halt
}

sea.program @huge {
  %m0 = sea.mem.nondet "m" [0] : !m
  %n = sea.const 0x10000000000 : i64
  %p = sea.malloc %n align 8 [1] : i64 -> !sea.ptr<64>
  %m1 = sea.mem.fill %m0[%p], dense<0> : tensor<1099511627776xi8> inplace : !m
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
