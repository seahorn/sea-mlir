// RUN: sea-vc --lower --unroll=4 --replay-original %s | FileCheck %s
// RUN: sea-vc --lower --unroll=4 --replay-original --format=jsonl %s | FileCheck %s --check-prefix=JSON
// RUN: sea-vc --lower --unroll=4 --replay-original %s > %t.txt
// RUN: sea-vc --lower --unroll=4 --replay-original --format=jsonl %s > %t.jsonl
// RUN: %python %sea_src_root/utils/jsonl-check.py --text %t.txt --jsonl %t.jsonl

// The assert fails in iteration 2 of a loop. The lowered, unrolled program
// is loop-free: `replay: assert-ctx:` is the context sea-unroll recorded on
// the copy of the assert (sea.assert_ctx, kept by sea-merge-asserts on its
// branch; docs/design/Unroll.md, "Names"); the replay of the original
// program, which still has its loop, gives the same context from its run
// (docs/design/PureLoops.md, D7).
// CHECK: replay: assert-failed
// CHECK: replay: assert-ctx: [2]
// CHECK: replay.original: status=assert-failed {{.*}}match=yes
// CHECK-NEXT: replay.original: assert-ctx: [2]
// CHECK: result: sat
// JSON: "kind":"replay",{{.*}}"assert_ctx":"[2]"
// JSON: "kind":"replay-original",{{.*}}"assert_ctx":"[2]"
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
  %two = sea.const 2 : i32
  %w = sea.add %i, %v : i32
  %is2 = sea.icmp eq, %w, %two : i32
  %is0 = sea.icmp eq, %v, %z : i32
  %bad = sea.and %is2, %is0 : i1
  %t = sea.const true
  %ok = sea.xor %bad, %t : i1
  sea.assert %ok
  %j = sea.add %i, %one : i32
  sea.br ^h(%j : i32)
^x:
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
