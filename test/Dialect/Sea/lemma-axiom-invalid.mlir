// RUN: sea-opt %s -split-input-file -verify-diagnostics

// The verifier's rules for axioms (docs/design/UninterpretedFunctions.md,
// 9.1, 9.4): an axiom has no body and a lemma has one; no engine or
// z3_params on an axiom; `trigger` on an axiom only, with one
// uninterpreted function applied to its arguments in order; an axiom is
// applied in a program only; `when` on an axiom only; a trigger axiom's
// requires is the constant true (a guard is `when`).

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
// expected-error@+1 {{an axiom has no body: it is not proved (lemma.region)}}
sea.lemma @body axiom requires {
^bb0(%x: f32):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%x: f32):
  sea.lemma.end
} ensures {
^bb0(%x: f32):
  %e = sea.fp.exp to_nearest_even %x : f32
  %ok = sea.fp.cmp uge, %e, %e : f32
  sea.yield %ok
}
}

// -----
module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
// expected-error@+1 {{a lemma has a body (a lemma without one is an axiom: mark it `axiom`) (lemma.region)}}
sea.lemma @nobody requires {
^bb0(%x: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
} ensures {
^bb0(%x: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
}
}

// -----
module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
// expected-error@+1 {{an axiom has no obligation: engine and z3_params are for a lemma's proof (lemma.axiom-engine)}}
sea.lemma @engine axiom engine "yices" requires {
^bb0(%x: f32):
  %ok = sea.const 1 : i1
  sea.yield %ok
} ensures {
^bb0(%x: f32):
  %e = sea.fp.exp to_nearest_even %x : f32
  %ok = sea.fp.cmp uge, %e, %e : f32
  sea.yield %ok
}
}

// -----
module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
// expected-error@+1 {{trigger on a lemma that is no axiom: only axioms are instantiated (lemma.trigger)}}
sea.lemma @thm trigger requires {
^bb0(%x: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%x: i8):
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
}
}

// -----

// the application's operand is not the argument: no unary trigger
module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
// expected-error@+1 {{trigger: requires / when / ensures must have an application of exactly one uninterpreted function whose operands are the axiom's arguments in order}}
sea.lemma @shifted axiom trigger requires {
^bb0(%x: f32):
  %ok = sea.const 1 : i1
  sea.yield %ok
} ensures {
^bb0(%x: f32):
  %one = sea.const 1.0 : f32
  %y = sea.fp.add to_nearest_even %x, %one : f32
  %e = sea.fp.exp to_nearest_even %y : f32
  %ok = sea.fp.cmp uge, %e, %e : f32
  sea.yield %ok
}
}

// -----

// two arguments, one covered: no unary trigger
module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
// expected-error@+1 {{trigger: requires / when / ensures must have an application}}
sea.lemma @two axiom trigger requires {
^bb0(%x: f32, %y: f32):
  %ok = sea.const 1 : i1
  sea.yield %ok
} ensures {
^bb0(%x: f32, %y: f32):
  %e = sea.fp.exp to_nearest_even %x : f32
  %ok = sea.fp.cmp uge, %e, %y : f32
  sea.yield %ok
}
}

// -----
module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
sea.lemma @ax axiom requires {
^bb0(%x: f32):
  %ok = sea.const 1 : i1
  sea.yield %ok
} ensures {
^bb0(%x: f32):
  %e = sea.fp.exp to_nearest_even %x : f32
  %ok = sea.fp.cmp uge, %e, %e : f32
  sea.yield %ok
}
sea.lemma @user requires {
^bb0(%x: f32):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%x: f32):
  // expected-error@+1 {{application of axiom @ax in a lemma body: an axiom is applied in a program block only (lemma.axiom-apply-place)}}
  sea.apply @ax(%x : f32)
  sea.lemma.end
} ensures {
^bb0(%x: f32):
  %ok = sea.const 1 : i1
  sea.yield %ok
}
}

// -----

// a theorem with a guard: its condition is its requires
module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
// expected-error@+1 {{`when` on a lemma that is no axiom: a theorem's condition is its requires (lemma.when-theorem)}}
sea.lemma @thm_when requires {
^bb0(%x: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
} when {
^bb0(%x: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%x: i8):
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
}
}

// -----

// a trigger axiom with a requires: a trigger fires where nothing
// establishes it
module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
// expected-error@+1 {{trigger on an axiom whose requires is not the constant true}}
sea.lemma @trig_req axiom trigger requires {
^bb0(%x: f32):
  %ok = sea.fp.cmp ord, %x, %x : f32
  sea.yield %ok
} ensures {
^bb0(%x: f32):
  %e = sea.fp.exp to_nearest_even %x : f32
  %z = sea.const 0.0 : f32
  %ok = sea.fp.cmp uge, %e, %z : f32
  sea.yield %ok
}
}

// -----

// the guard: the arguments of the other regions
module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
// expected-error@+1 {{requires, when, body and ensures must have the same arguments (lemma.signature)}}
sea.lemma @when_args axiom requires {
^bb0(%x: f32):
  %ok = sea.const 1 : i1
  sea.yield %ok
} when {
^bb0(%x: f64):
  %ok = sea.const 1 : i1
  sea.yield %ok
} ensures {
^bb0(%x: f32):
  %e = sea.fp.exp to_nearest_even %x : f32
  %ok = sea.fp.cmp uge, %e, %e : f32
  sea.yield %ok
}
}

// -----

// the guard: a formula, as requires and ensures
module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
// expected-error@+1 {{when must end with sea.yield of an i1 (lemma.region)}}
sea.lemma @when_yield axiom requires {
^bb0(%x: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
} when {
^bb0(%x: i16):
  sea.yield %x : i16
} ensures {
^bb0(%x: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
}
}

// -----

// an empty `when` region: refused, not read as no guard
module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
sea.lemma @when_empty axiom requires {
^bb0(%x: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
// expected-error@+1 {{an empty `when` region: write the guard's block, or leave `when` out (lemma.region)}}
} when {} ensures {
^bb0(%x: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
}
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
