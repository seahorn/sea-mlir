// RUN: sea-vc --lower --unroll=2 --replay-original %s 2>&1 | FileCheck %s

// --replay-original of a memhavoc the lowering dropped (a fresh object's):
// the lowered program reads its cells from the chain's sea.mem.nondet,
// which here runs in an earlier loop the memhavoc is outside of, so the
// iteration whose copy it reads is not known from the memhavoc's context.
// The read is unmapped and the replay on the original decides nothing; it
// must not read another iteration's copy and report a mismatch (exit 6).
// CHECK: replay.original: status={{.*}} match=undetermined {{.*}}unmapped=1
// CHECK: [vc.replay-original-undetermined]
// CHECK: result: sat
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @main {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %two = sea.const 2 : i32
  %five = sea.const 5 : i8
  %c1 = sea.const 1 : i64
  sea.br ^c(%z : i32)
^c(%i: i32):
  %m0 = sea.mem.nondet "m" [0] : !m
  %i1 = sea.add %i, %one : i32
  %cc = sea.icmp ult, %i1, %two : i32
  sea.cond_br %cc, ^c(%i1 : i32), ^after
^after:
  sea.br ^d(%z, %m0 : i32, !m)
^d(%k: i32, %mm: !m):
  %p = sea.alloca %c1 align 1 [1] : i64 -> !sea.ptr<64>
  %m2 = sea.memhavoc %mm[%p], %c1 [2] inplace : !m
  %x = sea.load %m2[%p] : !m -> i8
  %ne5 = sea.icmp ne, %x, %five : i8
  %kn = sea.icmp ne, %k, %z : i32
  %ok = sea.or %ne5, %kn : i1
  sea.assert %ok
  %k1 = sea.add %k, %one : i32
  %dc = sea.icmp ult, %k1, %one : i32
  sea.cond_br %dc, ^d(%k1, %m2 : i32, !m), ^end
^end:
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
