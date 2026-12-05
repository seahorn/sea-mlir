// RUN: not sea-run %s --program=base_offset --input=1=4 2>&1 | FileCheck %s --check-prefix=BASE
// RUN: sea-run %s --program=base_offset --input=1=0 | FileCheck %s --check-prefix=OK
// RUN: not sea-run %s --program=base_const 2>&1 | FileCheck %s --check-prefix=STATIC
// RUN: not sea-opt %s --sea-verify-shadow 2>&1 | FileCheck %s --check-prefix=STATIC
// RUN: not sea-run %s --program=step_store 2>&1 | FileCheck %s --check-prefix=STEP
// RUN: not sea-run %s --program=step_havoc 2>&1 | FileCheck %s --check-prefix=STEP
// RUN: not sea-run %s --program=step_placed 2>&1 | FileCheck %s --check-prefix=STEP
// RUN: sea-run %s --program=step_last | FileCheck %s --check-prefix=OK
// The refusals of sea.shadow.key's preconditions in sea-run
// (docs/design/ShadowMemories.md, 3.1): a base that is not the start of
// its object, and a step through a key's cells that carries out of its
// w + 1 offset bits into the base.
!k = !sea.key<8>
!m = !sea.mem<!sea.key<8>, i8>

// A base past the start of its object (at run time: offset 4).
// BASE: message: sea.shadow.key: the base is not the start of an object (offset 4 in stack.0)
// OK: status: halted
sea.program @base_offset {
  %c8 = sea.const 8 : i8
  %o = sea.const 0 : i9
  %p = sea.alloca %c8 align 1 [0] : i8 -> !sea.ptr<8>
  %n = sea.nondet "n" [1] : i8
  %q = sea.ptr.add %p, %n : !sea.ptr<8>, i8
  %k = sea.shadow.key %q, %o : !sea.ptr<8>, i9 -> !k
  sea.halt
}

// Visibly past the start: refused before the run.
// STATIC: [shadow.key-base]
sea.program @base_const {
  %c8 = sea.const 8 : i8
  %c4 = sea.const 4 : i8
  %o = sea.const 0 : i9
  %p = sea.alloca %c8 align 1 [0] : i8 -> !sea.ptr<8>
  %q = sea.ptr.add %p, %c4 : !sea.ptr<8>, i8
  %k = sea.shadow.key %q, %o : !sea.ptr<8>, i9 -> !k
  sea.halt
}

// A two-cell store at offset 511, the largest 9-bit offset: its second
// cell would be at offset 512, a carry into the base.
// STEP: message: shadow key step: offset 511 + 1 carries out of the key's 9 offset bits into its base
sea.program @step_store {
  %c8 = sea.const 8 : i8
  %o = sea.const 511 : i9
  %z = sea.const 0 : i8
  %v = sea.const 0x0101 : i16
  %p = sea.alloca %c8 align 1 [0] : i8 -> !sea.ptr<8>
  %k = sea.shadow.key %p, %o : !sea.ptr<8>, i9 -> !k
  %S0 = sea.mem.const %z shadow : !m
  %S1 = sea.store %S0[%k], %v inplace : !m, i16
  sea.halt
}

// A memhavoc of two cells from offset 511: refused at its last cell.
sea.program @step_havoc {
  %c8 = sea.const 8 : i8
  %o = sea.const 511 : i9
  %z = sea.const 0 : i8
  %c2 = sea.const 2 : i17
  %p = sea.alloca %c8 align 1 [0] : i8 -> !sea.ptr<8>
  %k = sea.shadow.key %p, %o : !sea.ptr<8>, i9 -> !k
  %S0 = sea.mem.const %z shadow : !m
  %S1 = sea.memhavoc %S0[%k], %c2 [2] inplace : !m
  sea.halt
}

// Placed: the key concat(4, 511) steps the same way.
sea.program @step_placed {
  %c4 = sea.const 4 : i8
  %o = sea.const 511 : i9
  %z = sea.const 0 : i8
  %c2 = sea.const 2 : i17
  %b = sea.const 1 : i8
  %a = sea.addr.from_int %c4 : i8 to !sea.addr<8>
  %k = sea.shadow.key %a, %o : !sea.addr<8>, i9 -> !k
  %S0 = sea.mem.const %z shadow : !m
  %S1 = sea.memset %S0[%k], %b, %c2 inplace : !m
  sea.halt
}

// The last cells of the offset range: offsets 510 and 511, no carry.
sea.program @step_last {
  %c8 = sea.const 8 : i8
  %o = sea.const 510 : i9
  %z = sea.const 0 : i8
  %v = sea.const 0x0201 : i16
  %e = sea.const 2 : i8
  %one = sea.const 1 : i9
  %p = sea.alloca %c8 align 1 [0] : i8 -> !sea.ptr<8>
  %k = sea.shadow.key %p, %o : !sea.ptr<8>, i9 -> !k
  %o2 = sea.add %o, %one : i9
  %k2 = sea.shadow.key %p, %o2 : !sea.ptr<8>, i9 -> !k
  %S0 = sea.mem.const %z shadow : !m
  %S1 = sea.store %S0[%k], %v inplace : !m, i16
  %x = sea.load %S1[%k2] : !m -> i8
  %ok = sea.icmp eq, %x, %e : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
