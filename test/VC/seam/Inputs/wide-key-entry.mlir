!k = !sea.mem<!sea.key<8>, i8>
sea.program @entry {
  %a = sea.segment "stack.0" base 1 : i8 size 0 : i8 align 1 kind "stack" : !sea.addr<8>
  %o = sea.const 0 : i9
  %ka = sea.shadow.key %a, %o : !sea.addr<8>, i9 -> !sea.key<8>
  %z = sea.const 0 : i8
  %v = sea.const 4660 : i16
  %S0 = sea.mem.const %z shadow : !k
  %S1 = sea.store %S0[%ka], %v inplace : !k, i16
  %t = sea.load %S1[%ka] : !k -> i8
  %ok = sea.icmp eq, %t, %z : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
