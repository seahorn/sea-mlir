// Each application of a lemma has names of its own (docs/design/Lemmas.md,
// "Lowering"): `apply.<L>.<k>.requires` / `.ensures`, k its index among
// the applications of L in its scope (the program's, or a lemma body's),
// in program order from 0. Three applications of @f and one of @g in the
// program, two of @f in @g's body: every part of --split-asserts has a name
// no other part has, and --split-asserts-only=name=<n> selects one part.
// (A sea.apply in a sea.func macro is refused, lemma.apply-place: no
// application is inlined at several call sites.)
// RUN: sea-opt %s --sea-lower-lemmas --mlir-print-debuginfo --mlir-print-local-scope | FileCheck %s --check-prefix=LOW
// RUN: sea-vc %s --lower --split-asserts --lower-opt=false | FileCheck %s --check-prefix=SPLIT
// RUN: sea-vc %s --lower --split-asserts --lower-opt=false | grep '^split-asserts.part:' | sed 's/.* name=\([^ ]*\) .*/\1/' | sort | uniq -d | not grep .
// RUN: sea-vc %s --lower --split-asserts --lower-opt=false --split-asserts-only=name=apply.f.1.requires | FileCheck %s --check-prefix=ONLY
// RUN: sea-vc %s --lower --split-asserts --lower-opt=false --split-asserts-only=name=lemma.g.apply.f.1.requires | FileCheck %s --check-prefix=ONLYG

// LOW-LABEL: sea.program @main
// LOW: sea.assert %{{.*}} loc("apply.f.0.requires"("{{.*}}":[[#L0:]]:
// LOW: sea.assume %{{.*}} loc("apply.f.0.ensures"("{{.*}}":[[#L0]]:
// LOW: sea.assert %{{.*}} loc("apply.g.0.requires"(
// LOW: sea.assert %{{.*}} loc("apply.f.1.requires"(
// LOW: sea.assume %{{.*}} loc("apply.f.1.ensures"(
// LOW: sea.assert %{{.*}} loc("apply.f.2.requires"(
// LOW: sea.assume %{{.*}} loc("apply.f.2.ensures"(
// LOW: sea.assert %{{.*}} {sea.lemma = "g"} loc("lemma.g.apply.f.0.requires"(
// LOW: sea.assume %{{.*}} loc("lemma.g.apply.f.0.ensures"(
// LOW: sea.assert %{{.*}} {sea.lemma = "g"} loc("lemma.g.apply.f.1.requires"(
// LOW: sea.assume %{{.*}} loc("lemma.g.apply.f.1.ensures"(

// SPLIT-DAG: name=apply.f.0.requires {{.*}}result=unsat
// SPLIT-DAG: name=apply.f.1.requires {{.*}}result=unsat
// SPLIT-DAG: name=apply.f.2.requires {{.*}}result=unsat
// SPLIT-DAG: name=apply.g.0.requires {{.*}}result=unsat
// SPLIT-DAG: name=lemma.g.apply.f.0.requires {{.*}}result=unsat
// SPLIT-DAG: name=lemma.g.apply.f.1.requires {{.*}}result=unsat
// SPLIT: split-asserts.under: none
// SPLIT: result: unsat

// ONLY: split-asserts.only: part={{[0-9]+}} asserts={{[0-9]+}}
// ONLY: name=apply.f.1.requires {{.*}}result=unsat
// ONLY: result: unsat

// ONLYG: name=lemma.g.apply.f.1.requires {{.*}}result=unsat
// ONLYG: result: unsat

// x < 100 -> x < 200
sea.lemma @f requires {
^bb0(%x: i8):
  %c = sea.const 100 : i8
  %ok = sea.icmp ult, %x, %c : i8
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

// x < 50 -> x < 200, by @f at x and at x + 1
sea.lemma @g requires {
^bb0(%x: i8):
  %c = sea.const 50 : i8
  %ok = sea.icmp ult, %x, %c : i8
  sea.yield %ok
} body {
^bb0(%x: i8):
  sea.apply @f(%x : i8)
  %one = sea.const 1 : i8
  %y = sea.add %x, %one : i8
  sea.apply @f(%y : i8)
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %c = sea.const 200 : i8
  %ok = sea.icmp ult, %x, %c : i8
  sea.yield %ok
}

sea.program @main {
  %x = sea.nondet "x" [0] : i8
  %c40 = sea.const 40 : i8
  %small = sea.icmp ult, %x, %c40 : i8
  sea.assume %small
  sea.apply @f(%x : i8)
  sea.apply @g(%x : i8)
  %one = sea.const 1 : i8
  %y = sea.add %x, %one : i8
  sea.apply @f(%y : i8)
  %two = sea.const 2 : i8
  %z = sea.add %x, %two : i8
  sea.apply @f(%z : i8)
  %c200 = sea.const 200 : i8
  %ok = sea.icmp ult, %z, %c200 : i8
  sea.assert %ok loc("claim")
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
