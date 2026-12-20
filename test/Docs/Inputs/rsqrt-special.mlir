module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
// rsqrt: the special values of IEEE 754 rSqrt exact, every other input
// the bounded op (an uninterpreted function under --fp-math=uf)
sea.func @rsqrt_s(%x: f32) -> f32 {
  %r = sea.fp.rsqrt to_nearest_even %x ulp 1 : f32
  %pinf = sea.const 0x7F800000 : f32
  %ninf = sea.const 0xFF800000 : f32
  %nan = sea.const 0x7FC00000 : f32
  %zero = sea.const 0.0 : f32
  %pz = sea.fp.class %x [pzero] : f32
  %nz = sea.fp.class %x [nzero] : f32
  %pi = sea.fp.class %x [pinf] : f32
  %bad = sea.fp.class %x [nan, ninf, nnormal, nsubnormal] : f32
  %s1 = sea.select %pi, %zero, %r : f32     // +inf -> +0
  %s2 = sea.select %bad, %nan, %s1 : f32    // NaN, x < 0 -> NaN
  %s3 = sea.select %nz, %ninf, %s2 : f32    // -0 -> -inf
  %s4 = sea.select %pz, %pinf, %s3 : f32    // +0 -> +inf
  sea.return %s4 : f32
}

// x = +0 -> rsqrt(x) = +inf, through the wrapper: unsat
sea.program @wrapped {
  %x = sea.nondet "x" [0] : f32
  %y = sea.call @rsqrt_s(%x) : (f32) -> f32
  %pz = sea.fp.class %x [pzero] : f32
  %inf = sea.fp.class %y [pinf] : f32
  %t = sea.const 1 : i1
  %npz = sea.xor %pz, %t : i1
  %ok = sea.or %npz, %inf : i1
  sea.assert %ok
  sea.halt
}

// the same claim of the bare op: the solver knows nothing of rsqrt(+0)
sea.program @bare {
  %x = sea.nondet "x" [0] : f32
  %y = sea.fp.rsqrt to_nearest_even %x ulp 1 : f32
  %pz = sea.fp.class %x [pzero] : f32
  %inf = sea.fp.class %y [pinf] : f32
  %t = sea.const 1 : i1
  %npz = sea.xor %pz, %t : i1
  %ok = sea.or %npz, %inf : i1
  sea.assert %ok
  sea.halt
}
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
