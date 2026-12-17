// RUN: sea-vc %s --program=alone --lower --z3-param=smt.bv.solver=0,sat.random_seed=3 2>&1 | FileCheck %s --check-prefix=ALONE
// RUN: sea-vc %s --program=own --lower --z3-param=smt.bv.solver=0 2>&1 | FileCheck %s --check-prefix=OWN
// RUN: sea-vc %s --program=applies --lower --z3-param=smt.bv.solver=0 2>&1 | FileCheck %s --check-prefix=APPLIES
// RUN: %if yices %{ sea-vc %s --program=alone --lower --solver=yices 2>&1 | FileCheck %s --check-prefix=YICES %}

// A lemma's z3_params in one query (docs/design/LemmaJobs.md, D10): when
// every assert of the program belongs to one lemma (@alone: its own code
// has none, so the query is the obligation of @rem), the lemma's
// parameters apply, merged with --z3-param (the lemma's keys win), and no
// warning fires. With an assert of the program's own (@own) the command
// line's options stand and the parameters are unused, as before. Under a
// solver that is not z3 they have no effect.

// ALONE-NOT: lemma.z3-params-unused
// ALONE-DAG: solver.z3-param: sat.random_seed=3
// ALONE-DAG: solver.z3-param: smt.bv.solver=2
// ALONE-NOT: smt.bv.solver=0
// ALONE: result: unsat

// OWN: [lemma.z3-params-unused]
// OWN: solver.z3-param: smt.bv.solver=0
// OWN-NOT: smt.bv.solver=2
// OWN: result: unsat

// APPLIES: [lemma.z3-params-unused]
// APPLIES: solver.z3-param: smt.bv.solver=0
// APPLIES-NOT: smt.bv.solver=2
// APPLIES: result: unsat

// YICES: [lemma.z3-params-ignored]
// YICES: result: unsat

sea.lemma @rem z3_params ["smt.bv.solver=2"] requires {
^bb0(%x: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%x: i8):
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %c3 = sea.const 3 : i8
  %r = sea.urem %x, %c3 : i8
  %ok = sea.icmp ult, %r, %c3 : i8
  sea.yield %ok
}

sea.program @alone {
  sea.halt
}

// applies the lemma and has an assert of its own: the query is not the
// lemma's, so its parameters do not apply (D10)
sea.program @applies {
  %x = sea.nondet "x" [0] : i8
  sea.apply @rem(%x : i8)
  %c1 = sea.const 1 : i8
  %y = sea.add %x, %c1 : i8
  %b = sea.icmp ne, %y, %x : i8
  sea.assert %b loc("own")
  sea.halt
}

sea.program @own {
  %x = sea.nondet "x" [0] : i8
  %c1 = sea.const 1 : i8
  %y = sea.add %x, %c1 : i8
  %b = sea.icmp ne, %y, %x : i8
  sea.assert %b loc("own")
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
