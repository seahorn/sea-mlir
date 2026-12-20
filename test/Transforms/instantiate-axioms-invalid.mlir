// RUN: not sea-opt --split-input-file --sea-instantiate-axioms %s 2>&1 >/dev/null | FileCheck %s

// sea-instantiate-axioms refuses what it cannot instantiate
// (docs/design/UninterpretedFunctions.md, 9.4).

// CHECK: Error: {{.*}}sea.fp.exp.f32 is applied in a 'sea.loop' body, where an axiom instance cannot be placed{{.*}}[uf-instantiate.region]
// An application in a sea.loop body: an instance (sea.apply) is in a
// program block only; refused.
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
sea.program @loop {
  %z = sea.const 0 : i32
  sea.loop iter(%z : i32) exits [^done] {
  ^h(%i: i32):
    %two = sea.const 2 : i32
    %lt = sea.icmp ult, %i, %two : i32
    sea.cond_br %lt, ^b, ^o
  ^b:
    %x = sea.nondet "x" [0] : f32
    %e = sea.fp.exp to_nearest_even %x : f32
    %one = sea.const 1 : i32
    %i1 = sea.add %i, %one : i32
    sea.loop.next %i1 : i32
  ^o:
    sea.loop.exit 0
  }
^done:
  sea.halt
}
}

// -----

// CHECK: Error: {{.*}}a call of @twice_exp, which applies sea.fp.exp.f32, a trigger function: inline calls first{{.*}}[uf-instantiate.call]
// A call of a macro that applies the trigger function: inline first.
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
sea.func @twice_exp(%x: f32) -> f32 {
  %e = sea.fp.exp to_nearest_even %x : f32
  %t = sea.fp.add to_nearest_even %e, %e : f32
  sea.return %t : f32
}
sea.program @call {
  %x = sea.nondet "x" [0] : f32
  %t = sea.call @twice_exp(%x) : (f32) -> f32
  sea.halt
}
}


// -----

// CHECK: Error: {{.*}}a call of @m, which applies g, a trigger function: inline calls first{{.*}}[uf-instantiate.call]
// A macro whose first application is of @h (no trigger axiom) and whose
// second is of the trigger function @g: every application counts.
sea.func private @h(i32) -> i32 attributes {sea.uf}
sea.func private @g(i32) -> i32 attributes {sea.uf}
sea.lemma @g_pos axiom trigger requires {
^bb0(%a: i32):
  %ok = sea.const 1 : i1
  sea.yield %ok
} ensures {
^bb0(%a: i32):
  %r = sea.call @g(%a) : (i32) -> i32
  %z = sea.const 0 : i32
  %ok = sea.icmp ne, %r, %z : i32
  sea.yield %ok
}
sea.func @m(%a: i32) -> i32 {
  %u = sea.call @h(%a) : (i32) -> i32
  %v = sea.call @g(%u) : (i32) -> i32
  sea.return %v : i32
}
sea.program @call {
  %x = sea.nondet "x" [0] : i32
  %t = sea.call @m(%x) : (i32) -> i32
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
