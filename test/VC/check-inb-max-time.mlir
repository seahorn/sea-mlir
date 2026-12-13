// --check-inb-max-time=<s>: a part not started because the time ran out
// has a line, `result=skipped reason=max-time` with the fields of a part
// line before `result=` (no status, no time), and counts in `skipped=`;
// the result is unknown. The first load's offset is 100 (out of the
// 16-byte object) only for a factor pair of a 122-bit number: part 0 is a
// factoring query and stops at --timeout=2, past the 1 s limit, so the two
// parts after it are skipped (as with the rlimit of
// test/VC/limits/solve-timeout-diag.mlir, the query is far out of reach in
// that time).
// RUN: not sea-vc %s --check-inb --lower --seam --ackermannize=off --check-inb-max-time=1 --timeout=2 > %t.txt 2>/dev/null
// RUN: FileCheck %s --input-file=%t.txt
// RUN: not sea-vc %s --check-inb --lower --seam --ackermannize=off --check-inb-max-time=1 --timeout=2 --format=jsonl > %t.jsonl 2>/dev/null
// RUN: FileCheck %s --check-prefix=JSON --input-file=%t.jsonl
// RUN: %python %sea_src_root/utils/jsonl-check.py --text %t.txt --jsonl %t.jsonl \
// RUN:   --require check-inb.part:result=skipped,reason=max-time --require check-inb.parts:skipped=2

// CHECK: check-inb.part: 0 id=0 at=g.c:1:3 result=unknown status=3
// CHECK-NEXT: check-inb.part: 1 id=1 at=g.c:2:3 result=skipped reason=max-time{{$}}
// CHECK-NEXT: check-inb.part: 2 id=2 at=g.c:3:3 result=skipped reason=max-time{{$}}
// CHECK-NEXT: check-inb.parts: total=3 unsat=0 sat=0 unknown=1 other=0 skipped=2
// CHECK: result: unknown

// JSON: {"kind":"check-inb.part","part":1,"id":1,"at":"g.c:2:3","result":"skipped","reason":"max-time","text":"check-inb.part: 1 id=1 at=g.c:2:3 result=skipped reason=max-time"}
// JSON-NEXT: {"kind":"check-inb.part","part":2,"id":2,"at":"g.c:3:3","result":"skipped","reason":"max-time","text":
// JSON-NEXT: {"kind":"check-inb.parts","total":3,"unsat":0,"sat":0,"unknown":1,"other":0,"skipped":2,
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @mt {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c16 = sea.const 16 : i64
  %a = sea.malloc %c16 align 8 [1] : i64 -> !sea.ptr<64>
  %x = sea.nondet "nx" [2] : i128
  %y = sea.nondet "ny" [3] : i128
  %c1 = sea.const 1 : i128
  %lim = sea.const 4611686018427387904 : i128
  %ga = sea.icmp ugt, %x, %c1 : i128
  %gb = sea.icmp ugt, %y, %c1 : i128
  %gc = sea.icmp ult, %x, %lim : i128
  %gd = sea.icmp ult, %y, %lim : i128
  sea.assume %ga
  sea.assume %gb
  sea.assume %gc
  sea.assume %gd
  %p = sea.mul %x, %y : i128
  %n = sea.const 5316911983139663422034469018046464031 : i128
  %hit = sea.icmp eq, %p, %n : i128
  %c0 = sea.const 0 : i64
  %c100 = sea.const 100 : i64
  %off = sea.select %hit, %c100, %c0 : i64
  %q = sea.ptr.add %a, %off : !sea.ptr<64>, i64
  %x8 = sea.load %m0[%q] : !m -> i8 loc("g.c":1:3)
  %i = sea.nondet "i" [4] : i64
  %q2 = sea.ptr.add %a, %i : !sea.ptr<64>, i64
  %y8 = sea.load %m0[%q2] : !m -> i8 loc("g.c":2:3)
  %i2 = sea.nondet "j" [5] : i64
  %q3 = sea.ptr.add %a, %i2 : !sea.ptr<64>, i64
  %z8 = sea.load %m0[%q3] : !m -> i8 loc("g.c":3:3)
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
