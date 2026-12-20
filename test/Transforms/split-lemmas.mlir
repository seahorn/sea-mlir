// RUN: sea-opt %s --sea-split-lemmas='which=list manifest=%t.json' -o /dev/null
// RUN: FileCheck %s --check-prefix=LIST < %t.json
// RUN: sea-opt %s --sea-split-lemmas='which=list manifest=-' -o %t.unchanged.mlir | FileCheck %s --check-prefix=LIST
// RUN: sea-opt %s -o %t.plain.mlir
// RUN: cmp %t.plain.mlir %t.unchanged.mlir
// RUN: sea-opt %s --mlir-print-debuginfo --mlir-print-local-scope --sea-split-lemmas=which=main | FileCheck %s --check-prefix=MAIN
// RUN: sea-opt %s --mlir-print-debuginfo --mlir-print-local-scope --sea-split-lemmas=which=lemma.g | FileCheck %s --check-prefix=LG
// RUN: sea-opt %s --mlir-print-debuginfo --mlir-print-local-scope --sea-split-lemmas=which=lemma.f | FileCheck %s --check-prefix=LF
// RUN: sea-opt %s --emit-bytecode --sea-split-lemmas=which=lemma.g | sea-opt - --mlir-print-debuginfo --mlir-print-local-scope | FileCheck %s --check-prefix=LG
//
// Round trip: a part reads back to the same bytes.
// RUN: sea-opt %s --mlir-print-debuginfo --sea-split-lemmas=which=main -o %t.main.mlir
// RUN: sea-opt %t.main.mlir --mlir-print-debuginfo -o %t.main.rt.mlir
// RUN: cmp %t.main.mlir %t.main.rt.mlir
// RUN: sea-opt %s --mlir-print-debuginfo --sea-split-lemmas=which=lemma.g -o %t.g.mlir
// RUN: sea-opt %t.g.mlir --mlir-print-debuginfo -o %t.g.rt.mlir
// RUN: cmp %t.g.mlir %t.g.rt.mlir
//
// A lemma part does not depend on the programs: a change of a program
// below the lemma's text leaves its bytes; main's change.
// RUN: cat %s | sea-opt - --mlir-print-debuginfo --sea-split-lemmas=which=lemma.g -o %t.g1.mlir
// RUN: sed 's/sea.const 7 : i8/sea.const 9 : i8/' %s | sea-opt - --mlir-print-debuginfo --sea-split-lemmas=which=lemma.g -o %t.g2.mlir
// RUN: cmp %t.g1.mlir %t.g2.mlir
// RUN: cat %s | sea-opt - --mlir-print-debuginfo --sea-split-lemmas=which=main -o %t.m1.mlir
// RUN: sed 's/sea.const 7 : i8/sea.const 9 : i8/' %s | sea-opt - --mlir-print-debuginfo --sea-split-lemmas=which=main -o %t.m2.mlir
// RUN: not cmp -s %t.m1.mlir %t.m2.mlir

// sea-split-lemmas (docs/design/LemmaJobs.md, section 4). which=list: the
// manifest, main first, then one part per lemma in module order, each
// with the roles of the lemmas it applies directly (rests_on; main: per
// program and their union), the lemma's engine and z3_params when it has
// them. which=main: each program's applications assert requires / assume
// ensures (named as sea-lower-lemmas names them), sea.lemmas the lemmas
// the program applies (none: no attribute), no lemma and no obligation
// branch; the macros stay. which=lemma.<L>: the module attributes, the
// macros L's part reaches (through the requires / ensures of the lemmas it
// applies and through calls; declarations too), and one program
// lemma.<L>, L's obligation branch with sites from 0 and no selector,
// sea.lemmas L and the lemmas it applies.

// LIST:      "format": "sea-split-lemmas",
// LIST-NEXT: "lemmas": 3,
// LIST-NEXT: "parts": [
// LIST-NEXT:   {
// LIST-NEXT:     "programs": [
// LIST-NEXT:       {
// LIST-NEXT:         "name": "main",
// LIST-NEXT:         "rests_on": [
// LIST-NEXT:           "lemma.g"
// LIST-NEXT:         ]
// LIST-NEXT:       },
// LIST-NEXT:       {
// LIST-NEXT:         "name": "other",
// LIST-NEXT:         "rests_on": []
// LIST-NEXT:       }
// LIST-NEXT:     ],
// LIST-NEXT:     "rests_on": [
// LIST-NEXT:       "lemma.g"
// LIST-NEXT:     ],
// LIST-NEXT:     "role": "main"
// LIST-NEXT:   },
// LIST-NEXT:   {
// LIST-NEXT:     "engine": "bitwuzla",
// LIST-NEXT:     "lemma": "f",
// LIST-NEXT:     "program": "lemma.f",
// LIST-NEXT:     "rests_on": [],
// LIST-NEXT:     "role": "lemma.f"
// LIST-NEXT:   },
// LIST-NEXT:   {
// LIST-NEXT:     "lemma": "g",
// LIST-NEXT:     "program": "lemma.g",
// LIST-NEXT:     "rests_on": [
// LIST-NEXT:       "lemma.f"
// LIST-NEXT:     ],
// LIST-NEXT:     "role": "lemma.g"
// LIST-NEXT:   },
// LIST-NEXT:   {
// LIST-NEXT:     "lemma": "unapplied",
// LIST-NEXT:     "program": "lemma.unapplied",
// LIST-NEXT:     "rests_on": [],
// LIST-NEXT:     "role": "lemma.unapplied",
// LIST-NEXT:     "z3_params": [
// LIST-NEXT:       "smt.bv.solver=2"
// LIST-NEXT:     ]
// LIST-NEXT:   }
// LIST-NEXT: ],
// LIST-NEXT: "version": 1

// MAIN: module attributes {sea.test = "kept"}
// MAIN-NOT: sea.lemma @
// MAIN: sea.func private @bound
// MAIN: sea.func private @deep
// MAIN: sea.func private @unused
// MAIN: sea.func private @decl
// MAIN: sea.program @main attributes {sea.lemmas = ["g"]}
// MAIN-NOT: lemma.g.arg
// MAIN: sea.nondet "x" [0] : i8
// MAIN: sea.assert %{{.*}} loc("apply.g.0.requires"(
// MAIN: sea.assume %{{.*}} loc("apply.g.0.ensures"(
// MAIN: sea.assert %{{.*}} loc("apply.g.1.requires"(
// MAIN: sea.assume %{{.*}} loc("apply.g.1.ensures"(
// MAIN: sea.halt
// MAIN: sea.program @other {
// MAIN-NOT: sea.apply
// MAIN-NOT: sea.lemma

// LG: module attributes {sea.test = "kept"}
// LG-NEXT: sea.func private @bound
// LG: sea.func private @deep
// LG-NOT: @unused
// LG: sea.func private @decl
// LG-NOT: sea.program @main
// LG: sea.program @lemma.g attributes {sea.lemma_obligations = ["g"], sea.lemmas = ["g", "f"]} {
// LG-NEXT: sea.nondet "lemma.g.arg0" [0] : i8
// LG: sea.assume %{{.*}} loc("lemma.g.requires"(
// LG: sea.call @deep
// LG: sea.assert %{{.*}} {sea.lemma = "g"} loc("lemma.g.apply.f.0.requires"(
// LG: sea.assume %{{.*}} loc("lemma.g.apply.f.0.ensures"(
// LG: sea.call @decl
// LG: sea.assert %{{.*}} {sea.lemma = "g"} loc("lemma.g.dec"
// LG: sea.assert %{{.*}} {sea.lemma = "g"} loc("lemma.g.ensures"(
// LG-NEXT: sea.halt
// LG-NOT: sea.program
// LG-NOT: sea.lemma @
// LG-NOT: sea.apply

// LF: module attributes {sea.test = "kept"}
// LF: sea.func private @bound
// LF: sea.func private @deep
// LF-NOT: @decl
// LF: sea.program @lemma.f attributes {sea.lemma_obligations = ["f"], sea.lemmas = ["f"]} {
// LF-NEXT: sea.nondet "lemma.f.arg0" [0] : i8
// LF: sea.call @deep
// LF: sea.assume %{{.*}} loc("lemma.f.requires"(
// LF: sea.assert %{{.*}} {sea.lemma = "f", sea.lemma_engine = "bitwuzla"} loc("lemma.f.ensures"(
// LF-NEXT: sea.halt
// LF-NOT: sea.program

module attributes {sea.test = "kept"} {
sea.func private @bound(%x: i8) -> i1 {
  %c = sea.const 100 : i8
  %ok = sea.icmp ult, %x, %c : i8
  sea.return %ok : i1
}
sea.func private @deep(%x: i8) -> i1 {
  %ok = sea.call @bound(%x) : (i8) -> i1
  sea.return %ok : i1
}
sea.func private @unused(%x: i8) -> i1 {
  %ok = sea.const 1 : i1
  sea.return %ok : i1
}
sea.func private @decl(%x: i8) -> i1

sea.lemma @f engine "bitwuzla" requires {
^bb0(%x: i8):
  %ok = sea.call @deep(%x) : (i8) -> i1
  sea.yield %ok
} body {
^bb0(%x: i8):
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %c = sea.const 200 : i8
  %ok = sea.icmp ult, %x, %c : i8
  sea.yield %ok
}

sea.lemma @g requires {
^bb0(%x: i8):
  %c = sea.const 50 : i8
  %ok = sea.icmp ult, %x, %c : i8
  sea.yield %ok
} body {
^bb0(%x: i8):
  sea.apply @f(%x : i8)
  %d = sea.call @decl(%x) : (i8) -> i1
  sea.assert %d loc("dec")
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %c = sea.const 200 : i8
  %ok = sea.icmp ult, %x, %c : i8
  sea.yield %ok
}

sea.lemma @unapplied z3_params ["smt.bv.solver=2"] requires {
^bb0(%x: i8):
  %ok = sea.call @unused(%x) : (i8) -> i1
  sea.yield %ok
} body {
^bb0(%x: i8):
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
}

sea.program @main {
  %x = sea.nondet "x" [0] : i8
  sea.apply @g(%x : i8)
  %c = sea.const 7 : i8
  sea.apply @g(%x : i8)
  sea.halt
}
sea.program @other {
  sea.halt
}
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
