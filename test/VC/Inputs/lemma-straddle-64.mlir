// The guided proof of test/VC/lemma-straddle.mlir at 64 bits (the size
// the fact is needed at; docs/design/Lemmas.md). Not run by the test
// suite: its parts take seconds each (the remainder and shift lemmas the
// longest).
//   sea-vc lemma-straddle-64.mlir --lower --split-asserts
// Expected: every part unsat, result: unsat.

// t == 3 * (t udiv 3) + t urem 3 and t urem 3 < 3
sea.lemma @divmod_3 requires {
^bb0(%t: i64):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%t: i64):
  sea.lemma.end
} ensures {
^bb0(%t: i64):
  %c3 = sea.const 3 : i64
  %c3r = sea.const 3 : i64
  %q = sea.udiv %t, %c3 : i64
  %r = sea.urem %t, %c3 : i64
  %m = sea.mul %c3, %q : i64
  %s = sea.add %m, %r : i64
  %e = sea.icmp eq, %t, %s : i64
  %lt = sea.icmp ult, %r, %c3r : i64
  %ok = sea.and %e, %lt : i1
  sea.yield %ok
}

// j < 5 and t + j does not wrap =>
//   (t + j) udiv 3 == t udiv 3 + (t urem 3 + j) udiv 3
sea.lemma @shift_3_5 z3_params ["sat.smt=true", "smt.bv.solver=2"] requires {
^bb0(%t: i64, %j: i64):
  %c5 = sea.const 5 : i64
  %s = sea.add %t, %j : i64
  %nw = sea.icmp uge, %s, %t : i64
  %lt = sea.icmp ult, %j, %c5 : i64
  %ok = sea.and %nw, %lt : i1
  sea.yield %ok
} body {
^bb0(%t: i64, %j: i64):
  sea.apply @divmod_3(%t : i64)
  sea.lemma.end
} ensures {
^bb0(%t: i64, %j: i64):
  %c3 = sea.const 3 : i64
  %s = sea.add %t, %j : i64
  %l = sea.udiv %s, %c3 : i64
  %q = sea.udiv %t, %c3 : i64
  %r = sea.urem %t, %c3 : i64
  %rj = sea.add %r, %j : i64
  %d = sea.udiv %rj, %c3 : i64
  %rhs = sea.add %q, %d : i64
  %ok = sea.icmp eq, %l, %rhs : i64
  sea.yield %ok
}

sea.lemma @straddle_3_5 requires {
^bb0(%tau: i64, %jj: i64, %n: i64):
  %c3 = sea.const 3 : i64
  %c5 = sea.const 5 : i64
  %cm = sea.const 6148914691236517205 : i64
  %a = sea.icmp ule, %n, %cm : i64
  %b = sea.icmp ult, %jj, %c5 : i64
  %x = sea.add %tau, %jj : i64
  %e = sea.udiv %x, %c3 : i64
  %c = sea.icmp ult, %e, %n : i64
  %ab = sea.and %a, %b : i1
  %ok = sea.and %ab, %c : i1
  sea.yield %ok
} body {
^bb0(%tau: i64, %jj: i64, %n: i64):
  %c4 = sea.const 4 : i64
  %top = sea.add %tau, %c4 : i64
  %full = sea.icmp uge, %top, %tau : i64
  sea.cond_br %full, ^nowrap, ^edge
^nowrap:
  %c0 = sea.const 0 : i64
  %c3 = sea.const 3 : i64
  sea.apply @divmod_3(%tau : i64)
  sea.apply @shift_3_5(%tau, %jj : i64, i64)
  sea.apply @shift_3_5(%tau, %c0 : i64, i64)
  sea.apply @shift_3_5(%tau, %c3 : i64, i64)
  sea.apply @shift_3_5(%tau, %c4 : i64, i64)
  sea.lemma.end
^edge:
  %x = sea.add %tau, %jj : i64
  %part = sea.icmp uge, %x, %tau : i64
  sea.cond_br %part, ^top, ^wrap
^top:
  sea.lemma.end
^wrap:
  sea.lemma.end
} ensures {
^bb0(%tau: i64, %jj: i64, %n: i64):
  %c0 = sea.const 0 : i64
  %c3 = sea.const 3 : i64
  %c4 = sea.const 4 : i64
  %x = sea.add %tau, %jj : i64
  %e = sea.udiv %x, %c3 : i64
  %x0 = sea.add %tau, %c0 : i64
  %e0 = sea.udiv %x0, %c3 : i64
  %x3 = sea.add %tau, %c3 : i64
  %e3 = sea.udiv %x3, %c3 : i64
  %x4 = sea.add %tau, %c4 : i64
  %e4 = sea.udiv %x4, %c3 : i64
  %q0 = sea.icmp eq, %e, %e0 : i64
  %q3 = sea.icmp eq, %e, %e3 : i64
  %q4 = sea.icmp eq, %e, %e4 : i64
  %o = sea.or %q0, %q3 : i1
  %ok = sea.or %o, %q4 : i1
  sea.yield %ok
}

sea.program @main {
  %tau = sea.nondet "tau" [0] : i64
  %jj = sea.nondet "jj" [1] : i64
  %n = sea.nondet "N" [2] : i64
  %c3 = sea.const 3 : i64
  %c5m = sea.const 5 : i64
  %cm = sea.const 6148914691236517205 : i64
  %a = sea.icmp ule, %n, %cm : i64
  sea.assume %a
  %b = sea.icmp ult, %jj, %c5m : i64
  sea.assume %b
  %x = sea.add %tau, %jj : i64
  %e = sea.udiv %x, %c3 : i64
  %c = sea.icmp ult, %e, %n : i64
  sea.assume %c
  sea.apply @straddle_3_5(%tau, %jj, %n : i64, i64, i64)
  // the claim the program needs, which the lemma's ensures gives
  %c0 = sea.const 0 : i64
  %c4 = sea.const 4 : i64
  %e0 = sea.udiv %tau, %c3 : i64
  %x3 = sea.add %tau, %c3 : i64
  %e3 = sea.udiv %x3, %c3 : i64
  %x4 = sea.add %tau, %c4 : i64
  %e4 = sea.udiv %x4, %c3 : i64
  %q0 = sea.icmp eq, %e, %e0 : i64
  %q3 = sea.icmp eq, %e, %e3 : i64
  %q4 = sea.icmp eq, %e, %e4 : i64
  %o = sea.or %q0, %q3 : i1
  %ok = sea.or %o, %q4 : i1
  sea.assert %ok loc("claim")
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
