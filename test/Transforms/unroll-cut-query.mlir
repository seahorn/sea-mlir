// RUN: sea-opt --sea-lcssa --sea-unroll=bound=2 --sea-unroll-cut-query --mlir-print-debuginfo %s | FileCheck %s
// RUN: sea-opt --sea-lcssa --sea-unroll=bound=2 --sea-unroll-cut-query --sea-merge-asserts %s 2>&1 | FileCheck %s --check-prefix=MERGE

// sea-unroll-cut-query (Unroll.md step 5): the program's assert becomes
// an assume, and the cut becomes an assert of false whose location names
// it (unroll.cut.<n>), then a halt. sea-merge-asserts does not report that
// constant assert (it is the query's target, not a folded check).
// CHECK-NOT: sea.unreachable
// CHECK: sea.assume %{{.*}} loc([[A:#loc[0-9]*]])
// CHECK: sea.assert %{{.*}} loc([[C:#loc[0-9]*]])
// CHECK-NEXT: sea.halt {sea.block_ids = ["unroll.cut.0"]}
// CHECK: [[C]] = loc("unroll.cut.0"(
// MERGE-NOT: fold.assert-false
sea.program @p {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %n = sea.nondet "n" [0] : i32
  sea.br ^h(%z : i32)
^h(%i: i32):
  %c = sea.icmp ult, %i, %n : i32
  sea.cond_br %c, ^body, ^exit
^body:
  %j = sea.add %i, %one : i32
  sea.br ^h(%j : i32)
^exit:
  %ok = sea.icmp ne, %i, %n : i32
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
