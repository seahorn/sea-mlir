// RUN: not sea-vc %s 2>&1 | FileCheck %s

// A module with axioms only, without --lower: the error is about
// instances, not obligations (an axiom has none).
// CHECK: the input has axioms: add --lower{{.*}}axiom application{{.*}}assumption{{.*}}[lemma.lower]
// A theorem's text (obligations, branches) must not appear.
// CHECK-NOT: obligation
// CHECK-NOT: branch

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
sea.func private @f(i32) -> i32 attributes {sea.uf}
sea.lemma @f_nonneg axiom requires {
^bb0(%x: i32):
  %ok = sea.const 1 : i1
  sea.yield %ok
} ensures {
^bb0(%x: i32):
  %r = sea.call @f(%x) : (i32) -> i32
  %z = sea.const 0 : i32
  %ok = sea.icmp sge, %r, %z : i32
  sea.yield %ok
}
sea.program @main {
  %x = sea.nondet "x" [0] : i32
  sea.apply @f_nonneg(%x : i32)
  sea.halt
}
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
