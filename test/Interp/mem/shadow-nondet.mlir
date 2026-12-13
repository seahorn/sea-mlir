// RUN: sea-run %s --program=keys --input=2@stack.0+9=3,2@null+1=2,2@stack.0+0=2 | FileCheck %s --check-prefix=FAIL
// RUN: sea-run %s --program=keys --input=2@stack.0+9=3,2@null+1=2,2@stack.0+0=1 | FileCheck %s --check-prefix=HOLD
// RUN: not sea-run %s --program=keys --input=2@stack.0+9=3 | FileCheck %s --check-prefix=MISSING
// RUN: sea-run %s --program=freed --input=2@heap.0+3=7 | FileCheck %s --check-prefix=FREED
// An arbitrary shadow memory (`sea.mem.nondet ... shadow`,
// docs/design/ShadowMemories.md, section 11) gives every cell lazily from
// the inputs, keyed (object, offset) as any abstract memory: past the end of
// an object, of null and of a freed object alike, with no bounds, null or
// liveness check (accesses outside counted, interp.shadow-outside).
!m = !sea.mem<!sea.ptr<64>, i8>

// FAIL: status: assert-failed
// FAIL: interp.shadow-outside: 2
// HOLD: status: halted
// MISSING: status: error
// MISSING: message: no input for cell null+1 of memory site 2
// FREED: status: assert-failed
// FREED: interp.shadow-outside: 1
sea.program @keys {
  %c1 = sea.const 1 : i64
  %c4 = sea.const 4 : i64
  %c9 = sea.const 9 : i64
  %a = sea.alloca %c4 align 1 [0] : i64 -> !sea.ptr<64>
  %a9 = sea.ptr.add %a, %c9 : !sea.ptr<64>, i64
  %n = sea.ptr.null : !sea.ptr<64>
  %n1 = sea.ptr.add %n, %c1 : !sea.ptr<64>, i64
  %S0 = sea.mem.nondet "tags" [2] shadow : !m
  %x = sea.load %S0[%a9] : !m -> i8
  %y = sea.load %S0[%n1] : !m -> i8
  %z = sea.load %S0[%a] : !m -> i8
  %xy = sea.add %x, %y : i8
  %xyz = sea.add %xy, %z : i8
  %c7 = sea.const 7 : i8
  %ok = sea.icmp ne, %xyz, %c7 : i8
  sea.assert %ok
  sea.halt
}

// A cell of a freed object is a key like any other.
sea.program @freed {
  %c4 = sea.const 4 : i64
  %c3 = sea.const 3 : i64
  %p = sea.malloc %c4 align 1 [0] : i64 -> !sea.ptr<64>
  sea.free %p : !sea.ptr<64>
  %p3 = sea.ptr.add %p, %c3 : !sea.ptr<64>, i64
  %S0 = sea.mem.nondet "tags" [2] shadow : !m
  %x = sea.load %S0[%p3] : !m -> i8
  %c7 = sea.const 7 : i8
  %ok = sea.icmp ne, %x, %c7 : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
