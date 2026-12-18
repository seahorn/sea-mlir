// Lemma modules with engines for utils/check-lemma-split.py
// (test/VC/lemma-split-oracle-engines.test): one module per chunk.

// Engines mixed along a chain: top (the run's solver) applies mid
// (Bitwuzla), which applies low (Yices); one program proves its claim, the
// other fails the requires of mid.
sea.lemma @low engine "yices" requires {
^bb0(%x: i8):
  %t = sea.const 1 : i1
  sea.yield %t
} body {
^bb0(%x: i8):
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %c4 = sea.const 4 : i8
  %r = sea.urem %x, %c4 : i8
  %ok = sea.icmp ult, %r, %c4 : i8
  sea.yield %ok
}

sea.lemma @mid engine "bitwuzla" requires {
^bb0(%x: i8):
  %c = sea.const 100 : i8
  %ok = sea.icmp ult, %x, %c : i8
  sea.yield %ok
} body {
^bb0(%x: i8):
  sea.apply @low(%x : i8)
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %c4 = sea.const 4 : i8
  %r = sea.urem %x, %c4 : i8
  %s = sea.add %r, %x : i8
  %c = sea.const 104 : i8
  %ok = sea.icmp ult, %s, %c : i8
  sea.yield %ok
}

sea.lemma @top requires {
^bb0(%x: i8):
  %c = sea.const 50 : i8
  %ok = sea.icmp ult, %x, %c : i8
  sea.yield %ok
} body {
^bb0(%x: i8):
  sea.apply @mid(%x : i8)
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %c4 = sea.const 4 : i8
  %r = sea.urem %x, %c4 : i8
  %s = sea.add %r, %x : i8
  %c = sea.const 54 : i8
  %ok = sea.icmp ult, %s, %c : i8
  sea.yield %ok
}

sea.program @ok {
  %x = sea.nondet "x" [0] : i8
  %c = sea.const 50 : i8
  %small = sea.icmp ult, %x, %c : i8
  sea.assume %small
  sea.apply @top(%x : i8)
  %c4 = sea.const 4 : i8
  %r = sea.urem %x, %c4 : i8
  %s = sea.add %r, %x : i8
  %c60 = sea.const 60 : i8
  %ok = sea.icmp ult, %s, %c60 : i8
  sea.assert %ok loc("claim")
  sea.halt
}

sea.program @requires_fails {
  %x = sea.nondet "x" [0] : i8
  sea.apply @mid(%x : i8)
  sea.halt
}

// -----
// Float lemmas: one under Bitwuzla that holds and is applied, one under
// z3 that fails at +inf and is not applied.
module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.lemma @grows_normal engine "bitwuzla" requires {
  ^bb0(%x: f32):
    %pos = sea.fp.class %x [pnormal] : f32
    sea.yield %pos
  } body {
  ^bb0(%x: f32):
    sea.lemma.end
  } ensures {
  ^bb0(%x: f32):
    %y = sea.fp.add to_nearest_even %x, %x : f32
    %ok = sea.fp.cmp ogt, %y, %x : f32
    sea.yield %ok
  }

  sea.lemma @grows_inf engine "z3" requires {
  ^bb0(%x: f32):
    %pos = sea.fp.class %x [pnormal, pinf] : f32
    sea.yield %pos
  } body {
  ^bb0(%x: f32):
    sea.lemma.end
  } ensures {
  ^bb0(%x: f32):
    %y = sea.fp.add to_nearest_even %x, %x : f32
    %ok = sea.fp.cmp ogt, %y, %x : f32
    sea.yield %ok
  }

  sea.program @apply_normal {
    %x = sea.nondet "x" [0] : f32
    %pos = sea.fp.class %x [pnormal] : f32
    sea.assume %pos
    sea.apply @grows_normal(%x : f32)
    %y = sea.fp.add to_nearest_even %x, %x : f32
    %ok = sea.fp.cmp ogt, %y, %x : f32
    sea.assert %ok loc("claim")
    sea.halt
  }
}

// -----
// A false lemma under Yices that the program applies: main unsat, the
// lemma's part sat, the module sat.
sea.lemma @false_used engine "yices" requires {
^bb0(%x: i8):
  %t = sea.const 1 : i1
  sea.yield %t
} body {
^bb0(%x: i8):
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %c = sea.const 10 : i8
  %ok = sea.icmp ult, %x, %c : i8
  sea.yield %ok
}

sea.program @relies {
  %x = sea.nondet "x" [0] : i8
  sea.apply @false_used(%x : i8)
  %c = sea.const 10 : i8
  %ok = sea.icmp ult, %x, %c : i8
  sea.assert %ok loc("claim")
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
