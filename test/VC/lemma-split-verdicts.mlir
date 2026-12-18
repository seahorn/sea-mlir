// RUN: sea-opt %s --sea-split-lemmas='which=list manifest=%t.json' -o /dev/null
// RUN: FileCheck %s --check-prefix=LIST < %t.json
// RUN: sea-opt %s --mlir-print-debuginfo --sea-split-lemmas=which=main -o %t.main.mlir
// RUN: sea-opt %s --mlir-print-debuginfo --sea-split-lemmas=which=lemma.rem -o %t.rem.mlir
// RUN: sea-opt %s --mlir-print-debuginfo --sea-split-lemmas=which=lemma.mod -o %t.mod.mlir
// RUN: sea-opt %s --mlir-print-debuginfo --sea-split-lemmas=which=lemma.bad -o %t.bad.mlir
//
// The module, program safe: sat (the unused false lemma bad); its parts:
// main unsat (resting on mod), rem and mod unsat, bad sat.
// RUN: sea-vc %s --lower --program=safe | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %t.main.mlir --lower --program=safe | FileCheck %s --check-prefixes=UNSAT,REST1
// RUN: sea-vc %t.rem.mlir --lower | FileCheck %s --check-prefixes=UNSAT,REST0
// RUN: sea-vc %t.mod.mlir --lower | FileCheck %s --check-prefixes=UNSAT,REST1
// RUN: sea-vc %t.bad.mlir --lower | FileCheck %s --check-prefixes=SAT,BADCEX
//
// Program breaks fails the requires of its application: sat in the module
// and in main, whatever the lemmas.
// RUN: sea-vc %s --lower --program=breaks | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %t.main.mlir --lower --program=breaks | FileCheck %s --check-prefixes=SAT,BREAKCEX
//
// Without the false lemma: the module's program safe is unsat, and so is
// every part.
// RUN: sed '/^\/\/ BAD-BEGIN/,/^\/\/ BAD-END/d' %s > %t.ok.mlir
// RUN: sea-vc %t.ok.mlir --lower --program=safe | FileCheck %s --check-prefix=UNSAT
// RUN: sea-opt %t.ok.mlir --mlir-print-debuginfo --sea-split-lemmas=which=main -o %t.ok.main.mlir
// RUN: sea-vc %t.ok.main.mlir --lower --program=safe | FileCheck %s --check-prefixes=UNSAT,REST1
// RUN: sea-opt %t.ok.mlir --mlir-print-debuginfo --sea-split-lemmas=which=lemma.mod | sea-vc - --lower | FileCheck %s --check-prefix=UNSAT
// RUN: sea-opt %t.ok.mlir --mlir-print-debuginfo --sea-split-lemmas=which=lemma.rem | sea-vc - --lower | FileCheck %s --check-prefix=UNSAT
//
// A lemma part under --split-asserts: one part per guide, application
// requires and ensures; the applied lemma's obligation is named in under=.
// RUN: sea-vc %t.mod.mlir --lower --split-asserts | FileCheck %s --check-prefix=SPLIT

// The split by lemma (docs/design/LemmaJobs.md, section 3): sea-vc --lower
// on the module is sat iff some part is sat, unsat iff every part is. A
// part's unsat rests on the lemmas it applies (rests_on), which their own
// parts prove: assume.lemma-obligations counts them, and only them.

// LIST: "name": "breaks",
// LIST-NEXT: "rests_on": [
// LIST-NEXT: "lemma.mod"
// LIST-NEXT: ]
// LIST: "rests_on": [
// LIST-NEXT: "lemma.mod"
// LIST-NEXT: ],
// LIST-NEXT: "role": "main"
// LIST: "lemma": "mod",
// LIST-NEXT: "program": "lemma.mod",
// LIST-NEXT: "rests_on": [
// LIST-NEXT: "lemma.rem"
// LIST-NEXT: ],
// LIST-NEXT: "role": "lemma.mod"

// REST0-NOT: assume.lemma-obligations
// REST1: assume.lemma-obligations: lemmas=1{{$}}
// BADCEX: replay: assert-op: {{.*}}name=lemma.bad.ensures
// BREAKCEX: replay: assert-op: {{.*}}name=apply.mod.1.requires
// SAT: result: sat
// UNSAT: result: unsat

// SPLIT-DAG: name=lemma.mod.apply.rem.0.requires {{.*}}result=unsat
// SPLIT-DAG: name=lemma.mod.small {{.*}}result=unsat
// SPLIT-DAG: name=lemma.mod.ensures {{.*}}result=unsat
// SPLIT: assume.lemma-obligations: lemmas=1{{$}}
// SPLIT: split-asserts.under: lemma-obligations
// SPLIT: result: unsat

// x urem 3 < 3
sea.lemma @rem requires {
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

// x < 100 -> (x urem 3) + x < 103, through rem
sea.lemma @mod requires {
^bb0(%x: i8):
  %c = sea.const 100 : i8
  %ok = sea.icmp ult, %x, %c : i8
  sea.yield %ok
} body {
^bb0(%x: i8):
  sea.apply @rem(%x : i8)
  %c = sea.const 100 : i8
  %s = sea.icmp ult, %x, %c : i8
  sea.assert %s loc("small")
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %c3 = sea.const 3 : i8
  %r = sea.urem %x, %c3 : i8
  %s = sea.add %r, %x : i8
  %c = sea.const 103 : i8
  %ok = sea.icmp ult, %s, %c : i8
  sea.yield %ok
}

// BAD-BEGIN false: x < 128 does not hold for every x
sea.lemma @bad requires {
^bb0(%x: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%x: i8):
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %c = sea.const 128 : i8
  %ok = sea.icmp ult, %x, %c : i8
  sea.yield %ok
}
// BAD-END

sea.program @safe {
  %x = sea.nondet "x" [0] : i8
  %c = sea.const 100 : i8
  %small = sea.icmp ult, %x, %c : i8
  sea.assume %small
  sea.apply @mod(%x : i8)
  %c3 = sea.const 3 : i8
  %r = sea.urem %x, %c3 : i8
  %s = sea.add %r, %x : i8
  %c110 = sea.const 110 : i8
  %ok = sea.icmp ult, %s, %c110 : i8
  sea.assert %ok loc("claim")
  sea.halt
}

sea.program @breaks {
  %x = sea.nondet "x" [0] : i8
  %c = sea.const 100 : i8
  %small = sea.icmp ult, %x, %c : i8
  sea.assume %small
  sea.apply @mod(%x : i8)
  %c50 = sea.const 50 : i8
  %y = sea.add %x, %c50 : i8
  sea.apply @mod(%y : i8)
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
