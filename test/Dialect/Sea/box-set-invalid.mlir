// RUN: sea-opt %s -split-input-file -verify-diagnostics
// The sea.box.set verifier (docs/design/BoxSet.md): each refusal.

!w = !sea.mem<!sea.addr<64>, i32, aligned>
sea.program @word {
  %n = sea.const 2 : i64
  %b = sea.const 0 : i64
  %p = sea.addr.from_int %b : i64 to !sea.addr<64>
  %m0 = sea.mem.nondet "m" [0] : !w
  // expected-error@+1 {{box-set.layout}}
  %m1 = sea.box.set %m0[%p] (%t) = 0 to %n {
    %v = sea.trunc %t : i64 to i32
    sea.yield %v : i32
  } inplace : !w
  sea.halt
}

// -----

!k = !sea.mem<!sea.addr<64>, i8, keyed>
sea.program @stride {
  %n = sea.const 2 : i64
  %b = sea.const 0 : i64
  %p = sea.addr.from_int %b : i64 to !sea.addr<64>
  %m0 = sea.mem.nondet "m" [0] : !k
  // expected-error@+1 {{stride must be a power of two, got 12}}
  %m1 = sea.box.set %m0[%p] (%t) = 0 to %n stride 12 {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !k
  sea.halt
}

// -----

!k4 = !sea.mem<!sea.addr<4>, i8, keyed>
sea.program @stride_width {
  %n = sea.const 2 : i64
  %b = sea.const 0 : i4
  %p = sea.addr.from_int %b : i4 to !sea.addr<4>
  %m0 = sea.mem.nondet "m" [0] : !k4
  // expected-error@+1 {{stride 32 exceeds 2^4}}
  %m1 = sea.box.set %m0[%p] (%t) = 0 to %n stride 32 {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !k4
  sea.halt
}

// -----

!k = !sea.mem<!sea.addr<64>, i16, keyed>
sea.program @value_type {
  %n = sea.const 2 : i64
  %b = sea.const 0 : i64
  %p = sea.addr.from_int %b : i64 to !sea.addr<64>
  %m0 = sea.mem.nondet "m" [0] : !k
  // expected-error@+1 {{box-set.value-type}}
  %m1 = sea.box.set %m0[%p] (%t) = 0 to %n {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !k
  sea.halt
}

// -----

!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @load {
  %n = sea.const 2 : i64
  %c = sea.const 8 : i64
  %m0 = sea.mem.nondet "m" [0] : !m
  %a = sea.alloca %c align 8 [1] : i64 -> !sea.ptr<64>
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n {
    // expected-error@+1 {{not allowed in a sea.box.set body: a non-integer operand}}
    %v = sea.load %m0[%a] : !m -> i8
    sea.yield %v : i8
  } inplace : !m
  sea.halt
}

// -----

!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @nondet {
  %n = sea.const 2 : i64
  %c = sea.const 8 : i64
  %m0 = sea.mem.nondet "m" [0] : !m
  %a = sea.alloca %c align 8 [1] : i64 -> !sea.ptr<64>
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n {
    // expected-error@+1 {{an op with effects}}
    %v = sea.nondet "x" [2] : i8
    sea.yield %v : i8
  } inplace : !m
  sea.halt
}

// -----

!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @wrap {
  %n = sea.const 2 : i64
  %c = sea.const 8 : i64
  %m0 = sea.mem.nondet "m" [0] : !m
  %a = sea.alloca %c align 8 [1] : i64 -> !sea.ptr<64>
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n {
    // expected-error@+1 {{a no-wrap promise}}
    %u = sea.add %t, %t nuw : i64
    %v = sea.trunc %u : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  sea.halt
}

// -----

!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @pointer {
  %n = sea.const 2 : i64
  %c = sea.const 8 : i64
  %m0 = sea.mem.nondet "m" [0] : !m
  %a = sea.alloca %c align 8 [1] : i64 -> !sea.ptr<64>
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n {
    // expected-error@+1 {{a non-integer operand or result}}
    %q = sea.ptr.add %a, %t : !sea.ptr<64>, i64
    %v = sea.const 1 : i8
    sea.yield %v : i8
  } inplace : !m
  sea.halt
}

// -----

!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @lower_bound {
  %n = sea.const 2 : i64
  %c = sea.const 8 : i64
  %m0 = sea.mem.nondet "m" [0] : !m
  %a = sea.alloca %c align 8 [1] : i64 -> !sea.ptr<64>
  // expected-error@+1 {{a sea.box.set index starts at 0}}
  %m1 = sea.box.set %m0[%a] (%t) = 1 to %n {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !m
  sea.halt
}

// -----

!k = !sea.mem<!sea.key<8>, i8>
sea.program @key_index {
  %a = sea.segment "stack.0" base 1 : i8 size 4 : i8 align 1 kind "stack" : !sea.addr<8>
  %o = sea.const 0 : i9
  %ka = sea.shadow.key %a, %o : !sea.addr<8>, i9 -> !sea.key<8>
  %z = sea.const 0 : i8
  %n = sea.const 2 : i64
  %s0 = sea.mem.const %z shadow : !k
  // expected-error@+1 {{box-set.key-index}}
  %s1 = sea.box.set %s0[%ka] (%t) = 0 to %n {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !k
  sea.halt
}

// -----

sea.program @yield_i1 {
  %n = sea.const 2 : i64
  // expected-error@+1 {{body must yield an i1}}
  %all = sea.box.all (%i) = (0) to (%n) {
    sea.yield %i : i64
  }
  sea.assert %all
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
