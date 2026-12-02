// RUN: sea-opt %s --pass-pipeline='builtin.module(sea.program(sea-print-weaken))' | FileCheck %s
// RUN: sea-opt %s --pass-pipeline='builtin.module(sea.program(sea-print-weaken,sea-print-strengthen))' | FileCheck %s --check-prefix=STRONG

// A weak print names a site's value by its site and context (nd.<site>
// .<ctx...>): two copies of one site are two names, and strengthening
// finds each copy again.
!m = !sea.mem<!sea.addr<64>, i8>
sea.program @main {
  // STRONG: %[[X:.*]] = sea.nondet "nd" [7] ctx [0]
  %x = sea.nondet "nd" [7] ctx [0] : i8
  // STRONG: %[[Y:.*]] = sea.nondet "nd" [7] ctx [1]
  %y = sea.nondet "nd" [7] ctx [1] : i8
  %m = sea.mem.nondet "heap" [1] ctx [2, 0] : !m
  %i = sea.nondet "nd" [3] : i64
  %p = sea.addr.from_int %i : i64 to !sea.addr<64>
  // CHECK: sea.print "x" = "nd.7.0" : i8
  // STRONG: sea.print "x" %[[X]] : i8
  sea.print "x" %x : i8
  // CHECK: sea.print "y" = "nd.7.1" : i8
  // STRONG: sea.print "y" %[[Y]] : i8
  sea.print "y" %y : i8
  // CHECK: sea.print.mem "m" = "nd.1.2.0"
  sea.print.mem "m" %m[%p] : !m -> i8
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
