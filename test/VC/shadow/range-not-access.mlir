// RUN: sea-vc %s --lower --seam --program=ptr 2>&1 | FileCheck %s --check-prefix=PTR
// RUN: sea-vc %s --lower --seam --ackermannize=off --check-inb --program=ptr 2>&1 | FileCheck %s --check-prefix=JOB
// RUN: rm -rf %t.d && sea-vc %s --lower --seam --ackermannize=off --check-inb --program=ptr --check-inb-dir=%t.d > %t.d.out 2>/dev/null
// RUN: %python %S/../Inputs/rebuild-discharges.py %t.d %t.d.out | FileCheck %s --check-prefix=REBUILD
// RUN: sea-vc %s --lower --seam --program=keyed 2>&1 | FileCheck %s --check-prefix=KEYED
// RUN: sea-vc %s --lower --seam --program=fill 2>&1 | FileCheck %s --check-prefix=FILL
// A range operation of a shadow memory is no program access, as a shadow
// load or store is not (docs/design/ShadowMemories.md): no mirror check of
// a keyed memory, and no A-INB condition unless the VC's address keys of a
// pointer-indexed memory rest on A-SHADOW-ROOM (until pair keys exist):
// then each access, ranges included, states its in-object condition and
// is counted (assume.a-shadow-room, seam.premises), for --check-inb to
// discharge.

// A pointer-indexed shadow memset and a load inside it, not at a
// sea.ptr.base: both rest on A-SHADOW-ROOM, both in bounds here.
// PTR: assume.a-shadow-room: accesses=2
// --check-inb checks both, and its unsat discharges the premise.
// JOB: check-inb.discharges: a-inb a-sep a-null a-nowrap a-shadow-room
// JOB: result: unsat
// The outside rule rebuilds the same line from the job directory.
// REBUILD: discharges-match
// PTR: seam.premises: assumed accesses=2 conditions=
// PTR: result: unsat
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @ptr {
  %c8 = sea.const 8 : i64
  %c4 = sea.const 4 : i64
  %z = sea.const 0 : i8
  %v = sea.const 7 : i8
  %p = sea.alloca %c8 align 1 [0] : i64 -> !sea.ptr<64>
  %S0 = sea.mem.const %z shadow : !m
  %S1 = sea.memset %S0[%p], %v, %c4 inplace : !m
  %i = sea.nondet "i" [1] : i64
  %r = sea.icmp ult, %i, %c4 : i64
  sea.assume %r
  %q = sea.ptr.add %p, %i : !sea.ptr<64>, i64
  %t = sea.load %S1[%q] : !m -> i8
  %ok = sea.icmp eq, %t, %v : i8
  sea.assert %ok
  sea.halt
}

// A keyed shadow memory over integer keys: its memset mirrors no data
// access and is no companion; no warning.
// KEYED-NOT: vc.seam-companion-unmirrored
// KEYED-NOT: assume.a-shadow-room
// KEYED: seam.premises: assumed accesses=0 conditions=0
// KEYED-NOT: vc.seam-companion-unmirrored
// KEYED: result: unsat
!k = !sea.mem<!sea.addr<64>, i16, keyed>
sea.program @keyed {
  %z = sea.const 0 : i16
  %v = sea.const 7 : i8
  %w = sea.const 1799 : i16
  %n = sea.const 4 : i64
  %a = sea.nondet "a" [1] : i64
  %pa = sea.addr.from_int %a : i64 to !sea.addr<64>
  %S0 = sea.mem.const %z shadow : !k
  %S1 = sea.memset %S0[%pa], %v, %n inplace : !k
  %t = sea.load %S1[%pa] : !k -> i16
  %ok = sea.icmp eq, %t, %w : i16
  sea.assert %ok
  sea.halt
}

// A fill of a shadow memory (the mfill term under --seam) is a range
// operation too: counted under A-SHADOW-ROOM with the load.
// FILL: assume.a-shadow-room: accesses=2
// FILL: seam.premises: assumed accesses=2 conditions=
// FILL: result: unsat
sea.program @fill {
  %c8 = sea.const 8 : i64
  %c4 = sea.const 4 : i64
  %z = sea.const 0 : i8
  %p = sea.alloca %c8 align 1 [0] : i64 -> !sea.ptr<64>
  %S0 = sea.mem.const %z shadow : !m
  %S1 = sea.mem.fill %S0[%p], dense<[1, 2, 3, 4]> : tensor<4xi8> inplace : !m
  %i = sea.nondet "i" [1] : i64
  %r = sea.icmp ult, %i, %c4 : i64
  sea.assume %r
  %q = sea.ptr.add %p, %i : !sea.ptr<64>, i64
  %t = sea.load %S1[%q] : !m -> i8
  %ok = sea.icmp ne, %t, %z : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
