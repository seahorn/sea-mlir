// RUN: sea-opt --sea-merge-asserts --mlir-print-debuginfo %s | sea-run '--input=7=5,7@[2]=0' - | FileCheck %s
// RUN: sea-opt --sea-merge-asserts --mlir-print-debuginfo %s | sea-run '--input=7=5,7@[2]=0' - > %t.txt
// RUN: sea-opt --sea-merge-asserts --mlir-print-debuginfo %s | sea-run '--input=7=5,7@[2]=0' --format=jsonl - > %t.jsonl
// RUN: %python %sea_src_root/utils/jsonl-check.py --text %t.txt --jsonl %t.jsonl

// sea-merge-asserts moves the failure out of the loop to one landing
// block; assert-ctx is still the context of the original assert, taken
// where the run took the branch to the landing block.
// CHECK: status: assert-failed
// CHECK: assert-op:
// CHECK-NEXT: assert-ctx: [2]
sea.program @cfg {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %three = sea.const 3 : i32
  sea.br ^h(%z : i32)
^h(%i: i32):
  %c = sea.icmp ult, %i, %three : i32
  sea.cond_br %c, ^b, ^x
^b:
  %v = sea.nondet "v" [7] : i32
  %ok = sea.icmp ne, %v, %z : i32
  sea.assert %ok
  %j = sea.add %i, %one : i32
  sea.br ^h(%j : i32)
^x:
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
