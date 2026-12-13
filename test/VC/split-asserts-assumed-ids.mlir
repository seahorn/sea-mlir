// --split-asserts-log names each assumed assert as the part lines do: its
// location (and ` inlined-at=`), ` name=` when its location has a name,
// and ` part=<j>`, the number of the part that checks it (jsonl: `parts`,
// an array of part numbers, and `at_name`, an array of names, "" for an
// unnamed one, both parallel to `at`). A part assumes the asserts on a
// path to its own, not every earlier one: part 2 does not assume part 1's.
// The part line keeps the count, `assumed=`.
// RUN: sea-vc %s --lower --split-asserts --split-asserts-log | FileCheck %s
// RUN: sea-vc %s --lower --split-asserts --split-asserts-log --format=jsonl | FileCheck %s --check-prefix=JSON
// RUN: sea-vc %s --lower --split-asserts --split-asserts-log > %t.txt
// RUN: sea-vc %s --lower --split-asserts --split-asserts-log --format=jsonl > %t.jsonl
// RUN: %python %sea_src_root/utils/jsonl-check.py --text %t.txt --jsonl %t.jsonl \
// RUN:   --require split-asserts.assumed:parts,at_name,at_inlined
// With --split-asserts-only the parts named this way are not run, and keep
// the numbers of the full split.
// RUN: sea-vc %s --lower --split-asserts --split-asserts-log --split-asserts-only=last | FileCheck %s --check-prefix=ONLY

// CHECK: split-asserts.part: 0 at=t.c:1:3 name=first assumed=0 result=unsat
// CHECK-NEXT: split-asserts.assumed: 0 none
// CHECK-NEXT: split-asserts.part: 1 at=t.c:2:3 assumed=1 result=unsat
// CHECK-NEXT: split-asserts.assumed: 1 t.c:1:3 name=first part=0{{$}}
// CHECK-NEXT: split-asserts.part: 2 at=h.c:3:5 inlined-at=t.c:3:3 name=helper assumed=1 result=unsat
// CHECK-NEXT: split-asserts.assumed: 2 t.c:1:3 name=first part=0{{$}}
// CHECK-NEXT: split-asserts.part: 3 at=t.c:4:3 name=last assumed=3 result=unsat
// CHECK-NEXT: split-asserts.assumed: 3 t.c:1:3 name=first part=0 t.c:2:3 part=1 h.c:3:5 inlined-at=t.c:3:3 name=helper part=2{{$}}
// CHECK: result: unsat

// JSON: {"kind":"split-asserts.assumed","part":0,"at":[],"parts":[],"text"
// JSON: {"kind":"split-asserts.assumed","part":1,"at":["t.c:1:3"],"at_name":["first"],"parts":[0],"text"
// JSON: {"kind":"split-asserts.assumed","part":3,"at":["t.c:1:3","t.c:2:3","h.c:3:5"],"at_inlined":{{\[\[\],\[\],\["t.c:3:3"\]\]}},"at_name":["first","","helper"],"parts":[0,1,2],"text"

// ONLY: split-asserts.only: part=3 asserts=4 unchecked=3
// ONLY: split-asserts.part: 3 at=t.c:4:3 name=last assumed=3 result=unsat
// ONLY-NEXT: split-asserts.assumed: 3 t.c:1:3 name=first part=0 t.c:2:3 part=1 h.c:3:5 inlined-at=t.c:3:3 name=helper part=2{{$}}
// ONLY: split-asserts.under: earlier-asserts
sea.program @p {
  %x = sea.nondet "x" [0] : i8
  %s = sea.nondet "s" [1] : i1
  %c10 = sea.const 10 : i8
  %c11 = sea.const 11 : i8
  %c12 = sea.const 12 : i8
  %c13 = sea.const 13 : i8
  %c9 = sea.const 9 : i8
  %pre = sea.icmp ult, %x, %c9 : i8
  sea.assume %pre
  %a0 = sea.icmp ult, %x, %c10 : i8
  sea.assert %a0 loc("first"("t.c":1:3))
  sea.cond_br %s, ^l, ^r
^l:
  %a1 = sea.icmp ult, %x, %c11 : i8
  sea.assert %a1 loc("t.c":2:3)
  sea.br ^j
^r:
  %a2 = sea.icmp ult, %x, %c12 : i8 loc(callsite("helper"("h.c":3:5) at "t.c":3:3))
  sea.assert %a2 loc(callsite("helper"("h.c":3:5) at "t.c":3:3))
  sea.br ^j
^j:
  %a3 = sea.icmp ult, %x, %c13 : i8
  sea.assert %a3 loc("last"("t.c":4:3))
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
