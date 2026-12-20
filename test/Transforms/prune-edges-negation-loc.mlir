// RUN: sea-opt %s --sea-prune-edges --mlir-print-debuginfo | FileCheck %s
// The negation sea-prune-edges assumes for a cond_br whose true edge is
// dead has the branch's source position (without its name), as the
// exporter's negations have the position of the check they guard. The
// canonicalize rounds turn `xor %c, true` of a single-use comparison into
// the inverse comparison at the xor's position: that op computes !c, so
// it must not have the position of %c (a value compared by position, as
// utils/fuzz-vc.py compares a program with its lowering, would read the
// negated value there).

// CHECK-LABEL: sea.program @dead_true
// CHECK: sea.icmp sge, %{{.*}}, %{{.*}} : i16 loc(#[[BR:.*]])
// CHECK: sea.assume %{{.*}} loc(#[[BR_NAMED:.*]])
// CHECK-NOT: "x.c":2:3
// CHECK-DAG: #[[BR]] = loc("x.c":3:3)
// CHECK-DAG: #[[BR_NAMED]] = loc("br"(#[[BR]]))
sea.program @dead_true {
  %k = sea.const 20986 : i16
  %x = sea.nondet "x" [0] : i16
  %c = sea.icmp slt, %x, %k : i16 loc("cmp"("x.c":2:3))
  sea.cond_br %c, ^dead, ^live loc("br"("x.c":3:3))
^dead:
  sea.unreachable
^live:
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
