// RUN: sea-opt %s --sea-check-inb | FileCheck %s --check-prefix=INSTR
// RUN: sea-vc %s --program=fits --lower --seam --check-inb --ackermannize=off | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --program=past_end --lower --seam --check-inb --ackermannize=off | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --program=symbolic --lower --seam --check-inb --ackermannize=off | FileCheck %s --check-prefix=SYM
// RUN: sea-vc %s --program=folded_count --lower --seam --check-inb --ackermannize=off | FileCheck %s --check-prefix=FOLD

// A sea.box.set of a data memory is one range access for the A-INB job
// (docs/design/BoxSet.md): `n == 0 || deref(p, n)` for a symbolic count,
// one check of the whole run for a constant one; a shadow memory gets none.

// INSTR-LABEL: sea.program @symbolic
// INSTR: %[[D:.*]] = sea.ptr.dereferenceable %{{.*}}, %[[N:.*]] {sea.inb_deref}
// INSTR: sea.icmp eq, %[[N]], %{{.*}} : i64
// INSTR: sea.or
// INSTR: sea.assert
// INSTR-NEXT: sea.box.set
// INSTR-LABEL: sea.program @shadow
// INSTR-NOT: sea.ptr.dereferenceable
// INSTR-LABEL: sea.program @fits

// UNSAT: result: unsat
// A symbolic count (the mgen term in the job) may exceed the object:
// SYM: check-inb.part: 0 {{.*}}result=sat
// SYM: result: sat

!m = !sea.mem<!sea.ptr<64>, i8>
!s = !sea.mem<!sea.ptr<64>, i8, keyed>

sea.program @symbolic {
  %n = sea.nondet "n" [0] : i64
  %m0 = sea.mem.nondet "m" [1] : !m
  %c8 = sea.const 8 : i64
  %a = sea.alloca %c8 align 8 [2] : i64 -> !sea.ptr<64>
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  %t1 = sea.const true
  sea.assert %t1
  sea.halt
}

sea.program @shadow {
  %n = sea.nondet "n" [0] : i64
  %z = sea.const 0 : i8
  %s0 = sea.mem.const %z shadow : !s
  %c8 = sea.const 8 : i64
  %a = sea.alloca %c8 align 8 [2] : i64 -> !sea.ptr<64>
  %s1 = sea.box.set %s0[%a] (%t) = 0 to %n stride 8 {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !s
  %t1 = sea.const true
  sea.assert %t1
  sea.halt
}

// 8 cells of an 8-byte object
sea.program @fits {
  %n = sea.const 8 : i64
  %m0 = sea.mem.nondet "m" [1] : !m
  %c8 = sea.const 8 : i64
  %a = sea.alloca %c8 align 8 [2] : i64 -> !sea.ptr<64>
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  %t1 = sea.const true
  sea.assert %t1
  sea.halt
}

// 9 cells of an 8-byte object: the failing check is the set's
sea.program @past_end {
  %n = sea.const 9 : i64
  %m0 = sea.mem.nondet "m" [1] : !m
  %c8 = sea.const 8 : i64
  %a = sea.alloca %c8 align 8 [2] : i64 -> !sea.ptr<64>
  // SAT: check-inb.part: 0 {{.*}}result=sat {{.*}}fail-at={{.*}}check-inb.mlir:[[@LINE+2]]:9
  // SAT: result: sat
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  %t1 = sea.const true
  sea.assert %t1
  sea.halt
}

// 4 + 5 = 9 cells of an 8-byte object: the job expands the set after sccp
// folded its count, as the lowering does
sea.program @folded_count {
  %c4 = sea.const 4 : i64
  %c5 = sea.const 5 : i64
  %n = sea.add %c4, %c5 : i64
  %m0 = sea.mem.nondet "m" [1] : !m
  %c8 = sea.const 8 : i64
  %a = sea.alloca %c8 align 8 [2] : i64 -> !sea.ptr<64>
  // FOLD: check-inb.part: 0 {{.*}}result=sat
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  %t1 = sea.const true
  sea.assert %t1
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
