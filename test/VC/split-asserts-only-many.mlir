// A selector that matches nothing lists the first ten asserts, then how
// many more there are.
// RUN: not sea-vc %s --program=many --lower --split-asserts --split-asserts-only=nosuch 2>&1 | FileCheck %s
// CHECK: no assert matches (12 asserts; no part run)
// CHECK-COUNT-10: {{^  part=[0-9]+ at=m.c:}}
// CHECK-NEXT: ... 2 more: run without --split-asserts-only
// CHECK-NOT: part=10

sea.program @many {
  %x = sea.nondet "x" [0] : i8
  %c0 = sea.const 1 : i8
  %a0 = sea.icmp ne, %x, %c0 : i8
  sea.assert %a0 loc("m.c":1:1)
  %c1 = sea.const 2 : i8
  %a1 = sea.icmp ne, %x, %c1 : i8
  sea.assert %a1 loc("m.c":2:1)
  %c2 = sea.const 3 : i8
  %a2 = sea.icmp ne, %x, %c2 : i8
  sea.assert %a2 loc("m.c":3:1)
  %c3 = sea.const 4 : i8
  %a3 = sea.icmp ne, %x, %c3 : i8
  sea.assert %a3 loc("m.c":4:1)
  %c4 = sea.const 5 : i8
  %a4 = sea.icmp ne, %x, %c4 : i8
  sea.assert %a4 loc("m.c":5:1)
  %c5 = sea.const 6 : i8
  %a5 = sea.icmp ne, %x, %c5 : i8
  sea.assert %a5 loc("m.c":6:1)
  %c6 = sea.const 7 : i8
  %a6 = sea.icmp ne, %x, %c6 : i8
  sea.assert %a6 loc("m.c":7:1)
  %c7 = sea.const 8 : i8
  %a7 = sea.icmp ne, %x, %c7 : i8
  sea.assert %a7 loc("m.c":8:1)
  %c8 = sea.const 9 : i8
  %a8 = sea.icmp ne, %x, %c8 : i8
  sea.assert %a8 loc("m.c":9:1)
  %c9 = sea.const 10 : i8
  %a9 = sea.icmp ne, %x, %c9 : i8
  sea.assert %a9 loc("m.c":10:1)
  %c10 = sea.const 11 : i8
  %a10 = sea.icmp ne, %x, %c10 : i8
  sea.assert %a10 loc("m.c":11:1)
  %c11 = sea.const 12 : i8
  %a11 = sea.icmp ne, %x, %c11 : i8
  sea.assert %a11 loc("m.c":12:1)
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
