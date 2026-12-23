// RUN: not sea-opt %s --sea-split-lemmas 2>&1 | FileCheck %s --check-prefix=NOWHICH
// RUN: not sea-opt %s --sea-split-lemmas=which=all 2>&1 | FileCheck %s --check-prefix=BADWHICH
// RUN: not sea-opt %s --sea-split-lemmas=which=list 2>&1 | FileCheck %s --check-prefix=NOMANIFEST
// RUN: not sea-opt %s --mlir-print-debuginfo --sea-split-lemmas='which=main manifest=%t.json' 2>&1 | FileCheck %s --check-prefix=MANIFEST
// RUN: not sea-opt %s --mlir-print-debuginfo --sea-split-lemmas=which=lemma.nope 2>&1 | FileCheck %s --check-prefix=UNKNOWN
// RUN: not sea-opt %s --sea-split-lemmas=which=main 2>&1 | FileCheck %s --check-prefix=NODEBUG
// RUN: not sea-opt %s --sea-split-lemmas=which=lemma.l 2>&1 | FileCheck %s --check-prefix=NODEBUG
// RUN: not sea-opt %s --sea-split-lemmas='which=list manifest=%t.missing/m.json' 2>&1 | FileCheck %s --check-prefix=OUT
// RUN: sea-opt %s --sea-lower-lemmas | not sea-opt - --sea-split-lemmas='which=list manifest=-' 2>&1 | FileCheck %s --check-prefix=LOWERED
// RUN: sea-opt %s --mlir-print-debuginfo --sea-split-lemmas=which=main | not sea-opt - --mlir-print-debuginfo --sea-split-lemmas=which=main 2>&1 | FileCheck %s --check-prefix=LOWERED
// RUN: sed 's/^sea.program @p/sea.func private @lemma.l(%%x: i8) -> i1\n&/; s/%%ok = sea.const 1 : i1 \/\/ REQ/%%ok = sea.call @lemma.l(%%x) : (i8) -> i1/' %s > %t.clash.mlir
// RUN: not sea-opt %t.clash.mlir --mlir-print-debuginfo --sea-split-lemmas=which=lemma.l 2>&1 | FileCheck %s --check-prefix=CLASH
// RUN: sed 's/^sea.program @p/builtin.module {\n}\n&/' %s > %t.top.mlir
// RUN: not sea-opt %t.top.mlir --mlir-print-debuginfo --sea-split-lemmas=which=main 2>&1 | FileCheck %s --check-prefix=TOP
//
// A program lowered before is refused by the sea-vc jobs that drop the
// program's asserts; main is such a program.
// RUN: sea-opt %s --mlir-print-debuginfo --sea-split-lemmas=which=main -o %t.main.mlir
// RUN: not sea-vc %t.main.mlir --lower --seam --ackermannize=off --check-inb 2>&1 | FileCheck %s --check-prefix=JOB

// The refusals of sea-split-lemmas (docs/design/LemmaJobs.md, "Refusals"):
// errors before any output.

// NOWHICH: which must be list, main or lemma.<name>, not ''{{.*}}[split-lemmas.option]
// BADWHICH: not 'all'{{.*}}[split-lemmas.option]
// NOMANIFEST: which=list needs manifest=<file>{{.*}}[split-lemmas.option]
// MANIFEST: manifest= is written by which=list only{{.*}}[split-lemmas.option]
// UNKNOWN: which=lemma.nope: the module has no lemma 'nope'{{.*}}[split-lemmas.unknown-lemma]
// NODEBUG: --mlir-print-debuginfo (or --emit-bytecode){{.*}}[split-lemmas.no-debuginfo]
// OUT: sea-split-lemmas{manifest}: cannot write{{.*}}[split-lemmas.manifest-out]
// LOWERED: program 'p' was lowered before (sea.lemmas){{.*}}[split-lemmas.lowered]
// CLASH: the part's program 'lemma.l' has the name of a macro it calls{{.*}}[split-lemmas.name-clash]
// TOP: a top-level 'builtin.module'{{.*}}[split-lemmas.top-level-op]
// JOB: [lemma.job]

sea.lemma @l requires {
^bb0(%x: i8):
  %ok = sea.const 1 : i1 // REQ
  sea.yield %ok
} body {
^bb0(%x: i8):
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
}

sea.program @p {
  %x = sea.nondet "x" [0] : i8
  sea.apply @l(%x : i8)
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
