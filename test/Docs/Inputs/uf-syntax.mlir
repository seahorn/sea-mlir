module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
// a function the module does not define: integer or float arguments (at
// least one), one result; every sea.call of it is an application
sea.func private @g(i32, i32) -> i32 attributes {sea.uf}
// axiom: the fact R & G -> E for all arguments, not proved;
// requires R and when G optional (absent: true); ensures E names a UF
sea.lemma @g_ge axiom requires {
^bb0(%a: i32, %b: i32):
  %ok = sea.icmp ult, %a, %b : i32
  sea.yield %ok
} ensures {
^bb0(%a: i32, %b: i32):
  %r = sea.call @g(%a, %b) : (i32, i32) -> i32
  %ok = sea.icmp uge, %r, %a : i32
  sea.yield %ok
}
// trigger: an instance after every call @g(a, b); no requires
sea.lemma @g_le axiom trigger when {
^bb0(%a: i32, %b: i32):
  %z = sea.const 0 : i32
  %ok = sea.icmp ne, %b, %z : i32
  sea.yield %ok
} ensures {
^bb0(%a: i32, %b: i32):
  %r = sea.call @g(%a, %b) : (i32, i32) -> i32
  %ok = sea.icmp ule, %r, %b : i32
  sea.yield %ok
}
// a wrapper: special inputs exact, the default case the bounded op
sea.func @rsqrt_s(%x: f32) -> f32 {
  %r = sea.fp.rsqrt to_nearest_even %x ulp 1 : f32
  %pz = sea.fp.class %x [pzero] : f32
  %inf = sea.const 0x7F800000 : f32    // -0: 0x80000000, min sub: 0x1
  %s = sea.select %pz, %inf, %r : f32
  sea.return %s : f32
}
sea.program @main {
  %x = sea.nondet "x" [0] : i32
  %y = sea.nondet "y" [1] : i32
  %lt = sea.icmp ult, %x, %y : i32
  sea.assume %lt
  %r = sea.call @g(%x, %y) : (i32, i32) -> i32
  sea.apply @g_ge(%x, %y : i32, i32)  // assert R; assume R & G -> E
  %ge = sea.icmp uge, %r, %x : i32
  %le = sea.icmp ule, %r, %y : i32
  %f = sea.nondet "f" [2] : f32
  %q = sea.call @rsqrt_s(%f) : (f32) -> f32
  %fz = sea.fp.class %f [pzero] : f32
  %qi = sea.fp.class %q [pinf] : f32
  %t = sea.const 1 : i1
  %nz = sea.xor %fz, %t : i1
  %qok = sea.or %nz, %qi : i1         // f = +0 -> rsqrt_s(f) = +inf
  %a = sea.and %ge, %le : i1
  %ok = sea.and %a, %qok : i1
  sea.assert %ok
  sea.halt
}
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
