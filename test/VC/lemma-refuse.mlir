// sea-vc and lemmas (docs/design/Lemmas.md, "sea-vc"): --check-inb,
// --check-align, --check-ptr-index and --recover-asserts refuse a module
// with lemmas (lemma.job, before the job's own preconditions: the program
// here is not abstract, which --check-inb needs); --reach runs, its
// unreachable answers resting on the obligations (assume.lemma-obligations;
// the ensures here folds to true, a site listed with --reach-keep-sites,
// test/VC/lemma-reach.mlir has the rest); without --lower
// it is lemma.lower; a lemma's z3_params are reported unused in the one-query
// mode and with another solver; a cyclic apply graph is refused by the
// verifier (lemma.cycle).
// RUN: not sea-vc %s --lower --check-align 2>&1 | FileCheck %s --check-prefix=JOB
// RUN: sea-vc %s --lower --reach --reach-keep-sites 2>&1 | FileCheck %s --check-prefix=REACH
// RUN: not sea-vc %s --lower --check-ptr-index 2>&1 | FileCheck %s --check-prefix=JOB
// RUN: not sea-vc %s --lower --check-inb --seam --ackermannize=off 2>&1 | FileCheck %s --check-prefix=JOB
// RUN: not sea-vc %s --lower --recover-asserts 2>&1 | FileCheck %s --check-prefix=RECOVER
// RUN: not sea-vc %s 2>&1 | FileCheck %s --check-prefix=NOLOWER
// RUN: sea-vc %s --lower 2>&1 | FileCheck %s --check-prefix=UNUSED
// RUN: %if yices %{ sea-vc %s --lower --split-asserts --solver=yices 2>&1 | FileCheck %s --check-prefix=IGNORED %}
// RUN: sea-vc %s --lower --split-asserts 2>&1 | FileCheck %s --check-prefix=SPLIT
// RUN: sed 's/sea.lemma.end \/\/ END/sea.apply @l(%%x : i8)\n  sea.lemma.end/' %s > %t.cycle.mlir
// RUN: not sea-vc %t.cycle.mlir --lower 2>&1 | FileCheck %s --check-prefix=CYCLE

// JOB: with lemmas: the job does not check the lemmas' obligations{{.*}}[lemma.job]
// RECOVER: --recover-asserts with lemmas: {{.*}}[lemma.job]
// REACH-NOT: lemma.job
// REACH: assume.lemma-obligations: lemmas=1
// REACH: reach: {{.*}} reachable {{.*}} name=lemma.l.ensures
// REACH: reach.summary:
// NOLOWER: the input has lemmas: they need --lower{{.*}}[lemma.lower]
// UNUSED: [lemma.z3-params-unused]
// UNUSED: result: unsat
// IGNORED: [lemma.z3-params-ignored]
// SPLIT-NOT: lemma.z3-params
// SPLIT: result: unsat
// CYCLE: lemma.cycle

sea.lemma @l z3_params ["smt.bv.solver=2"] requires {
^bb0(%x: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%x: i8):
  sea.lemma.end // END
} ensures {
^bb0(%x: i8):
  %ok = sea.icmp eq, %x, %x : i8
  sea.yield %ok
}

sea.program @main {
  %x = sea.nondet "x" [0] : i8
  sea.apply @l(%x : i8)
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
