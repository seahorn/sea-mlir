// A named assert whose location is `callsite("n"(...) at ...)`, the name
// inside the callee location (what an assert inlined from a body carries,
// as opposed to `"n"(callsite(...))`): the part line of --split-asserts
// has name=, --split-asserts-only selects by it, and a replay (sea-vc,
// sea-run) names the assert. A sea.func macro cannot hold an assert, so
// the location is written in the text.
// RUN: sea-vc %s --program=p --lower --split-asserts | FileCheck %s --check-prefix=SPLIT
// RUN: sea-vc %s --program=p --lower --split-asserts --split-asserts-only=m.claim | FileCheck %s --check-prefix=ONLY
// RUN: sea-vc %s --program=p --lower | FileCheck %s --check-prefix=REPLAY
// RUN: sea-run %s --program=p --input=0=5 | FileCheck %s --check-prefix=RUNOUT

// SPLIT: split-asserts.part: 0 at=m.c:3:5 inlined-at=p.c:10:3 name=m.claim
// ONLY: split-asserts.only: part=0 asserts=1 unchecked=0
// ONLY-NEXT: split-asserts.part: 0 at=m.c:3:5 inlined-at=p.c:10:3 name=m.claim
// REPLAY: replay: assert-op: m.c:3:5 inlined-at=p.c:10:3 name=m.claim
// RUNOUT: assert-op: m.c:3:5 inlined-at=p.c:10:3 name=m.claim

sea.program @p {
  %x = sea.nondet "x" [0] : i8
  %c5 = sea.const 5 : i8
  %ok = sea.icmp ne, %x, %c5 : i8
  sea.assert %ok loc(callsite("m.claim"("m.c":3:5) at "p.c":10:3))
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
