// RUN: bash -c 'sea-vc %s --lower > %t.out 2>&1; test $? -eq 2'
// RUN: FileCheck %s < %t.out
// A load of a sea.mem.const after an in-place store consumed it: the
// program breaks its Mem-SSA no-clobber claim (the in-place interpreter
// reads 5, the version named holds 0). The load folder leaves the load, so
// the replay reports the broken claim instead of a plain sat.
// CHECK: replay: no-clobber-violated
// CHECK: result: unknown
!am = !sea.mem<!sea.addr<64>, i8>
sea.program @nc {
  %a = sea.segment "heap.1" base 16 : i64 size 16 : i64 align 1 kind "heap" : !sea.addr<64>
  %z = sea.const 0 : i8
  %m0 = sea.mem.const %z : !am
  %k = sea.const 5 : i8
  %m1 = sea.store %m0[%a], %k inplace : !am, i8
  %r = sea.load %m0[%a] : !am -> i8
  %ok = sea.icmp eq, %r, %k : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
