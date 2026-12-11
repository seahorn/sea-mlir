// RUN: sea-run %s --program=inc --input=0=3 | FileCheck %s --check-prefix=HALT
// RUN: sea-run %s --program=inc --input=0=0xffffffff | FileCheck %s --check-prefix=HALT
// RUN: sea-run %s --program=clamped --input=0=7 --input=1=5 | FileCheck %s --check-prefix=HALT
// RUN: sea-run %s --program=clamped --input=0=4 --input=1=5 | FileCheck %s --check-prefix=FAIL
// RUN: sea-run %s --program=box --input=0=3 | FileCheck %s --check-prefix=HALT
// RUN: sea-run %s --program=box --input=0=200 | FileCheck %s --check-prefix=BOX
// RUN: sea-run %s --program=set --missing=zero | FileCheck %s --check-prefix=HALT
// RUN: sea-run %s --program=loop --input=0=5 | FileCheck %s --check-prefix=HALT
// RUN: sea-run %s --program=loop --input=0=12 | FileCheck %s --check-prefix=FAIL
// RUN: sea-run %s --program=inc --input=0=3 --max-steps=3 | FileCheck %s --check-prefix=LIMIT

// The interpreter runs sea.call directly (docs/design/PureFunctions.md):
// the callee's body on the operand values, one step per op; calls from a
// program block, from another macro, from a sea.box.all and a sea.box.set
// body, and the same macro called again in every iteration of a loop.

// HALT: status: halted
// FAIL: status: assert-failed
// BOX: status: assert-failed
// BOX: box-all-false: index=(100)
// LIMIT: status: step-limit
// LIMIT: at: {{.*}}call.mlir{{"?}}:[[@LINE+4]]:

sea.func @add1(%x: i32) -> i32 {
  %one = sea.const 1 : i32
  %y = sea.add %x, %one : i32
  sea.return %y : i32
}

// x + 1 != x for every x (wraps at 2^32 - 1)
sea.program @inc {
  %x = sea.nondet "x" [0] : i32
  %y = sea.call @add1(%x) : (i32) -> i32
  %c = sea.icmp ne, %x, %y : i32
  sea.assert %c
  sea.halt
}

sea.func @in_range(%i: i32, %lo: i32, %hi: i32) -> i1 {
  %a = sea.icmp ule, %lo, %i : i32
  %b = sea.icmp ule, %i, %hi : i32
  %ok = sea.and %a, %b : i1
  sea.return %ok : i1
}

// two results; a call of another macro
sea.func @clamp(%x: i32, %hi: i32) -> (i32, i1) {
  %z = sea.const 0 : i32
  %in = sea.call @in_range(%x, %z, %hi) : (i32, i32, i32) -> i1
  %v = sea.select %in, %x, %hi : i32
  sea.return %v, %in : i32, i1
}

// claims clamp(x, hi) is hi: fails when x <= hi
sea.program @clamped {
  %x = sea.nondet "x" [0] : i32
  %hi = sea.nondet "hi" [1] : i32
  %r:2 = sea.call @clamp(%x, %hi) : (i32, i32) -> (i32, i1)
  %c = sea.icmp eq, %r#0, %hi : i32
  sea.assert %c
  sea.halt
}

sea.func @small(%t: i64) -> i1 {
  %c = sea.const 100 : i64
  %ok = sea.icmp ult, %t, %c : i64
  sea.return %ok : i1
}

// every t < n is small: fails first at t = 100
sea.program @box {
  %n8 = sea.nondet "n" [0] : i8
  %n = sea.zext %n8 : i8 to i64
  %all = sea.box.all (%t) = (0) to (%n) {
    %s = sea.call @small(%t) : (i64) -> i1
    sea.yield %s
  }
  sea.assert %all
  sea.halt
}

sea.func @twice(%t: i64) -> i8 {
  %v = sea.trunc %t : i64 to i8
  %w = sea.add %v, %v : i8
  sea.return %w : i8
}

!m8 = !sea.mem<!sea.addr<8>, i8>

// cells 10..12 := 2t; cell 12 holds 4
sea.program @set {
  %m0 = sea.mem.nondet "m" [0] : !m8
  %c10 = sea.const 10 : i8
  %a = sea.addr.from_int %c10 : i8 to !sea.addr<8>
  %n = sea.const 3 : i64
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n {
    %v = sea.call @twice(%t) : (i64) -> i8
    sea.yield %v : i8
  } inplace : !m8
  %c12 = sea.const 12 : i8
  %b = sea.addr.from_int %c12 : i8 to !sea.addr<8>
  %x = sea.load %m1[%b] : !m8 -> i8
  %four = sea.const 4 : i8
  %ok = sea.icmp eq, %x, %four : i8
  sea.assert %ok
  sea.halt
}

// i counts to n through add1, once per iteration; asserts i <= 10
sea.program @loop {
  %n = sea.nondet "n" [0] : i32
  %c0 = sea.const 0 : i32
  sea.br ^head(%c0 : i32)
^head(%i: i32):
  %ten = sea.const 10 : i32
  %le = sea.icmp ule, %i, %ten : i32
  sea.assert %le
  %lt = sea.icmp ult, %i, %n : i32
  sea.cond_br %lt, ^body, ^done
^body:
  %i1 = sea.call @add1(%i) : (i32) -> i32
  sea.br ^head(%i1 : i32)
^done:
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
