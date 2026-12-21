// The programs of test/DevPackage/dev-package-fuzz-executor.test.

// In the fragment: an assume, a counting loop (block arguments, a back
// edge, no input inside), and an assert that fails for x = 5 (the sum
// 0 + 1 + 2 + 3 + 4 = 10) and y = 42.
sea.program @find {
  %x = sea.nondet "x" [0] : i8
  %y = sea.nondet "y" [1] : i8
  %c0 = sea.const 0 : i8
  %c1 = sea.const 1 : i8
  %c8 = sea.const 8 : i8
  %c10 = sea.const 10 : i8
  %c42 = sea.const 42 : i8
  %small = sea.icmp ult, %x, %c8 : i8
  sea.assume %small
  sea.br ^head(%c0, %c0 : i8, i8)
^head(%i : i8, %s : i8):
  %more = sea.icmp ult, %i, %x : i8
  sea.cond_br %more, ^body, ^done
^body:
  %s2 = sea.add %s, %i : i8
  %i2 = sea.add %i, %c1 : i8
  sea.br ^head(%i2, %s2 : i8, i8)
^done:
  %ten = sea.icmp eq, %s, %c10 : i8
  sea.cond_br %ten, ^check, ^end
^check:
  %ok = sea.icmp ne, %y, %c42 : i8
  sea.assert %ok
  sea.br ^end
^end:
  sea.halt
}

// In the fragment: two assumes (gates 0 and 1), widths, casts and a
// select; no assert fails.
sea.program @gates {
  %x = sea.nondet "x" [0] : i16
  %b = sea.nondet "b" [1] : i1
  %c100 = sea.const 100 : i16
  %c3 = sea.const 3 : i8
  %lt = sea.icmp ult, %x, %c100 : i16
  sea.assume %lt
  %t = sea.trunc %x : i16 to i8
  %n = sea.sub %c3, %t : i8
  %v = sea.select %b, %t, %n : i8
  %w = sea.zext %v : i8 to i32
  %c300 = sea.const 300 : i32
  %le = sea.icmp ult, %w, %c300 : i32
  sea.assume %le
  sea.assert %le
  sea.halt
}

// Outside the fragment: a memory site (site 1).
sea.program @mem {
  %x = sea.nondet "x" [0] : i8
  %m = sea.mem.nondet "heap" [1] : !sea.mem<!sea.addr<64>, i8>
  %c16 = sea.const 16 : i64
  %a16 = sea.addr.from_int %c16 : i64 to !sea.addr<64>
  %v = sea.load %m[%a16] : !sea.mem<!sea.addr<64>, i8> -> i8
  %lt = sea.icmp ult, %v, %x : i8
  sea.assume %lt
  sea.halt
}

// Outside the fragment: an input read in a loop, whose value depends on
// the iteration (a context).
sea.program @loopsite {
  %c0 = sea.const 0 : i8
  %c1 = sea.const 1 : i8
  sea.br ^head(%c0 : i8)
^head(%i : i8):
  %x = sea.nondet "x" [0] : i8
  %more = sea.icmp ult, %i, %x : i8
  %i2 = sea.add %i, %c1 : i8
  sea.cond_br %more, ^head(%i2 : i8), ^end
^end:
  sea.halt
}

// In the fragment: a use comes before its definition in text order
// (^use is written before ^def, which dominates it). x | 1 is 255 for
// x = 254 or 255.
sea.program @order {
  %x = sea.nondet "x" [0] : i8
  %c255 = sea.const 255 : i8
  sea.br ^def
^use:
  %ok = sea.icmp ne, %v, %c255 : i8
  sea.assert %ok
  sea.halt
^def:
  %c1 = sea.const 1 : i8
  %v = sea.or %x, %c1 : i8
  sea.br ^use
}

// Outside the fragment: a sea.loop.
sea.program @structured {
  %z = sea.const 0 : i8
  sea.loop iter(%z : i8) exits [^done] {
  ^h(%i: i8):
    %three = sea.const 3 : i8
    %lt = sea.icmp ult, %i, %three : i8
    sea.cond_br %lt, ^b, ^o
  ^b:
    %one = sea.const 1 : i8
    %i1 = sea.add %i, %one : i8
    sea.loop.next %i1 : i8
  ^o:
    sea.loop.exit 0 (%i : i8)
  }
^done(%r: i8):
  sea.halt
}

// Outside the fragment: a float value.
sea.program @float {
  %f = sea.nondet "f" [0] : f32
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
