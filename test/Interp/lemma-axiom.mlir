// RUN: sea-run %s --program=main --input=0=0 | FileCheck %s --check-prefix=HALT
// RUN: sea-run %s --program=main --input=0=0xFF800000 | FileCheck %s --check-prefix=VIOL
// RUN: sea-run %s --program=main --input=0=0x7FC00000 | FileCheck %s --check-prefix=HALT
// RUN: sea-opt %s --sea-lower-lemmas --mlir-print-debuginfo -o %t.lowered.mlir
// RUN: sea-run %t.lowered.mlir --program=main --input=0=0xFF800000 | FileCheck %s --check-prefix=LOWVIOL
// RUN: sea-run %t.lowered.mlir --program=main --input=0=0 | FileCheck %s --check-prefix=HALT
// RUN: sea-run %s --program=req --input=0=0x7FC00000 | FileCheck %s --check-prefix=REQ
// RUN: sea-run %t.lowered.mlir --program=req --input=0=0x7FC00000 | FileCheck %s --check-prefix=LOWREQ
// RUN: sea-run %s --program=req --input=0=0xFF800000 | FileCheck %s --check-prefix=VIOLREQ
// RUN: sea-run %s --program=req --input=0=0 | FileCheck %s --check-prefix=HALT

// An axiom's application in the interpreter
// (docs/design/UninterpretedFunctions.md, 9.6): requires asserted, then
// the instance R & G -> E (G the guard, `when`) with the real exp. @exp_pos:
// G false (x NaN) is no failure; G true and E false is lemma-violated, the
// axiom is false: exp(-inf) = 0, not > 0. The lowered instance (an assume
// marked sea.axiom) false is lemma-violated too, not assume-blocked.
// @exp_pos_req states "not NaN" as its requires, the call site's
// obligation: false at a NaN is an assertion failure at the application
// (and at apply.exp_pos_req.0.requires once lowered).

// HALT: status: halted
// VIOL: status: lemma-violated
// VIOL: message: axiom violated: @exp_pos. Fix the axiom or drop it: {{.*}}at {{.*}}
// LOWVIOL: status: lemma-violated
// LOWVIOL: at: {{.*}}"apply.exp_pos.0.implication"
// LOWVIOL: message: axiom violated: @exp_pos. Fix the axiom or drop it{{.*}}instance apply.exp_pos.0 ({{.*}}){{.*}}sea-run on the unlowered module
// REQ: status: assert-failed
// LOWREQ: status: assert-failed
// LOWREQ: at: {{.*}}"apply.exp_pos_req.0.requires"
// VIOLREQ: status: lemma-violated
// VIOLREQ: message: axiom violated: @exp_pos_req

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
sea.lemma @exp_pos axiom requires {
^bb0(%x: f32):
  %t = sea.const 1 : i1
  sea.yield %t
} when {
^bb0(%x: f32):
  %nan = sea.fp.cmp uno, %x, %x : f32
  %t = sea.const 1 : i1
  %ok = sea.xor %nan, %t : i1
  sea.yield %ok
} ensures {
^bb0(%x: f32):
  %e = sea.fp.exp to_nearest_even %x : f32
  %z = sea.const 0.0 : f32
  %ok = sea.fp.cmp ogt, %e, %z : f32
  sea.yield %ok
}
sea.lemma @exp_pos_req axiom requires {
^bb0(%x: f32):
  %nan = sea.fp.cmp uno, %x, %x : f32
  %t = sea.const 1 : i1
  %ok = sea.xor %nan, %t : i1
  sea.yield %ok
} ensures {
^bb0(%x: f32):
  %e = sea.fp.exp to_nearest_even %x : f32
  %z = sea.const 0.0 : f32
  %ok = sea.fp.cmp ogt, %e, %z : f32
  sea.yield %ok
}
sea.program @main {
  %x = sea.nondet "x" [0] : f32
  sea.apply @exp_pos(%x : f32)
  sea.halt
}
sea.program @req {
  %x = sea.nondet "x" [0] : f32
  sea.apply @exp_pos_req(%x : f32)
  sea.halt
}
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
