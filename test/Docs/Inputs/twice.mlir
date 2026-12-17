// x + x equals 2 * x, bit for bit (f32, rounded to nearest even)
module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.lemma @twice engine "bitwuzla" requires {
  ^bb0(%x: f32):
    %t = sea.const 1 : i1
    sea.yield %t
  } body {
  ^bb0(%x: f32):
    sea.lemma.end
  } ensures {
  ^bb0(%x: f32):
    %two = sea.const 2.0 : f32
    %s = sea.fp.add to_nearest_even %x, %x : f32
    %m = sea.fp.mul to_nearest_even %two, %x : f32
    %sb = sea.bitcast %s : f32 to i32
    %mb = sea.bitcast %m : f32 to i32
    %ok = sea.icmp eq, %sb, %mb : i32
    sea.yield %ok
  }

  sea.program @main {
    %a = sea.nondet "a" [0] : f32
    sea.apply @twice(%a : f32)
    %two = sea.const 2.0 : f32
    %s = sea.fp.add to_nearest_even %a, %a : f32
    %m = sea.fp.mul to_nearest_even %two, %a : f32
    %le = sea.fp.cmp ole, %s, %m : f32
    %nan = sea.fp.class %s [snan, qnan] : f32
    %ok = sea.or %le, %nan : i1
    sea.assert %ok loc("claim")
    sea.halt
  }
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
