// RUN: sea-opt %s -split-input-file -verify-diagnostics

// The engine of a lemma (docs/design/LemmaJobs.md, section 5): one of the
// solvers sea-vc runs, and z3_params only for a lemma that z3 proves.

// expected-error@+1 {{engine 'lean' is not z3, yices or bitwuzla (lemma.engine)}}
sea.lemma @other engine "lean" requires {
^bb0(%x: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%x: i8):
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
}

// -----

// expected-error@+1 {{z3_params with engine 'bitwuzla'}}
sea.lemma @params engine "bitwuzla" z3_params ["smt.bv.solver=2"] requires {
^bb0(%x: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%x: i8):
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
}

// -----

// expected-error@+1 {{(lemma.engine-params)}}
sea.lemma @params_yices engine "yices" z3_params ["sat.smt=true"] requires {
^bb0(%x: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%x: i8):
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
