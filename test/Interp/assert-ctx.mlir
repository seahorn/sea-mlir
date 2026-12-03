// RUN: sea-run --program=cfg '--input=7=5,7@[2]=0' %s | FileCheck %s --check-prefix=CFG
// RUN: sea-run --program=nested '--input=7=5,7@[1,0]=0' %s | FileCheck %s --check-prefix=NESTED
// RUN: sea-run --program=outside --input=7=0 %s | FileCheck %s --check-prefix=OUT
// RUN: sea-run --program=cfg '--input=7=5,7@[2]=0' %s > %t.txt
// RUN: sea-run --program=cfg '--input=7=5,7@[2]=0' --format=jsonl %s > %t.jsonl
// RUN: %python %sea_src_root/utils/jsonl-check.py --text %t.txt --jsonl %t.jsonl
// RUN: sea-run --program=nested '--input=7=5,7@[1,0]=0' %s > %t.txt
// RUN: sea-run --program=nested '--input=7=5,7@[1,0]=0' --format=jsonl %s > %t.jsonl
// RUN: %python %sea_src_root/utils/jsonl-check.py --text %t.txt --jsonl %t.jsonl
// RUN: sea-run --program=cfg '--input=7=5,7@[2]=0' --format=jsonl %s | FileCheck %s --check-prefix=JSON

// `assert-ctx:` names the iteration context of the failing assert, outermost
// loop first (docs/design/PureLoops.md, D7): a CFG loop (the interpreter's
// loop forest) and nested sea.loop. Outside loops there is no line.

// A CFG loop whose assert fails in iteration 2.
// CFG: status: assert-failed
// CFG: assert-op:
// CFG-NEXT: assert-ctx: [2]
// JSON: "kind":"status","status":"assert-failed"{{.*}}"assert_ctx":"[2]"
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

// Nested sea.loop: fails at the inner iteration 0 of the outer iteration 1.
// NESTED: status: assert-failed
// NESTED: assert-op:
// NESTED-NEXT: assert-ctx: [1,0]
sea.program @nested {
  %z = sea.const 0 : i32
  sea.loop iter(%z : i32) exits [^done] {
  ^h(%i: i32):
    %two = sea.const 2 : i32
    %lt = sea.icmp ult, %i, %two : i32
    sea.cond_br %lt, ^b, ^o
  ^b:
    %z2 = sea.const 0 : i32
    sea.loop iter(%z2 : i32) exits [^inner_done] {
    ^h2(%j: i32):
      %two2 = sea.const 2 : i32
      %l2 = sea.icmp ult, %j, %two2 : i32
      sea.cond_br %l2, ^b2, ^o2
    ^b2:
      %v = sea.nondet "v" [7] : i32
      %zero = sea.const 0 : i32
      %ok = sea.icmp ne, %v, %zero : i32
      sea.assert %ok
      %one = sea.const 1 : i32
      %j1 = sea.add %j, %one : i32
      sea.loop.next %j1 : i32
    ^o2:
      sea.loop.exit 0
    }
  ^inner_done:
    %one = sea.const 1 : i32
    %i1 = sea.add %i, %one : i32
    sea.loop.next %i1 : i32
  ^o:
    sea.loop.exit 0
  }
^done:
  sea.halt
}

// An assert outside any loop: no assert-ctx line.
// OUT: status: assert-failed
// OUT: assert-op:
// OUT-NOT: assert-ctx:
sea.program @outside {
  %v = sea.nondet "v" [7] : i32
  %z = sea.const 0 : i32
  %ok = sea.icmp ne, %v, %z : i32
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
