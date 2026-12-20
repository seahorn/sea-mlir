// RUN: not sea-opt --sea-instantiate-axioms %s 2>&1 >/dev/null | FileCheck %s --implicit-check-not=sea-inline-loops

// A trigger function applied in a sea.box.set body: no program block for the
// instance. The fix is --uf-instantiate=none, not sea-inline-loops.
// CHECK: Error: sea.fp.exp.f32 is applied in a 'sea.box.set' body{{.*}}--uf-instantiate=none{{.*}}[uf-instantiate.region]


!m = !sea.mem<!sea.addr<64>, i8>
module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
sea.lemma @nonneg axiom trigger requires {
^bb0(%x: f32):
  %ok = sea.const 1 : i1
  sea.yield %ok
} ensures {
^bb0(%x: f32):
  %e = sea.fp.exp to_nearest_even %x : f32
  %z = sea.const 0.0 : f32
  %ok = sea.fp.cmp uge, %e, %z : f32
  sea.yield %ok
}
sea.program @p {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c0 = sea.const 0 : i64
  %c4 = sea.const 4 : i64
  %p = sea.addr.from_int %c0 : i64 to !sea.addr<64>
  %m1 = sea.box.set %m0[%p] (%t) = 0 to %c4 {
    %f = sea.const 1.0 : f32
    %e = sea.fp.exp to_nearest_even %f : f32
    %ok = sea.fp.cmp uge, %e, %f : f32
    %v = sea.zext %ok : i1 to i8
    sea.yield %v : i8
  } inplace : !m
  sea.halt
}
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
