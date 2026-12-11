// RUN: sea-opt --mlir-print-debuginfo --sea-instantiate-assumes='manifest=%t.json' %s -o %t.mlir 2>%t.err
// RUN: FileCheck %s --check-prefix=WARN < %t.err
// RUN: FileCheck %s --check-prefix=MAN < %t.json
// RUN: not sea-vc %t.mlir --lower 2>&1 | FileCheck %s --check-prefix=REFUSED

// A sea.box.all assumption that sea-instantiate-assumes does not take
// stays, and sea-vc refuses it as before (docs/design/LoopWriteRules.md,
// 5.5).

// WARN: [instances.body-form]
// MAN: "refusal": "instances.body-form",
// MAN-NEXT: "status": "refused",
// REFUSED: [box-all.use-assume]

!k = !sea.mem<!sea.addr<64>, i64, keyed>
!m = !sea.mem<!sea.ptr<64>, i8>

// A body that reads the memory at another index than its own: the pass
// does not take it, and sea-vc refuses the assumption as before.
sea.program @not_taken {
  %T = sea.mem.nondet "T" [0] : !k
  %N = sea.nondet "N" [1] : i64
  %all = sea.box.all (%t) = (0) to (%N) {
    %c1 = sea.const 1 : i64
    %t1 = sea.add %t, %c1 : i64
    %a = sea.addr.from_int %t1 : i64 to !sea.addr<64>
    %v = sea.load %T[%a] : !k -> i64
    %b = sea.const 10 : i64
    %lt = sea.icmp ult, %v, %b : i64
    sea.yield %lt
  }
  sea.assume %all
  %t = sea.const true
  sea.assert %t
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
