// --split-asserts-max-time=<s>: a part not started because the time ran
// out has a line, `result=skipped reason=max-time` with the fields of a
// part line before `result=` (no status, no time), and counts in
// `skipped=`; the result is unknown. Part 0 is a factoring query of a
// 122-bit number and stops at --timeout=2, past the 1 s limit, so the two
// parts after it are skipped (as with the rlimit of
// test/VC/limits/solve-timeout-diag.mlir, the query is far out of reach in
// that time).
// RUN: not sea-vc %s --lower --split-asserts --split-asserts-max-time=1 --timeout=2 --split-asserts-log > %t.txt 2>/dev/null
// RUN: FileCheck %s --input-file=%t.txt
// RUN: not sea-vc %s --lower --split-asserts --split-asserts-max-time=1 --timeout=2 --split-asserts-log --format=jsonl > %t.jsonl 2>/dev/null
// RUN: FileCheck %s --check-prefix=JSON --input-file=%t.jsonl
// RUN: %python %sea_src_root/utils/jsonl-check.py --text %t.txt --jsonl %t.jsonl \
// RUN:   --require split-asserts.part:result=skipped,reason=max-time --require split-asserts.parts:skipped=2

// CHECK: split-asserts.part: 0 at=f.c:1:3 name=factor assumed=0 result=unknown status=3
// CHECK: split-asserts.part: 1 at=f.c:2:3 assumed=1 result=skipped reason=max-time{{$}}
// CHECK-NEXT: split-asserts.assumed: 1 f.c:1:3 name=factor part=0{{$}}
// CHECK-NEXT: split-asserts.part: 2 at=f.c:3:3 name=bound assumed=2 result=skipped reason=max-time{{$}}
// CHECK-NEXT: split-asserts.assumed: 2
// CHECK-NEXT: split-asserts.parts: total=3 unsat=0 sat=0 unknown=1 other=0 skipped=2
// CHECK: result: unknown

// JSON: {"kind":"split-asserts.part","part":1,"at":"f.c:2:3","assumed":1,"result":"skipped","reason":"max-time","text":"split-asserts.part: 1 at=f.c:2:3 assumed=1 result=skipped reason=max-time"}
// JSON-NEXT: {"kind":"split-asserts.assumed","part":1,"at":["f.c:1:3"],"at_name":["factor"],"parts":[0],
// JSON-NEXT: {"kind":"split-asserts.part","part":2,"at":"f.c:3:3","at_name":"bound","assumed":2,"result":"skipped","reason":"max-time","text":
// JSON-NEXT: {"kind":"split-asserts.assumed","part":2,
// JSON-NEXT: {"kind":"split-asserts.parts","total":3,"unsat":0,"sat":0,"unknown":1,"other":0,"skipped":2,
sea.program @p {
  %x = sea.nondet "nx" [0] : i128
  %y = sea.nondet "ny" [1] : i128
  %c1 = sea.const 1 : i128
  %lim = sea.const 4611686018427387904 : i128
  %a = sea.icmp ugt, %x, %c1 : i128
  %b = sea.icmp ugt, %y, %c1 : i128
  %c = sea.icmp ult, %x, %lim : i128
  %d = sea.icmp ult, %y, %lim : i128
  sea.assume %a
  sea.assume %b
  sea.assume %c
  sea.assume %d
  %p = sea.mul %x, %y : i128
  %n = sea.const 5316911983139663422034469018046464031 : i128
  %ok = sea.icmp ne, %p, %n : i128
  sea.assert %ok loc("factor"("f.c":1:3))
  %c100 = sea.const 100 : i128
  %e = sea.icmp ne, %x, %c100 : i128
  sea.assert %e loc("f.c":2:3)
  %g = sea.icmp ne, %y, %c100 : i128
  sea.assert %g loc("bound"("f.c":3:3))
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
