// RUN: not sea-run %s 2>&1 | FileCheck %s
// RUN: not sea-run %s --fuzz=10 2>&1 | FileCheck %s

// The interpreter looks nondet values up by site only: a site with a
// context (an unrolled copy) is refused until lookup by (site, context)
// exists (docs/design/Unroll.md, step 4); its copies would read one value.
// Both runs stop at sea-run's check after parsing (the --fuzz run too);
// the library's own guards (Interpreter::run, sea::fuzz, FuzzServer) are
// not reached from sea-run: Interpreter::run's is tested through sea-vc's
// replay (test/VC/site-context-names.mlir).
// CHECK: [interp.site-context]
sea.program @main {
  %x = sea.nondet "nd" [7] ctx [0] : i32
  %y = sea.nondet "nd" [7] ctx [1] : i32
  %e = sea.icmp eq, %x, %y : i32
  sea.assert %e
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
