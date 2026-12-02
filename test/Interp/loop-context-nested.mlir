// RUN: sea-run --program=nested '--input=7=5,7@[1,0]=9' %s | FileCheck %s
// RUN: sea-run --program=nested '--input=7=5,7@[1,0]=9' %s > %t.txt
// RUN: sea-run --program=nested '--input=7=5,7@[1,0]=9' --format=jsonl %s > %t.jsonl
// RUN: %python %sea_src_root/utils/jsonl-check.py --text %t.txt --jsonl %t.jsonl
// RUN: sea-run --program=irr --missing=zero %s | FileCheck %s --check-prefix=IRR

// Nested loops: the context of a site in the inner loop is [i, j], and an
// --input list may hold contexts (a comma inside brackets does not
// separate entries). An irreducible CFG (sea-unroll refuses it) runs
// without contexts: one value per site, no ctx= (Unroll.md, step 4).
// CHECK: nondet: site=7 ctx=[0,0] {{.*}}value=5
// CHECK: nondet: site=7 ctx=[1,0] {{.*}}value=9
// CHECK: status: halted
// IRR-NOT: ctx=
// IRR: status: halted
sea.program @nested {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %two = sea.const 2 : i32
  sea.br ^oh(%z : i32)
^oh(%i: i32):
  %c = sea.icmp ult, %i, %two : i32
  sea.cond_br %c, ^ob, ^end
^ob:
  sea.br ^ih(%z : i32)
^ih(%j: i32):
  %d = sea.icmp ult, %j, %one : i32
  sea.cond_br %d, ^ib, ^ox
^ib:
  %v = sea.nondet "v" [7] : i32
  sea.print "v" %v : i32
  %j1 = sea.add %j, %one : i32
  sea.br ^ih(%j1 : i32)
^ox:
  %i1 = sea.add %i, %one : i32
  sea.br ^oh(%i1 : i32)
^end:
  sea.halt
}

sea.program @irr {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %three = sea.const 3 : i32
  %e = sea.nondet "e" [0] : i1
  sea.cond_br %e, ^a(%z : i32), ^b(%z : i32)
^a(%i: i32):
  %x = sea.nondet "x" [1] : i32
  %i1 = sea.add %i, %one : i32
  sea.br ^b(%i1 : i32)
^b(%k: i32):
  %y = sea.nondet "y" [2] : i32
  %c = sea.icmp ult, %k, %three : i32
  sea.cond_br %c, ^a(%k : i32), ^x
^x:
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
