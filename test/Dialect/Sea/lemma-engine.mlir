// RUN: sea-opt %s | sea-opt | FileCheck %s
// RUN: sea-opt %s --mlir-print-op-generic | sea-opt | FileCheck %s

// The engine of a lemma (docs/design/LemmaJobs.md, section 5): each of the
// three names, alone or (z3) with z3_params, roundtrips in the custom form
// and through the generic one.

// CHECK-LABEL: sea.lemma @by_z3 engine "z3" z3_params ["smt.bv.solver=2"] requires
// CHECK-LABEL: sea.lemma @by_yices engine "yices" requires
// CHECK-LABEL: sea.lemma @by_bitwuzla engine "bitwuzla" requires
// CHECK-LABEL: sea.lemma @plain requires
sea.lemma @by_z3 engine "z3" z3_params ["smt.bv.solver=2"] requires {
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

sea.lemma @by_yices engine "yices" requires {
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

sea.lemma @by_bitwuzla engine "bitwuzla" requires {
^bb0(%x: f32):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%x: f32):
  sea.lemma.end
} ensures {
^bb0(%x: f32):
  %ok = sea.const 1 : i1
  sea.yield %ok
}

sea.lemma @plain requires {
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
