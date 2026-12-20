// Only a lowering marks an obligation assert (sea.lemma), and it lists the
// lemmas whose branch it built in sea.lemma_obligations
// (docs/design/Lemmas.md, "Lowering"). sea-vc refuses a mark its program
// does not list: such a mark would leave the lemma out of
// assume.lemma-obligations while no assert of its obligation is checked.
//
// The parts as sea-split-lemmas writes them: main rests on @inc, the part
// lemma.inc checks inc and rests on @pos.
// RUN: sea-opt %s --mlir-print-debuginfo --sea-split-lemmas=which=main -o %t.main.mlir
// RUN: sea-opt %s --mlir-print-debuginfo --sea-split-lemmas=which=lemma.inc -o %t.inc.mlir
// RUN: FileCheck %s --check-prefix=PART < %t.inc.mlir
// RUN: sea-vc %t.main.mlir --lower | FileCheck %s --check-prefixes=REST,UNSAT
// RUN: sea-vc %t.inc.mlir --lower | FileCheck %s --check-prefixes=REST,UNSAT
// The module, and the module lowered by sea-opt: one run checks every
// obligation.
// RUN: sea-vc %s --lower | FileCheck %s --check-prefixes=NOREST,UNSAT
// RUN: sea-opt %s --mlir-print-debuginfo --sea-lower-lemmas -o %t.low.mlir
// RUN: FileCheck %s --check-prefix=LOW < %t.low.mlir
// RUN: sea-vc %t.low.mlir --lower | FileCheck %s --check-prefixes=NOREST,UNSAT
//
// A mark added to main's program assert, naming the lemma main rests on.
// RUN: sed 's/sea.assert \(%[0-9]*\) loc/sea.assert \1 {sea.lemma = "inc"} loc/' %t.main.mlir > %t.main.forged.mlir
// RUN: grep -q 'sea.lemma = "inc"' %t.main.forged.mlir
// RUN: not sea-vc %t.main.forged.mlir --lower 2>&1 | FileCheck %s --check-prefix=FORGED
// The part lemma.inc with one of inc's asserts marked as pos's.
// RUN: awk '!done && sub(/sea.lemma = "inc"/, "sea.lemma = \"pos\"") { done = 1 } 1' %t.inc.mlir > %t.inc.forged.mlir
// RUN: grep -q 'sea.lemma = "pos"' %t.inc.forged.mlir
// RUN: not sea-vc %t.inc.forged.mlir --lower 2>&1 | FileCheck %s --check-prefix=FORGED-POS
// An engine or z3_params without sea.lemma on main's program assert: the
// lowering sets them only next to sea.lemma; ignored, they would give a
// non-obligation the lemma's solver or parameters.
// RUN: sed 's/sea.assert \(%[0-9]*\) loc/sea.assert \1 {sea.lemma_engine = "z3"} loc/' %t.main.mlir > %t.main.engine.mlir
// RUN: grep -q 'sea.lemma_engine' %t.main.engine.mlir
// RUN: not sea-vc %t.main.engine.mlir --lower 2>&1 | FileCheck %s --check-prefix=ENGINE
// RUN: sed 's/sea.assert \(%[0-9]*\) loc/sea.assert \1 {sea.lemma_z3_params = ["smt.arith.solver=2"]} loc/' %t.main.mlir > %t.main.params.mlir
// RUN: grep -q 'sea.lemma_z3_params' %t.main.params.mlir
// RUN: not sea-vc %t.main.params.mlir --lower 2>&1 | FileCheck %s --check-prefix=PARAMS

// A program with sea.lemmas and a marked assert but without
// sea.lemma_obligations (no lemma ops left): the module as an older sea-opt
// lowered it.
// RUN: sed 's/sea.lemma_obligations = \["pos", "inc"\], //' %t.low.mlir > %t.old.mlir
// RUN: not grep -q 'sea.lemma_obligations' %t.old.mlir
// RUN: not sea-vc %t.old.mlir --lower 2>&1 | FileCheck %s --check-prefix=OLD
// Two programs, one listing its marks and one not: the second is refused.
// RUN: awk '/^  sea.program @main/ {p=1} p {buf = buf $0 "\n"} {print} /^  } loc\(#loc1\)/ {p=0; c=buf; sub(/@main/, "@other", c); sub(/sea.lemma_obligations = \["pos", "inc"\], /, "", c); printf "\x25s", c}' %t.low.mlir > %t.two.mlir
// RUN: grep -c 'sea.lemma_obligations' %t.two.mlir | FileCheck %s --check-prefix=ONE
// RUN: not sea-vc %t.two.mlir --lower 2>&1 | FileCheck %s --check-prefix=OLD

// PART: sea.program @lemma.inc attributes {sea.lemma_obligations = ["inc"], sea.lemmas = ["inc", "pos"]}
// LOW: sea.program @main attributes {sea.lemma_obligations = ["pos", "inc"], sea.lemmas = ["pos", "inc"]}

// REST: assume.lemma-obligations: lemmas=1{{$}}
// NOREST-NOT: assume.lemma-obligations
// UNSAT: result: unsat

// FORGED: a sea.assert with sea.lemma = inc that no lowering of lemmas made {{.*}}[lemma.obligation-forged]
// FORGED-NOT: assume.lemma-obligations
// FORGED-NOT: result:
// FORGED-POS: a sea.assert with sea.lemma = pos that no lowering of lemmas made {{.*}}[lemma.obligation-forged]
// FORGED-POS-NOT: result:

// ENGINE: a sea.assert with sea.lemma_engine but no sea.lemma{{.*}}[lemma.obligation-forged]
// ENGINE-NOT: result:
// PARAMS: a sea.assert with sea.lemma_z3_params but no sea.lemma{{.*}}[lemma.obligation-forged]
// PARAMS-NOT: result:

// OLD: a sea.assert with sea.lemma = {{pos|inc}} that no lowering of lemmas made {{.*}}lower or split it again with this one{{.*}}[lemma.obligation-forged]
// OLD-NOT: result:
// ONE: 1

// x < 100 -> x + 1 != 0
sea.lemma @pos requires {
^bb0(%x: i8):
  %c = sea.const 100 : i8
  %ok = sea.icmp ult, %x, %c : i8
  sea.yield %ok
} body {
^bb0(%x: i8):
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %c1 = sea.const 1 : i8
  %y = sea.add %x, %c1 : i8
  %c0 = sea.const 0 : i8
  %ok = sea.icmp ne, %y, %c0 : i8
  sea.yield %ok
}

// x < 50 -> x + 1 < 51, through pos
sea.lemma @inc requires {
^bb0(%x: i8):
  %c = sea.const 50 : i8
  %ok = sea.icmp ult, %x, %c : i8
  sea.yield %ok
} body {
^bb0(%x: i8):
  sea.apply @pos(%x : i8)
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %c1 = sea.const 1 : i8
  %y = sea.add %x, %c1 : i8
  %c = sea.const 51 : i8
  %ok = sea.icmp ult, %y, %c : i8
  sea.yield %ok
}

sea.program @main {
  %x = sea.nondet "x" [0] : i8
  %c = sea.const 50 : i8
  %small = sea.icmp ult, %x, %c : i8
  sea.assume %small
  sea.apply @inc(%x : i8)
  %c1 = sea.const 1 : i8
  %y = sea.add %x, %c1 : i8
  %c60 = sea.const 60 : i8
  %ok = sea.icmp ult, %y, %c60 : i8
  sea.assert %ok loc("claim")
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
