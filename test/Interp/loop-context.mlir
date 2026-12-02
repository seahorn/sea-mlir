// RUN: sea-run --input=7=5 '--input=7@[1]=9' %s | FileCheck %s
// RUN: sea-run --input=7=5 '--input=7@[1]=9' --format=jsonl %s | FileCheck %s --check-prefix=JSON
// RUN: sea-run --input=7=5 '--input=7@[1]=9' %s | grep -E '^nondet:' > %t.corpus
// RUN: sea-run --input-file=%t.corpus %s | FileCheck %s
// RUN: not sea-run '--input=7@[1' %s 2>&1 | FileCheck %s --check-prefix=BAD
// RUN: not sea-run '--input=7@[1=9,7=5' %s 2>&1 | FileCheck %s --check-prefix=BAD
// RUN: sea-run --input=7=5 '--input=7@[1]=9' --format=jsonl %s > %t.jsonl
// RUN: sea-run --input=7=5 '--input=7@[1]=9' %s > %t.txt
// RUN: %python %sea_src_root/utils/jsonl-check.py --text %t.txt --jsonl %t.jsonl
// RUN: sea-opt --sea-lcssa --sea-unroll=bound=4 %s | sea-run --input=7=5 '--input=7@[1]=9' - | FileCheck %s

// A site in a loop has one value per (site, context) (docs/design/
// Unroll.md, "Nondet in a loop and replay"): the interpreter tracks the
// context of the loop (here [i], the iteration of the head), and
// `7@[1]=9` gives the second iteration's read its own value over `7=5`,
// which holds in every context. The read lines name the context, and a
// saved run's lines are inputs again. The unrolled program, whose copies
// carry their contexts (`ctx [1]`), runs the same on the same inputs.
// CHECK: nondet: site=7 ctx=[0] {{.*}}value=5
// CHECK: nondet: site=7 ctx=[1] {{.*}}value=9
// CHECK: nondet: site=7 ctx=[2] {{.*}}value=5
// CHECK: print: v = 5
// CHECK-NEXT: print: v = 9
// CHECK-NEXT: print: v = 5
// CHECK: status: halted
// JSON: "kind":"nondet","site":7,"ctx":"[1]"
// BAD: expected <site>@[

sea.program @p {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %three = sea.const 3 : i32
  sea.br ^h(%z : i32)
^h(%i: i32):
  %c = sea.icmp ult, %i, %three : i32
  sea.cond_br %c, ^b, ^x
^b:
  %v = sea.nondet "v" [7] : i32
  sea.print "v" %v : i32
  %j = sea.add %i, %one : i32
  sea.br ^h(%j : i32)
^x:
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
