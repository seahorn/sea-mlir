// RUN: not sea-run %s --program=nd_0_2 --missing=zero 2>&1 | FileCheck %s --check-prefix=OVL
// RUN: not sea-run %s --program=nd_2_0 --missing=zero 2>&1 | FileCheck %s --check-prefix=OVL
// RUN: not sea-run %s --program=fill_0_2 --missing=zero 2>&1 | FileCheck %s --check-prefix=OVL
// RUN: not sea-run %s --program=fill_2_0 --missing=zero 2>&1 | FileCheck %s --check-prefix=OVL
// RUN: not sea-run %s --program=fill_read_store --missing=zero 2>&1 | FileCheck %s --check-prefix=OVL
// RUN: not sea-run %s --program=fill_store_read --missing=zero 2>&1 | FileCheck %s --check-prefix=OVL
// RUN: not sea-run %s --program=havoc_read --missing=zero 2>&1 | FileCheck %s --check-prefix=OVL
// RUN: not sea-run %s --program=read_havoc --missing=zero 2>&1 | FileCheck %s --check-prefix=OVL
// RUN: not sea-run %s --program=havoc_edge_read --missing=zero 2>&1 | FileCheck %s --check-prefix=OVL
// RUN: not sea-run %s --program=read_havoc_edge --missing=zero 2>&1 | FileCheck %s --check-prefix=OVL
// RUN: sea-run %s --program=havoc_match_read --missing=zero | FileCheck %s --check-prefix=OK
// RUN: sea-run %s --program=read_havoc_match --missing=zero | FileCheck %s --check-prefix=OK
// RUN: sea-run %s --program=aligned_a --missing=zero | FileCheck %s --check-prefix=OK
// RUN: sea-run %s --program=aligned_b --missing=zero | FileCheck %s --check-prefix=OK
// RUN: sea-vc %s --program=fill_read_store --lower 2>&1 | FileCheck %s --check-prefix=VCU
// The overlap check of the unaligned word layout does not depend on the
// order of accesses (`!sea.mem` layouts,
// include/sea/Dialect/Sea/SeaTypes.td / docs/reference/dialect.md): every
// cell an access touched counts, whatever gave its value (an input, a
// store, the fill of sea.mem.const, a memhavoc). Each pair of programs runs
// the same two accesses in both orders and gets the same result. The
// aligned layout's cells cannot overlap: its programs run. sea-vc warns
// `vc.unaligned-layout` for a sea.mem.const root too.

!u = !sea.mem<!sea.addr<64>, i32, unaligned>
!w = !sea.mem<!sea.addr<64>, i32, aligned>

// OVL: unaligned word layout: the access at {{[0-9]+}} overlaps the 4-byte cell at {{[0-9]+}} (accesses do not match)
// OK: status: halted
// VCU: [vc.unaligned-layout]

sea.program @nd_0_2 {
  %m0 = sea.mem.nondet "m" [0] : !u
  %c0 = sea.const 0 : i64
  %c2 = sea.const 2 : i64
  %a0 = sea.addr.from_int %c0 : i64 to !sea.addr<64>
  %a2 = sea.addr.from_int %c2 : i64 to !sea.addr<64>
  %x = sea.load %m0[%a0] : !u -> i32
  %y = sea.load %m0[%a2] : !u -> i32
  sea.halt
}

sea.program @nd_2_0 {
  %m0 = sea.mem.nondet "m" [0] : !u
  %c0 = sea.const 0 : i64
  %c2 = sea.const 2 : i64
  %a0 = sea.addr.from_int %c0 : i64 to !sea.addr<64>
  %a2 = sea.addr.from_int %c2 : i64 to !sea.addr<64>
  %y = sea.load %m0[%a2] : !u -> i32
  %x = sea.load %m0[%a0] : !u -> i32
  sea.halt
}

sea.program @fill_0_2 {
  %v = sea.const 0x11223344 : i32
  %m0 = sea.mem.const %v : !u
  %c0 = sea.const 0 : i64
  %c2 = sea.const 2 : i64
  %a0 = sea.addr.from_int %c0 : i64 to !sea.addr<64>
  %a2 = sea.addr.from_int %c2 : i64 to !sea.addr<64>
  %x = sea.load %m0[%a0] : !u -> i32
  %y = sea.load %m0[%a2] : !u -> i32
  sea.halt
}

sea.program @fill_2_0 {
  %v = sea.const 0x11223344 : i32
  %m0 = sea.mem.const %v : !u
  %c0 = sea.const 0 : i64
  %c2 = sea.const 2 : i64
  %a0 = sea.addr.from_int %c0 : i64 to !sea.addr<64>
  %a2 = sea.addr.from_int %c2 : i64 to !sea.addr<64>
  %y = sea.load %m0[%a2] : !u -> i32
  %x = sea.load %m0[%a0] : !u -> i32
  sea.halt
}

sea.program @fill_read_store {
  %v = sea.const 0x11223344 : i32
  %m0 = sea.mem.const %v : !u
  %c0 = sea.const 0 : i64
  %c2 = sea.const 2 : i64
  %a0 = sea.addr.from_int %c0 : i64 to !sea.addr<64>
  %a2 = sea.addr.from_int %c2 : i64 to !sea.addr<64>
  %x = sea.load %m0[%a0] : !u -> i32
  %w2 = sea.const 0x55 : i32
  %m1 = sea.store %m0[%a2], %w2 inplace : !u, i32
  sea.halt
}

sea.program @fill_store_read {
  %v = sea.const 0x11223344 : i32
  %m0 = sea.mem.const %v : !u
  %c0 = sea.const 0 : i64
  %c2 = sea.const 2 : i64
  %a0 = sea.addr.from_int %c0 : i64 to !sea.addr<64>
  %a2 = sea.addr.from_int %c2 : i64 to !sea.addr<64>
  %w2 = sea.const 0x55 : i32
  %m1 = sea.store %m0[%a2], %w2 inplace : !u, i32
  %x = sea.load %m1[%a0] : !u -> i32
  sea.halt
}

sea.program @havoc_read {
  %m0 = sea.mem.nondet "m" [0] : !u
  %c0 = sea.const 0 : i64
  %c1 = sea.const 1 : i64
  %c4 = sea.const 4 : i64
  %a0 = sea.addr.from_int %c0 : i64 to !sea.addr<64>
  %a1 = sea.addr.from_int %c1 : i64 to !sea.addr<64>
  %a4 = sea.addr.from_int %c4 : i64 to !sea.addr<64>
  %m1 = sea.memhavoc %m0[%a1], %c4 [1] inplace : !u
  %x = sea.load %m1[%a0] : !u -> i32
  sea.halt
}

sea.program @read_havoc {
  %m0 = sea.mem.nondet "m" [0] : !u
  %c0 = sea.const 0 : i64
  %c1 = sea.const 1 : i64
  %c4 = sea.const 4 : i64
  %a0 = sea.addr.from_int %c0 : i64 to !sea.addr<64>
  %a1 = sea.addr.from_int %c1 : i64 to !sea.addr<64>
  %a4 = sea.addr.from_int %c4 : i64 to !sea.addr<64>
  %x = sea.load %m0[%a0] : !u -> i32
  %m1 = sea.memhavoc %m0[%a1], %c4 [1] inplace : !u
  sea.halt
}

sea.program @havoc_edge_read {
  %m0 = sea.mem.nondet "m" [0] : !u
  %c0 = sea.const 0 : i64
  %c6 = sea.const 6 : i64
  %c8 = sea.const 8 : i64
  %a0 = sea.addr.from_int %c0 : i64 to !sea.addr<64>
  %a6 = sea.addr.from_int %c6 : i64 to !sea.addr<64>
  %a8 = sea.addr.from_int %c8 : i64 to !sea.addr<64>
  %m1 = sea.memhavoc %m0[%a0], %c8 [1] inplace : !u
  %x = sea.load %m1[%a6] : !u -> i32
  sea.halt
}

sea.program @read_havoc_edge {
  %m0 = sea.mem.nondet "m" [0] : !u
  %c0 = sea.const 0 : i64
  %c6 = sea.const 6 : i64
  %c8 = sea.const 8 : i64
  %a0 = sea.addr.from_int %c0 : i64 to !sea.addr<64>
  %a6 = sea.addr.from_int %c6 : i64 to !sea.addr<64>
  %a8 = sea.addr.from_int %c8 : i64 to !sea.addr<64>
  %x = sea.load %m0[%a6] : !u -> i32
  %m1 = sea.memhavoc %m0[%a0], %c8 [1] inplace : !u
  sea.halt
}

sea.program @havoc_match_read {
  %m0 = sea.mem.nondet "m" [0] : !u
  %c0 = sea.const 0 : i64
  %c4 = sea.const 4 : i64
  %c8 = sea.const 8 : i64
  %a0 = sea.addr.from_int %c0 : i64 to !sea.addr<64>
  %a4 = sea.addr.from_int %c4 : i64 to !sea.addr<64>
  %a8 = sea.addr.from_int %c8 : i64 to !sea.addr<64>
  %m1 = sea.memhavoc %m0[%a0], %c8 [1] inplace : !u
  %x = sea.load %m1[%a4] : !u -> i32
  sea.halt
}

sea.program @read_havoc_match {
  %m0 = sea.mem.nondet "m" [0] : !u
  %c0 = sea.const 0 : i64
  %c4 = sea.const 4 : i64
  %c8 = sea.const 8 : i64
  %a0 = sea.addr.from_int %c0 : i64 to !sea.addr<64>
  %a4 = sea.addr.from_int %c4 : i64 to !sea.addr<64>
  %a8 = sea.addr.from_int %c8 : i64 to !sea.addr<64>
  %x = sea.load %m0[%a4] : !u -> i32
  %m1 = sea.memhavoc %m0[%a0], %c8 [1] inplace : !u
  sea.halt
}

sea.program @aligned_a {
  %v = sea.const 0x11223344 : i32
  %m0 = sea.mem.const %v : !w
  %c0 = sea.const 0 : i64
  %c4 = sea.const 4 : i64
  %c8 = sea.const 8 : i64
  %a0 = sea.addr.from_int %c0 : i64 to !sea.addr<64>
  %a4 = sea.addr.from_int %c4 : i64 to !sea.addr<64>
  %a8 = sea.addr.from_int %c8 : i64 to !sea.addr<64>
  %x = sea.load %m0[%a0] : !w -> i32
  %w4 = sea.const 0x55 : i32
  %m1 = sea.store %m0[%a4], %w4 inplace : !w, i32
  %m2 = sea.memhavoc %m1[%a0], %c8 [1] inplace : !w
  %y = sea.load %m2[%a4] : !w -> i32
  sea.halt
}

sea.program @aligned_b {
  %v = sea.const 0x11223344 : i32
  %m0 = sea.mem.const %v : !w
  %c0 = sea.const 0 : i64
  %c4 = sea.const 4 : i64
  %c8 = sea.const 8 : i64
  %a0 = sea.addr.from_int %c0 : i64 to !sea.addr<64>
  %a4 = sea.addr.from_int %c4 : i64 to !sea.addr<64>
  %a8 = sea.addr.from_int %c8 : i64 to !sea.addr<64>
  %m1 = sea.memhavoc %m0[%a0], %c8 [1] inplace : !w
  %y = sea.load %m1[%a4] : !w -> i32
  %w4 = sea.const 0x55 : i32
  %m2 = sea.store %m1[%a4], %w4 inplace : !w, i32
  %x = sea.load %m2[%a0] : !w -> i32
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
