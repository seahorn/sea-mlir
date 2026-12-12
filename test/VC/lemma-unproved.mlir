// A verdict includes every lemma's obligation (docs/design/Lemmas.md): a
// program whose assert follows from a false lemma's ensures does not get
// unsat; the counterexample is in the lemma's obligation, named
// lemma.<name>.ensures, and the model's `lemma.<name>` input chose it. A
// program that applies no lemma gets the obligations too (unused lemmas
// are checked). Under --split-asserts the program's own assert is unsat
// (it rests on the ensures) and the obligation's part is sat; every part
// ran, so split-asserts.under is none. --split-asserts-only=claim checks
// the claim alone: unsat, under lemma.small, whose obligation this run did
// not check; selecting the lemma's one assert leaves nothing unchecked.
// RUN: sea-vc %s --program=relies --lower | FileCheck %s --check-prefix=ONE
// RUN: sea-vc %s --program=unused --lower | FileCheck %s --check-prefix=ONE
// RUN: sea-vc %s --program=relies --lower --split-asserts | FileCheck %s --check-prefix=SPLIT
// RUN: sea-vc %s --program=relies --lower --format=jsonl | FileCheck %s --check-prefix=JSON
// RUN: sea-vc %s --program=relies --lower --split-asserts --split-asserts-only=claim | FileCheck %s --check-prefix=ONLY
// RUN: sea-vc %s --program=relies --lower --split-asserts --split-asserts-only=lemma.small.ensures | FileCheck %s --check-prefix=PICK

// ONE: lemmas: count=1
// ONE: nondet: {{.*}}callee=lemma.small width=1 value=1
// ONE: replay: assert-failed
// ONE: replay: assert-op: {{.*}} name=lemma.small.ensures
// ONE: result: sat

// SPLIT-DAG: name=claim {{.*}}result=unsat
// SPLIT-DAG: name=lemma.small.ensures {{.*}}result=sat
// SPLIT: split-asserts.under: none
// SPLIT: result: sat

// ONLY: name=claim {{.*}}result=unsat
// ONLY: split-asserts.under: lemma.small{{$}}
// ONLY: result: unsat

// PICK: name=lemma.small.ensures {{.*}}result=sat
// PICK: split-asserts.under: none

// JSON: {"kind":"lemmas","count":1,"applies":1,
// JSON: "kind":"result"{{.*}}"value":"sat"

// false: x < 128 does not hold for every x
sea.lemma @small requires {
^bb0(%x: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%x: i8):
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %c128 = sea.const 128 : i8
  %ok = sea.icmp ult, %x, %c128 : i8
  sea.yield %ok
}

sea.program @relies {
  %x = sea.nondet "x" [0] : i8
  sea.apply @small(%x : i8)
  %c200 = sea.const 200 : i8
  %ok = sea.icmp ult, %x, %c200 : i8
  sea.assert %ok loc("claim")
  sea.halt
}

sea.program @unused {
  %x = sea.nondet "x" [0] : i8
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
