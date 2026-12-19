// --mem-limit: Yices's out-of-memory callback ends the run as the memory
// limit (`mem-limit-solver: yices`, exit 3) instead of Yices's own "Out of
// memory" and exit 16. Planted: a Yices allocation of 32 MiB after the
// address space is used up, before encode op 1.
// ASan reserves terabytes of address space: no RLIMIT_AS under it.
// UNSUPPORTED: asan
// REQUIRES: yices, rlimit-as

// RUN: not sea-vc %s --lower --mem-limit=64 --mem-limit-plant=1 --mem-limit-plant-yices 2>%t.err | FileCheck %s
// RUN: FileCheck %s --check-prefix=ERR < %t.err
// RUN: sh -c 'sea-vc "$0" --lower --mem-limit=64 --mem-limit-plant=1 --mem-limit-plant-yices >/dev/null 2>&1; test $? -eq 3' %s
// CHECK: result: unknown
// CHECK-NEXT: mem-limit: hit
// CHECK-NEXT: mem-limit-phase: encode run=1{{$}}
// CHECK: mem-limit-solver: yices{{$}}
// ERR-NOT: Out of memory
// ERR: Error: memory limit (--mem-limit) hit [vc.mem-limit]
// ERR-NOT: Out of memory

// A fault inside the report (there: a stack that cannot grow) enters it
// again through the fault handler: every line once, the status stays 3.
// RUN: sh -c 'sea-vc "$0" --lower --mem-limit=64 --mem-limit-plant=1 --mem-limit-plant-yices --mem-limit-plant-hit-fault 2>&1; echo "status=$?"' %s | FileCheck %s --check-prefix=AGAIN
// AGAIN: result: unknown
// AGAIN-NEXT: mem-limit: hit
// AGAIN-NEXT: mem-limit-phase: encode run=1{{$}}
// AGAIN-NEXT: mem-limit-op: sea.const ops=1
// AGAIN-NEXT: mem-limit-fault: SIGSEGV{{$}}
// AGAIN-NEXT: mem-limit-solver: yices{{$}}
// AGAIN-NEXT: Error: memory limit (--mem-limit) hit [vc.mem-limit]
// AGAIN-NEXT: status=3{{$}}
// The plant needs --mem-limit-plant-yices (the report outside the handler).
// RUN: not sea-vc %s --lower --mem-limit=64 --mem-limit-plant=1 --mem-limit-plant-fault --mem-limit-plant-hit-fault 2>&1 | FileCheck %s --check-prefix=NEED
// NEED: --mem-limit-plant-hit-fault needs --mem-limit and --mem-limit-plant-yices

// jsonl: the record of the line.
// RUN: not sea-vc %s --lower --mem-limit=64 --mem-limit-plant=1 --mem-limit-plant-yices --format=jsonl | FileCheck %s --check-prefix=JSONL
// JSONL: {"kind":"stat","key":"mem-limit-solver","value":"yices","text":"mem-limit-solver: yices"}

// A --check-inb part (Yices by default) that hits it is an unknown part.
// RUN: not sea-vc %s --check-inb --lower --seam --ackermannize=off --mem-limit=64 --mem-limit-plant=1 --mem-limit-plant-yices | FileCheck %s --check-prefix=PART
// PART: check-inb.part: 0 {{.*}} result=unknown status=3
// PART: check-inb.part-diags: vc.mem-limit=1

!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @p {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c16 = sea.const 16 : i64
  %a = sea.malloc %c16 align 8 [1] : i64 -> !sea.ptr<64>
  %i = sea.nondet "i" [2] : i64
  %p = sea.ptr.add %a, %i : !sea.ptr<64>, i64
  %x = sea.load %m0[%p] : !m -> i8
  %z = sea.const 0 : i8
  %e = sea.icmp eq, %x, %z : i8
  sea.assert %e
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
