// RUN: sea-run %s --program=key_run --missing=zero | FileCheck %s --check-prefix=OK
// RUN: sea-run %s --program=key_last --missing=zero | FileCheck %s --check-prefix=OK
// RUN: not sea-run %s --program=key_carry --missing=zero 2>&1 | FileCheck %s --check-prefix=CARRY

// sea.box.set on a pair-key shadow memory (!sea.key<w>, the form
// sea-lower-shadow gives a pointer-indexed one; docs/design/BoxSet.md,
// "Pair keys"): cell key + s*t := f(t), the key's offset stepped in its
// w + 1 bits; a step that carries into the base is refused, as the
// other key steps (docs/design/ShadowMemories.md, 3.1).

// OK: status: halted
// CARRY: carries out of the key's 9 offset bits

!k = !sea.mem<!sea.key<8>, i8>

// the cells key + 2t, t < 3: offset 4 holds 2, offset 5 none
sea.program @key_run {
  %a = sea.segment "stack.0" base 16 : i8 size 8 : i8 align 1 kind "stack" : !sea.addr<8>
  %o = sea.const 0 : i9
  %ka = sea.shadow.key %a, %o : !sea.addr<8>, i9 -> !sea.key<8>
  %z = sea.const 0 : i8
  %n = sea.const 3 : i64
  %s0 = sea.mem.const %z shadow : !k
  %s1 = sea.box.set %s0[%ka] (%t) = 0 to %n stride 2 {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !k
  %o4 = sea.const 4 : i9
  %k4 = sea.shadow.key %a, %o4 : !sea.addr<8>, i9 -> !sea.key<8>
  %x = sea.load %s1[%k4] : !k -> i8
  %e = sea.const 2 : i8
  %ok = sea.icmp eq, %x, %e : i8
  sea.assert %ok
  %o5 = sea.const 5 : i9
  %k5 = sea.shadow.key %a, %o5 : !sea.addr<8>, i9 -> !sea.key<8>
  %y = sea.load %s1[%k5] : !k -> i8
  %ok2 = sea.icmp eq, %y, %z : i8
  sea.assert %ok2
  sea.halt
}

// the last cell at offset 300 + 64 * 3 = 492 < 2^9: in the key's block
sea.program @key_last {
  %a = sea.segment "stack.0" base 16 : i8 size 8 : i8 align 1 kind "stack" : !sea.addr<8>
  %o = sea.const 300 : i9
  %ka = sea.shadow.key %a, %o : !sea.addr<8>, i9 -> !sea.key<8>
  %z = sea.const 0 : i8
  %n = sea.const 4 : i64
  %s0 = sea.mem.const %z shadow : !k
  %s1 = sea.box.set %s0[%ka] (%t) = 0 to %n stride 64 {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !k
  %o3 = sea.const 492 : i9
  %k3 = sea.shadow.key %a, %o3 : !sea.addr<8>, i9 -> !sea.key<8>
  %x = sea.load %s1[%k3] : !k -> i8
  %e = sea.const 3 : i8
  %ok = sea.icmp eq, %x, %e : i8
  sea.assert %ok
  sea.halt
}

// one more cell: 300 + 64 * 4 = 556 carries into the base
sea.program @key_carry {
  %a = sea.segment "stack.0" base 16 : i8 size 8 : i8 align 1 kind "stack" : !sea.addr<8>
  %o = sea.const 300 : i9
  %ka = sea.shadow.key %a, %o : !sea.addr<8>, i9 -> !sea.key<8>
  %z = sea.const 0 : i8
  %n = sea.const 5 : i64
  %s0 = sea.mem.const %z shadow : !k
  %s1 = sea.box.set %s0[%ka] (%t) = 0 to %n stride 64 {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !k
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
