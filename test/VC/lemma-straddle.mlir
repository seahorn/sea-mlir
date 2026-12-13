// A guided proof written with lemmas (docs/design/Lemmas.md), at 16 bits so
// that it solves fast: if e = (tau + jj) udiv 3 < N with jj < 5 and
// N <= (2^16 - 1) / 3, then e equals (tau + j) udiv 3 for some j in
// {0, 3, 4}. @divmod_3 and @shift_3_5 are the guides, @straddle_3_5 splits
// the cases (tau + 4 does not wrap / tau + jj does not / it does) and
// applies them; the program applies @straddle_3_5. Every part is unsat,
// each lemma assert a part of its own named lemma.<name>.<label>, and the
// parts of @shift_3_5 run with its z3_params (int-blasting).
// RUN: rm -rf %t.dir
// RUN: sea-vc %s --lower --split-asserts --split-asserts-dir=%t.dir | FileCheck %s
// RUN: %python -c "import json,sys; [print('part', p.get('at_name'), [a for a in p['argv'] if a.startswith('--z3-param')]) for p in json.load(open(sys.argv[1]))['parts']]" %t.dir/manifest.json | FileCheck %s --check-prefix=MAN
// A command-line value of a key the lemma sets is replaced in the lemma's
// parts, not given twice; the other parts keep it (and it leaves
// parts.cfg).
// RUN: rm -rf %t.dir2
// RUN: sea-vc %s --lower --split-asserts --vcgen-only --split-asserts-dir=%t.dir2 --z3-param=smt.bv.solver=0,sat.random_seed=3 > /dev/null
// RUN: %python -c "import json,sys; [print('part', p.get('at_name'), [a for a in p['argv'] if a.startswith('--z3-param')]) for p in json.load(open(sys.argv[1]))['parts']]" %t.dir2/manifest.json | FileCheck %s --check-prefix=MAN2
// RUN: not grep z3-param %t.dir2/parts.cfg
// One part of @straddle_3_5 alone (its first case's ensures, after the
// applications): the answer rests on the lemmas whose obligations the run
// did not check, @straddle_3_5's other parts included.
// RUN: sea-vc %s --lower --split-asserts '--split-asserts-only=part=5' | FileCheck %s --check-prefix=ONLY
//
// Mutants, each caught by the obligation it breaks: a wrong ensures of
// @divmod_3 (remainder < 2), a wrong guide (@shift_3_5 without the carry
// of the remainder), a wrong requires of the program's application
// (jj < 6: the application's requires fails). (Dropping a guide is no
// mutant at 16 bits: z3 proves each case unguided there.)
// RUN: sed 's/%c3r = sea.const 3 : i16/%c3r = sea.const 2 : i16/' %s > %t.m1.mlir
// RUN: sea-vc %t.m1.mlir --lower --split-asserts | FileCheck %s --check-prefix=M1
// RUN: sed 's/%rhs = sea.add %q, %d : i16/%rhs = sea.add %q, %r : i16/' %s > %t.m2.mlir
// RUN: sea-vc %t.m2.mlir --lower --split-asserts | FileCheck %s --check-prefix=M2
// RUN: sed 's/%c5m = sea.const 5 : i16/%c5m = sea.const 6 : i16/' %s > %t.m3.mlir
// RUN: sea-vc %t.m3.mlir --lower --split-asserts | FileCheck %s --check-prefix=M3

// CHECK: lemmas: count=3 applies=1
// CHECK-NOT: result=sat
// CHECK-DAG: name=lemma.divmod_3.ensures {{.*}}result=unsat
// CHECK-DAG: name=lemma.shift_3_5.ensures {{.*}}result=unsat
// CHECK-DAG: name=lemma.straddle_3_5.ensures {{.*}}result=unsat
// CHECK-NOT: result=sat
// CHECK: result: unsat

// MAN-DAG: part lemma.shift_3_5.ensures ['--z3-param=sat.smt=true', '--z3-param=smt.bv.solver=2']
// MAN-DAG: part lemma.straddle_3_5.ensures []

// MAN2-DAG: part lemma.shift_3_5.ensures ['--z3-param=sat.random_seed=3', '--z3-param=sat.smt=true', '--z3-param=smt.bv.solver=2']
// MAN2-DAG: part lemma.straddle_3_5.ensures ['--z3-param=smt.bv.solver=0', '--z3-param=sat.random_seed=3']

// ONLY: name=lemma.straddle_3_5.ensures {{.*}}result=unsat
// ONLY: split-asserts.under: earlier-asserts,lemma.divmod_3,lemma.shift_3_5,lemma.straddle_3_5{{$}}
// ONLY: result: unsat

// M1: name=lemma.divmod_3.ensures {{.*}}result=sat
// M1: result: sat
// M2: name=lemma.shift_3_5.ensures {{.*}}result=sat
// M2: result: sat
// M3: name=apply.straddle_3_5.0.requires {{.*}}result=sat
// M3: result: sat

// t == 3 * (t udiv 3) + t urem 3 and t urem 3 < 3
sea.lemma @divmod_3 requires {
^bb0(%t: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%t: i16):
  sea.lemma.end
} ensures {
^bb0(%t: i16):
  %c3 = sea.const 3 : i16
  %c3r = sea.const 3 : i16
  %q = sea.udiv %t, %c3 : i16
  %r = sea.urem %t, %c3 : i16
  %m = sea.mul %c3, %q : i16
  %s = sea.add %m, %r : i16
  %e = sea.icmp eq, %t, %s : i16
  %lt = sea.icmp ult, %r, %c3r : i16
  %ok = sea.and %e, %lt : i1
  sea.yield %ok
}

// j < 5 and t + j does not wrap =>
//   (t + j) udiv 3 == t udiv 3 + (t urem 3 + j) udiv 3
sea.lemma @shift_3_5 z3_params ["sat.smt=true", "smt.bv.solver=2"] requires {
^bb0(%t: i16, %j: i16):
  %c5 = sea.const 5 : i16
  %s = sea.add %t, %j : i16
  %nw = sea.icmp uge, %s, %t : i16
  %lt = sea.icmp ult, %j, %c5 : i16
  %ok = sea.and %nw, %lt : i1
  sea.yield %ok
} body {
^bb0(%t: i16, %j: i16):
  sea.apply @divmod_3(%t : i16)
  sea.lemma.end
} ensures {
^bb0(%t: i16, %j: i16):
  %c3 = sea.const 3 : i16
  %s = sea.add %t, %j : i16
  %l = sea.udiv %s, %c3 : i16
  %q = sea.udiv %t, %c3 : i16
  %r = sea.urem %t, %c3 : i16
  %rj = sea.add %r, %j : i16
  %d = sea.udiv %rj, %c3 : i16
  %rhs = sea.add %q, %d : i16
  %ok = sea.icmp eq, %l, %rhs : i16
  sea.yield %ok
}

sea.lemma @straddle_3_5 requires {
^bb0(%tau: i16, %jj: i16, %n: i16):
  %c3 = sea.const 3 : i16
  %c5 = sea.const 5 : i16
  %cm = sea.const 21845 : i16
  %a = sea.icmp ule, %n, %cm : i16
  %b = sea.icmp ult, %jj, %c5 : i16
  %x = sea.add %tau, %jj : i16
  %e = sea.udiv %x, %c3 : i16
  %c = sea.icmp ult, %e, %n : i16
  %ab = sea.and %a, %b : i1
  %ok = sea.and %ab, %c : i1
  sea.yield %ok
} body {
^bb0(%tau: i16, %jj: i16, %n: i16):
  %c4 = sea.const 4 : i16
  %top = sea.add %tau, %c4 : i16
  %full = sea.icmp uge, %top, %tau : i16
  sea.cond_br %full, ^nowrap, ^edge
^nowrap:
  %c0 = sea.const 0 : i16
  %c3 = sea.const 3 : i16
  sea.apply @divmod_3(%tau : i16)
  sea.apply @shift_3_5(%tau, %jj : i16, i16)
  sea.apply @shift_3_5(%tau, %c0 : i16, i16)
  sea.apply @shift_3_5(%tau, %c3 : i16, i16)
  sea.apply @shift_3_5(%tau, %c4 : i16, i16)
  sea.lemma.end
^edge:
  %x = sea.add %tau, %jj : i16
  %part = sea.icmp uge, %x, %tau : i16
  sea.cond_br %part, ^top, ^wrap
^top:
  sea.lemma.end
^wrap:
  sea.lemma.end
} ensures {
^bb0(%tau: i16, %jj: i16, %n: i16):
  %c0 = sea.const 0 : i16
  %c3 = sea.const 3 : i16
  %c4 = sea.const 4 : i16
  %x = sea.add %tau, %jj : i16
  %e = sea.udiv %x, %c3 : i16
  %x0 = sea.add %tau, %c0 : i16
  %e0 = sea.udiv %x0, %c3 : i16
  %x3 = sea.add %tau, %c3 : i16
  %e3 = sea.udiv %x3, %c3 : i16
  %x4 = sea.add %tau, %c4 : i16
  %e4 = sea.udiv %x4, %c3 : i16
  %q0 = sea.icmp eq, %e, %e0 : i16
  %q3 = sea.icmp eq, %e, %e3 : i16
  %q4 = sea.icmp eq, %e, %e4 : i16
  %o = sea.or %q0, %q3 : i1
  %ok = sea.or %o, %q4 : i1
  sea.yield %ok
}

sea.program @main {
  %tau = sea.nondet "tau" [0] : i16
  %jj = sea.nondet "jj" [1] : i16
  %n = sea.nondet "N" [2] : i16
  %c3 = sea.const 3 : i16
  %c5m = sea.const 5 : i16
  %cm = sea.const 21845 : i16
  %a = sea.icmp ule, %n, %cm : i16
  sea.assume %a
  %b = sea.icmp ult, %jj, %c5m : i16
  sea.assume %b
  %x = sea.add %tau, %jj : i16
  %e = sea.udiv %x, %c3 : i16
  %c = sea.icmp ult, %e, %n : i16
  sea.assume %c
  sea.apply @straddle_3_5(%tau, %jj, %n : i16, i16, i16)
  // the claim the program needs, which the lemma's ensures gives
  %c0 = sea.const 0 : i16
  %c4 = sea.const 4 : i16
  %e0 = sea.udiv %tau, %c3 : i16
  %x3 = sea.add %tau, %c3 : i16
  %e3 = sea.udiv %x3, %c3 : i16
  %x4 = sea.add %tau, %c4 : i16
  %e4 = sea.udiv %x4, %c3 : i16
  %q0 = sea.icmp eq, %e, %e0 : i16
  %q3 = sea.icmp eq, %e, %e3 : i16
  %q4 = sea.icmp eq, %e, %e4 : i16
  %o = sea.or %q0, %q3 : i1
  %ok = sea.or %o, %q4 : i1
  sea.assert %ok loc("claim")
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
