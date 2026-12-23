// --mem-limit: a malloc that returns null where its caller does not check
// (MLIR's Operation::create and OperandStorage::resize) faults on the
// write through it. A SIGSEGV while the address space is used up (or near
// it, for a write near null) is the memory limit: `result: unknown`, `mem-limit: hit`, the phase, exit 3, no
// crash report. Any other SIGSEGV keeps LLVM's crash report.
// ASan reserves terabytes of address space: no RLIMIT_AS under it.
// UNSUPPORTED: asan
// REQUIRES: rlimit-as

// --check-inb splits the program in its own process (one copy of it per
// check): a hit there names the job's phase. Planted as the phase starts:
// the address space used up, then a write through null.
// RUN: not sea-vc %s --check-inb --lower --seam --ackermannize=off --mem-limit=64 --mem-limit-plant-phase=check-inb --mem-limit-plant-fault 2>%t.err | FileCheck %s --check-prefix=JOB
// RUN: FileCheck %s --check-prefix=ERR < %t.err
// RUN: sh -c 'sea-vc "$0" --check-inb --lower --seam --ackermannize=off --mem-limit=64 --mem-limit-plant-phase=check-inb --mem-limit-plant-fault >/dev/null 2>&1; test $? -eq 3' %s
// JOB-NOT: check-inb.part
// JOB: result: unknown
// JOB-NEXT: mem-limit: hit
// JOB-NEXT: mem-limit-phase: check-inb{{$}}
// JOB-NEXT: mem-limit-fault: SIGSEGV{{$}}
// ERR-NOT: PLEASE submit
// ERR-NOT: Stack dump
// ERR: Error: memory limit (--mem-limit) hit [vc.mem-limit]
// ERR-NOT: PLEASE submit
// ERR-NOT: Stack dump

// A failed allocation larger than 1 MiB can leave more than 1 MiB: a
// write near null (here at 4 KiB) with less than max(64 MiB, 5% of the
// limit) left is the memory limit too (8 MiB left of 64 GiB); with more
// left (8 GiB) it is a crash.
// RUN: not sea-vc %s --check-inb --lower --seam --ackermannize=off --mem-limit=64 --mem-limit-plant-phase=check-inb --mem-limit-plant-fault --mem-limit-plant-fault-left=8 2>&1 | FileCheck %s --check-prefix=NEAR
// NEAR-NOT: Stack dump
// NEAR: mem-limit: hit
// NEAR-NEXT: mem-limit-phase: check-inb{{$}}
// NEAR-NEXT: mem-limit-fault: SIGSEGV{{$}}
// NEAR-NOT: Stack dump
// RUN: not --crash sea-vc %s --check-inb --lower --seam --ackermannize=off --mem-limit=64 --mem-limit-plant-phase=check-inb --mem-limit-plant-fault --mem-limit-plant-fault-left=8192 2>&1 | FileCheck %s --check-prefix=CRASH

// The job is a vc.phase: its start and end.
// RUN: sea-vc %s --check-inb --lower --seam --ackermannize=off --progress 2>&1 >/dev/null | FileCheck %s --check-prefix=PHASE
// PHASE: log: vc.phase start phase=check-inb{{$}}
// PHASE: log: vc.phase end phase=check-inb time=

// The same in encode, and as jsonl records.
// RUN: not sea-vc %s --lower --mem-limit=64 --mem-limit-plant=2 --mem-limit-plant-fault 2>&1 | FileCheck %s --check-prefix=ENC
// ENC-NOT: Stack dump
// ENC: mem-limit-phase: encode run=1{{$}}
// ENC: mem-limit-fault: SIGSEGV{{$}}
// ENC-NOT: Stack dump
// RUN: not sea-vc %s --lower --mem-limit=64 --mem-limit-plant=2 --mem-limit-plant-fault --format=jsonl 2>&1 | FileCheck %s --check-prefix=JSONL
// JSONL: {"kind":"stat","key":"mem-limit","value":"hit","text":"mem-limit: hit"}
// JSONL: {"kind":"stat","key":"mem-limit-fault","value":"SIGSEGV","text":"mem-limit-fault: SIGSEGV"}

// --smt2 and --terms: stdout is the query, so the lines go to stderr; under
// jsonl they are records on stdout. --vcgen-only: on stdout, as its other lines.
// RUN: not sea-vc %s --lower --smt2 --brunch-stats --mem-limit=64 --mem-limit-plant=2 --mem-limit-plant-fault >%t.out 2>%t.err
// RUN: count 0 < %t.out
// RUN: FileCheck %s --check-prefix=QUERY < %t.err
// RUN: not sea-vc %s --lower --terms --brunch-stats --mem-limit=64 --mem-limit-plant=2 --mem-limit-plant-fault >%t.out 2>%t.err
// RUN: count 0 < %t.out
// RUN: FileCheck %s --check-prefix=QUERY < %t.err
// QUERY: {{^}}result: unknown
// QUERY-NEXT: BRUNCH_STAT result unknown
// QUERY-NEXT: mem-limit: hit
// QUERY-NEXT: mem-limit-phase: encode run=1
// QUERY-NEXT: mem-limit-op: {{.*}} ops=2
// QUERY-NEXT: mem-limit-fault: SIGSEGV
// QUERY-NEXT: Error: memory limit (--mem-limit) hit [vc.mem-limit]
// RUN: not sea-vc %s --lower --smt2 --mem-limit=64 --mem-limit-plant=2 --mem-limit-plant-fault --format=jsonl 2>/dev/null | FileCheck %s --check-prefix=JSONL
// RUN: not sea-vc %s --lower --vcgen-only --mem-limit=64 --mem-limit-plant=2 2>/dev/null | FileCheck %s --check-prefix=VCGEN
// VCGEN: {{^}}result: unknown
// VCGEN-NEXT: mem-limit: hit

// A write through null with address space left is a crash, under
// --mem-limit too: LLVM's report, no mem-limit lines.
// RUN: not --crash sea-vc %s --check-inb --lower --seam --ackermannize=off --mem-limit=64 --mem-limit-plant-phase=check-inb --mem-limit-plant-crash 2>&1 | FileCheck %s --check-prefix=CRASH
// CRASH-NOT: {{^}}mem-limit
// CRASH: Stack dump:
// CRASH-NOT: {{^}}mem-limit

// The plant needs --mem-limit.
// RUN: not sea-vc %s --mem-limit-plant-phase=check-inb 2>&1 | FileCheck %s --check-prefix=NEED
// NEED: --mem-limit-plant-phase needs --mem-limit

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
