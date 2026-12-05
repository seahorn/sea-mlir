// RUN: not sea-opt %s --sea-erase-mem-ssa 2>&1 | FileCheck %s --check-prefix=ERASE
// RUN: sea-opt %s --sea-drop-fresh-memhavoc | FileCheck %s --check-prefix=FRESH
// RUN: sea-opt %s --sea-lower-tracking | FileCheck %s --check-prefix=TRACK

// The passes that walk memory updates and see a kept sea.box.set
// (docs/design/BoxSet.md, the audit): sea-erase-mem-ssa refuses it (no
// seaimp form yet); for sea-drop-fresh-memhavoc it writes its object (the
// memhavoc after it stays); sea-lower-tracking marks the object iff the
// count is not 0. A memhavoc of a fresh object after a set of another
// object is dropped (the set writes only its own object, under A-SEP).

// ERASE: sea.box.set: has no seaimp form yet
// FRESH-LABEL: sea.program @p
// FRESH: sea.box.set
// FRESH: sea.memhavoc
// FRESH-LABEL: sea.program @other
// FRESH: sea.box.set
// FRESH-NOT: sea.memhavoc
// TRACK: %[[NZ:.*]] = sea.icmp ne, %{{.*}}, %{{.*}} : i64
// TRACK: sea.select %[[NZ]]
// TRACK: sea.box.set
// TRACK-NOT: tracked

!m = !sea.mem<!sea.ptr<64>, i8>

sea.program @p {
  %n = sea.nondet "n" [0] : i64
  %m0 = sea.mem.nondet "m" [1] : !m
  %c8 = sea.const 8 : i64
  %a = sea.alloca %c8 align 8 [2] : i64 -> !sea.ptr<64>
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace tracked : !m
  %m2 = sea.memhavoc %m1[%a], %c8 [3] inplace : !m
  %mod = sea.mem.is_modified %m2[%a] : !m
  sea.assert %mod
  sea.halt
}

sea.program @other {
  %n = sea.nondet "n" [0] : i64
  %m0 = sea.mem.nondet "m" [1] : !m
  %c8 = sea.const 8 : i64
  %a = sea.alloca %c8 align 8 [2] : i64 -> !sea.ptr<64>
  %b = sea.alloca %c8 align 8 [4] : i64 -> !sea.ptr<64>
  %m1 = sea.box.set %m0[%b] (%t) = 0 to %n {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  %m2 = sea.memhavoc %m1[%a], %c8 [3] inplace : !m
  %x = sea.load %m2[%b] : !m -> i8
  %z = sea.const 0 : i8
  %ok = sea.icmp eq, %x, %z : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
