// RUN: not sea-opt %s --sea-erase-mem-ssa 2>&1 | FileCheck %s --check-prefix=ERASE
// RUN: sea-opt %s --sea-drop-fresh-memhavoc | FileCheck %s --check-prefix=FRESH
// RUN: sea-opt %s --sea-lower-tracking | FileCheck %s --check-prefix=TRACK
// RUN: sea-opt %s --sea-check-ptr-index | FileCheck %s --check-prefix=PTRIDX
// RUN: sea-opt %s --pass-pipeline='builtin.module(sea.program(sea-print-strengthen))' | FileCheck %s --check-prefix=STRONG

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
// sea-check-ptr-index: a flagged GEP used only as a set's address gets its
// promise asserted before the set.
// PTRIDX-LABEL: sea.program @gep
// PTRIDX: sea.assert
// PTRIDX-NEXT: sea.box.set
// sea-print-strengthen: a memory name resolves to the version after the
// set (the set is an update of the named memory).
// STRONG-LABEL: sea.program @print
// STRONG: %[[M1:.*]] = sea.box.set
// STRONG: sea.print.mem "m" %[[M1]][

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

sea.program @gep {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c96 = sea.const 96 : i64
  %p = sea.malloc %c96 align 8 [1] : i64 -> !sea.ptr<64>
  %i = sea.nondet "i" [2] : i64
  %a = sea.ptr.index %p [%i] strides [24] offset 8 inbounds nuw : !sea.ptr<64>, i64
  %n = sea.const 4 : i64
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  sea.halt
}

sea.program @print {
  %c8 = sea.const 8 : i64
  %m0 = sea.mem.nondet "heap" [1] : !m loc("mem")
  %p = sea.malloc %c8 align 8 [2] : i64 -> !sea.ptr<64> loc("p")
  %n = sea.const 2 : i64
  %m1 = sea.box.set %m0[%p] (%t) = 0 to %n {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  sea.print.mem "m" = "mem"["p"] : i8
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
