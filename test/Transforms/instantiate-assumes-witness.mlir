// RUN: not sea-opt --mlir-print-debuginfo --sea-instantiate-assumes='manifest=%t.json' %s 2>&1 | FileCheck %s

// The witness of a precondition takes the integers the body uses besides
// the entry (here %lim) and the index, and returns the entry's type
// (docs/design/LoopWriteRules.md, 5.3): another signature is an error.

// CHECK: witness @p.pre.b0.witness must have the signature (i32, i64) -> i32{{.*}}[instances.witness-signature]

!k32 = !sea.mem<!sea.addr<64>, i32, keyed>

sea.program @p {
  %T = sea.mem.nondet "T" [0] : !k32
  %N = sea.nondet "N" [1] : i64
  %lim = sea.nondet "lim" [2] : i32
  %all = sea.box.all (%t) = (0) to (%N) {
    %a = sea.addr.from_int %t : i64 to !sea.addr<64>
    %v = sea.load %T[%a] : !k32 -> i32
    %lt = sea.icmp ult, %v, %lim : i32
    sea.yield %lt
  }
  sea.assume %all
  sea.halt
}
sea.func @p.pre.b0.witness(%t: i64) -> i32 {
  %z = sea.const 0 : i32
  sea.return %z : i32
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
