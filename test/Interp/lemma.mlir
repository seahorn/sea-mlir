// RUN: sea-run %s --program=use --input=0=7 | FileCheck %s --check-prefix=HALT
// RUN: sea-run %s --program=use --input=0=150 | FileCheck %s --check-prefix=REQ
// RUN: sea-run %s --program=bad --input=0=3 | FileCheck %s --check-prefix=HALT
// RUN: sea-run %s --program=bad --input=0=200 | FileCheck %s --check-prefix=ENS
// RUN: sea-run %s --program=bad --input=0=200 --format=jsonl | FileCheck %s --check-prefix=JSON
// RUN: sea-run %s --program=bad --fuzz=200 --seed=1 | FileCheck %s --check-prefix=FUZZ

// sea.apply in the interpreter (docs/design/Lemmas.md, "sea-run"): the
// lemma's requires is checked (0: an assertion failure at the apply), its
// ensures evaluated on the values (0: status lemma-violated, a
// counterexample to the lemma); the body is not run (its guide fails on
// every input: a run that executed it would stop there).

// HALT: status: halted
// REQ: status: assert-failed
// REQ: assert-op: {{.*}}name=use.apply
// ENS: status: lemma-violated
// ENS: at: {{.*}}"bad.apply"
// ENS: message: lemma ensures violated: @small
// JSON: "status":"lemma-violated"
// FUZZ: fuzz.lemma-violated: {{[0-9]+}} trial=
// FUZZ: fuzz.lemma-violated-message: lemma ensures violated: @small

sea.lemma @double requires {
^bb0(%x: i8):
  %c100 = sea.const 100 : i8
  %ok = sea.icmp ult, %x, %c100 : i8
  sea.yield %ok
} body {
^bb0(%x: i8):
  %f = sea.const 0 : i1
  sea.assert %f
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %y = sea.add %x, %x : i8
  %ok = sea.icmp uge, %y, %x : i8
  sea.yield %ok
}

sea.program @use {
  %x = sea.nondet "x" [0] : i8
  sea.apply @double(%x : i8) loc("use.apply")
  sea.halt
}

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

sea.program @bad {
  %x = sea.nondet "x" [0] : i8
  sea.apply @small(%x : i8) loc("bad.apply")
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
