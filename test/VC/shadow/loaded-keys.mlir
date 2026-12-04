// RUN: sea-vc %s --lower --seam --program=written --replay-original 2>&1 | FileCheck %s --check-prefix=WRITTEN
// RUN: sea-vc %s --lower --program=written --replay-original 2>&1 | FileCheck %s --check-prefix=WRITTEN
// RUN: sea-run %s --program=unwritten --missing=zero | FileCheck %s --check-prefix=INTERP
// RUN: sea-vc %s --lower --seam --program=unwritten --replay-original 2>&1 | FileCheck %s --check-prefix=UNWRITTEN
// A characterization of stage 2 behavior (passes before stage 3 too): the
// key of a pointer loaded from memory (docs/design/ShadowMemories.md,
// section 1, premises) takes its object from the fat-pointer companions.
//
// written: the cell holds a + 3; the shadow store through the loaded
// pointer is the cell (a, 3), as in sea-run: sat, and the input program
// replays (match=yes).
// WRITTEN: replay.original: status=assert-failed {{.*}}match=yes
// WRITTEN: result: sat
//
// unwritten: the cell was never written. sea-run (missing cells zero) reads
// null and halts. The VC's loaded pointer has companions 0 (size 0, warned
// fat.ptr-load-unwritten), so its key is its own address at offset 0, any
// address: it may meet a's key. The answer is a sat the input program does
// not confirm (replay undetermined), never an unsat that hides a run: an
// unwritten pointer cell only adds behaviors.
// INTERP: status: halted
// UNWRITTEN: [fat.ptr-load-unwritten]
// UNWRITTEN: replay.original: {{.*}}match=undetermined
// UNWRITTEN: result: sat
!m = !sea.mem<!sea.ptr<64>, i8>

sea.program @written {
  %c8 = sea.const 8 : i64
  %c3 = sea.const 3 : i64
  %z = sea.const 0 : i8
  %one = sea.const 1 : i8
  %a = sea.alloca %c8 align 8 [0] : i64 -> !sea.ptr<64>
  %cell = sea.alloca %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %a3 = sea.ptr.add %a, %c3 : !sea.ptr<64>, i64
  %D0 = sea.mem.const %z : !m
  %D1 = sea.store %D0[%cell], %a3 inplace align 8 : !m, !sea.ptr<64>
  %p = sea.load %D1[%cell] align 8 : !m -> !sea.ptr<64>
  %S0 = sea.mem.const %z shadow : !m
  %S1 = sea.store %S0[%p], %one inplace : !m, i8
  %t = sea.load %S1[%a3] : !m -> i8
  %ok = sea.icmp eq, %t, %z : i8
  sea.assert %ok
  sea.halt
}

sea.program @unwritten {
  %c8 = sea.const 8 : i64
  %z = sea.const 0 : i8
  %one = sea.const 1 : i8
  %a = sea.alloca %c8 align 8 [0] : i64 -> !sea.ptr<64>
  %cell = sea.alloca %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %D = sea.mem.nondet "d" [2] : !m
  %p = sea.load %D[%cell] align 8 : !m -> !sea.ptr<64>
  %S0 = sea.mem.const %z shadow : !m
  %S1 = sea.store %S0[%p], %one inplace : !m, i8
  %t = sea.load %S1[%a] : !m -> i8
  %ok = sea.icmp eq, %t, %z : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
