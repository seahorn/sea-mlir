// Lemma modules for utils/check-lemma-split.py (test/VC/lemma-split-oracle.test):
// one module per chunk, z3 only.

// A lemma applying a lemma, a false lemma that no program applies, a
// program that fails the requires of its application, two programs.
// Module: sat (the unused false lemma); program ok's property: unsat.
sea.lemma @rem requires {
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

sea.lemma @bound requires {
^bb0(%x: i8):
  %c = sea.const 100 : i8
  %ok = sea.icmp ult, %x, %c : i8
  sea.yield %ok
} body {
^bb0(%x: i8):
  sea.apply @rem(%x : i8)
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

sea.lemma @unused_false requires {
^bb0(%x: i8):
  %t = sea.const 1 : i1
  sea.yield %t
} body {
^bb0(%x: i8):
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %c = sea.const 200 : i8
  %ok = sea.icmp ult, %x, %c : i8
  sea.yield %ok
}

sea.program @ok {
  %x = sea.nondet "x" [0] : i8
  %c = sea.const 100 : i8
  %small = sea.icmp ult, %x, %c : i8
  sea.assume %small
  sea.apply @bound(%x : i8)
  %c4 = sea.const 4 : i8
  %r = sea.urem %x, %c4 : i8
  %s = sea.add %r, %x : i8
  %c110 = sea.const 110 : i8
  %ok = sea.icmp ult, %s, %c110 : i8
  sea.assert %ok loc("claim")
  sea.halt
}

sea.program @requires_fails {
  %x = sea.nondet "x" [0] : i8
  sea.apply @bound(%x : i8)
  sea.halt
}

// -----
// The same without the false lemma: every part unsat but the program
// whose application's requires fails.
sea.lemma @rem requires {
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

sea.lemma @bound requires {
^bb0(%x: i8):
  %c = sea.const 100 : i8
  %ok = sea.icmp ult, %x, %c : i8
  sea.yield %ok
} body {
^bb0(%x: i8):
  sea.apply @rem(%x : i8)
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

sea.program @ok {
  %x = sea.nondet "x" [0] : i8
  %c = sea.const 100 : i8
  %small = sea.icmp ult, %x, %c : i8
  sea.assume %small
  sea.apply @bound(%x : i8)
  %c4 = sea.const 4 : i8
  %r = sea.urem %x, %c4 : i8
  %s = sea.add %r, %x : i8
  %c110 = sea.const 110 : i8
  %ok = sea.icmp ult, %s, %c110 : i8
  sea.assert %ok loc("claim")
  sea.halt
}

sea.program @requires_fails {
  %x = sea.nondet "x" [0] : i8
  sea.apply @bound(%x : i8)
  sea.halt
}

// -----
// A false lemma that the program applies: main is unsat (it assumes the
// ensures), the lemma's part is sat, and so is the module.
sea.lemma @false_used requires {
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

// -----
// A lemma that does not establish the requires of a lemma it applies
// (lemma.outer.apply.inner.0.requires fails), and one whose guide fails
// while its ensures holds: both parts sat, main unsat.
sea.lemma @inner requires {
^bb0(%x: i8):
  %c = sea.const 50 : i8
  %ok = sea.icmp ult, %x, %c : i8
  sea.yield %ok
} body {
^bb0(%x: i8):
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %c = sea.const 60 : i8
  %ok = sea.icmp ult, %x, %c : i8
  sea.yield %ok
}

sea.lemma @outer requires {
^bb0(%x: i8):
  %c = sea.const 55 : i8
  %ok = sea.icmp ult, %x, %c : i8
  sea.yield %ok
} body {
^bb0(%x: i8):
  sea.apply @inner(%x : i8)
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %c = sea.const 60 : i8
  %ok = sea.icmp ult, %x, %c : i8
  sea.yield %ok
}

sea.lemma @bad_guide requires {
^bb0(%x: i8):
  %t = sea.const 1 : i1
  sea.yield %t
} body {
^bb0(%x: i8):
  %c = sea.const 7 : i8
  %g = sea.icmp ne, %x, %c : i8
  sea.assert %g loc("not7")
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %t = sea.const 1 : i1
  sea.yield %t
}

sea.program @uses {
  %x = sea.nondet "x" [0] : i8
  %c = sea.const 10 : i8
  %small = sea.icmp ult, %x, %c : i8
  sea.assume %small
  sea.apply @outer(%x : i8)
  sea.halt
}

// -----
// A lemma that rests on a false lemma it applies: the inner part is sat,
// the outer part unsat (it assumes the inner ensures), main unsat. The
// outer part's verdict depends on the assumed ensures, so a split that
// drops it is seen per part (the module is sat either way).
sea.lemma @false_inner requires {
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

sea.lemma @on_false requires {
^bb0(%x: i8):
  %t = sea.const 1 : i1
  sea.yield %t
} body {
^bb0(%x: i8):
  sea.apply @false_inner(%x : i8)
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %c = sea.const 20 : i8
  %ok = sea.icmp ult, %x, %c : i8
  sea.yield %ok
}

sea.program @top {
  %x = sea.nondet "x" [0] : i8
  sea.apply @on_false(%x : i8)
  sea.halt
}

// -----
// A false lemma the program applies and a valid one it does not: main
// unsat, the false lemma's part sat. The program rests on false_used, not
// on valid (a manifest naming the other is wrong though the counts match).
sea.lemma @false_used requires {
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

sea.lemma @valid requires {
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

sea.program @relies {
  %x = sea.nondet "x" [0] : i8
  sea.apply @false_used(%x : i8)
  %c = sea.const 10 : i8
  %ok = sea.icmp ult, %x, %c : i8
  sea.assert %ok loc("claim")
  sea.halt
}

// -----
// Two valid lemmas, the program applying one: every part unsat (a split
// that writes one lemma's part for the other is seen by the names).
sea.lemma @v1 requires {
^bb0(%x: i8):
  %t = sea.const 1 : i1
  sea.yield %t
} body {
^bb0(%x: i8):
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %c = sea.const 0 : i8
  %ok = sea.icmp uge, %x, %c : i8
  sea.yield %ok
}

sea.lemma @valid requires {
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

sea.program @relies {
  %x = sea.nondet "x" [0] : i8
  sea.apply @v1(%x : i8)
  %c = sea.const 0 : i8
  %ok = sea.icmp uge, %x, %c : i8
  sea.assert %ok loc("claim")
  sea.halt
}

// -----
// Names that print escaped (a quote, a backslash): the oracle reads them
// as MLIR does, one lemma applying the other.
sea.lemma @"q\22b" requires {
^bb0(%x: i8):
  %t = sea.const 1 : i1
  sea.yield %t
} body {
^bb0(%x: i8):
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %c = sea.const 0 : i8
  %ok = sea.icmp uge, %x, %c : i8
  sea.yield %ok
}

sea.lemma @"s\\t" requires {
^bb0(%x: i8):
  %t = sea.const 1 : i1
  sea.yield %t
} body {
^bb0(%x: i8):
  sea.apply @"q\22b"(%x : i8)
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %c = sea.const 0 : i8
  %ok = sea.icmp uge, %x, %c : i8
  sea.yield %ok
}

sea.program @escaped {
  %x = sea.nondet "x" [0] : i8
  sea.apply @"s\\t"(%x : i8)
  %c = sea.const 0 : i8
  %ok = sea.icmp uge, %x, %c : i8
  sea.assert %ok loc("claim")
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
