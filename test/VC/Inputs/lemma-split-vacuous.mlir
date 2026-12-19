// A module whose axiom instances leave no execution (the false axiom @bad
// says exp(x) >= 0 and exp(x) < 0) and a false theorem @wrong
// (lemma-split-oracle.test). The module's one query is unsat with the
// warning uf.axioms-vacuous (consistency vacuous-with-axioms: the unsat
// holds for every function satisfying the axioms, and there is none);
// the split's lemma.wrong part has no instance and is sat, a real
// counterexample to @wrong. The oracle classifies this VACUOUS-AXIOMS,
// not DISAGREE (docs/design/LemmaJobs.md, section 3, "Exactness").
module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
sea.lemma @bad axiom requires {
^bb0(%x: f32):
  %t = sea.const 1 : i1
  sea.yield %t
} ensures {
^bb0(%x: f32):
  %e = sea.fp.exp to_nearest_even %x : f32
  %z = sea.const 0.0 : f32
  %a = sea.fp.cmp oge, %e, %z : f32
  %b = sea.fp.cmp olt, %e, %z : f32
  %ok = sea.and %a, %b : i1
  sea.yield %ok
}
sea.lemma @wrong requires {
^bb0(%y: i8):
  %t = sea.const 1 : i1
  sea.yield %t
} body {
^bb0(%y: i8):
  sea.lemma.end
} ensures {
^bb0(%y: i8):
  %c = sea.const 5 : i8
  %ok = sea.icmp ne, %y, %c : i8
  sea.yield %ok
}
sea.program @main {
  %x = sea.nondet "x" [0] : f32
  sea.apply @bad(%x : f32)
  %y = sea.nondet "y" [1] : i8
  sea.apply @wrong(%y : i8)
  %c = sea.const 5 : i8
  %ok = sea.icmp ne, %y, %c : i8
  sea.assert %ok
  sea.halt
}
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
