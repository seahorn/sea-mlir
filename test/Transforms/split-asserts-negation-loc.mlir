// RUN: sea-opt %s --sea-split-asserts --mlir-print-debuginfo 2>/dev/null | FileCheck %s
// The negation sea-split-asserts assumes for a branch whose false edge
// leads to the part's assert has the branch's source position without its
// names (as sea-prune-edges' negation, docs/design/PruneEdges.md): a name
// is the name of one value, and the xor computes another. The assume keeps
// the branch's location.

// CHECK-LABEL: sea.program @neg.assert1
// CHECK: sea.xor %{{.*}}, %{{.*}} : i1 loc(#[[POS:[a-z0-9]+]])
// CHECK-NEXT: sea.assume %{{.*}} loc(#[[NAMED:[a-z0-9]+]])
// CHECK-DAG: #[[POS]] = loc("s.c":2:3)
// CHECK-DAG: #[[NAMED]] = loc("c"(#[[POS]]))
sea.program @neg {
  %x = sea.nondet "x" [0] : i8
  %k = sea.const 100 : i8
  %c = sea.icmp ult, %x, %k : i8 loc("c"("s.c":2:7))
  sea.cond_br %c, ^other, ^check loc("c"("s.c":2:3))
^other:
  %t = sea.const 1 : i1
  sea.assert %t
  sea.halt
^check:
  %z = sea.const 0 : i8
  %ok = sea.icmp ne, %x, %z : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
