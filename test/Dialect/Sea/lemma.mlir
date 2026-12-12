// RUN: sea-opt %s | sea-opt | FileCheck %s
// RUN: sea-opt %s --mlir-print-op-generic | sea-opt | FileCheck %s

// Lemmas (docs/design/Lemmas.md): sea.lemma with requires / body /
// ensures, z3_params, a body with a case split, guides, an application of
// another lemma; sea.apply in a program. The custom form roundtrips, and
// the generic form parses back to it.

// CHECK-LABEL: sea.lemma @rem_lt z3_params ["smt.bv.solver=2"] requires
// CHECK: sea.yield
// CHECK: body
// CHECK: sea.lemma.end
// CHECK: ensures
sea.lemma @rem_lt z3_params ["smt.bv.solver=2"] requires {
^bb0(%t: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%t: i16):
  sea.lemma.end
} ensures {
^bb0(%t: i16):
  %c3 = sea.const 3 : i16
  %r = sea.urem %t, %c3 : i16
  %ok = sea.icmp ult, %r, %c3 : i16
  sea.yield %ok
}

// CHECK-LABEL: sea.lemma @split
// CHECK: sea.apply @rem_lt(%{{.*}} : i16)
// CHECK: sea.cond_br
sea.lemma @split requires {
^bb0(%a: i16, %b: i16):
  %ok = sea.icmp ult, %a, %b : i16
  sea.yield %ok
} body {
^bb0(%a: i16, %b: i16):
  sea.apply @rem_lt(%a : i16)
  %z = sea.const 0 : i16
  %c = sea.icmp eq, %a, %z : i16
  sea.cond_br %c, ^zero, ^other
^zero:
  sea.assert %c loc("zero")
  sea.lemma.end
^other:
  sea.lemma.end
} ensures {
^bb0(%a: i16, %b: i16):
  %ok = sea.icmp ne, %a, %b : i16
  sea.yield %ok
}

// Guide labels the lowering does not use are accepted (lemma.label
// reserves ensures, requires, apply.* and assert<digits> only).
// CHECK-LABEL: sea.lemma @labels
// CHECK-COUNT-5: sea.assert
sea.lemma @labels requires {
^bb0(%t: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%t: i8):
  %g = sea.const 1 : i1
  sea.assert %g loc("assert")
  sea.assert %g loc("assertx")
  sea.assert %g loc("assert-7")
  sea.assert %g loc("my.ensures")
  sea.assert %g loc("applyx")
  sea.lemma.end
} ensures {
^bb0(%t: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
}

// CHECK-LABEL: sea.lemma @nullary
sea.lemma @nullary requires {
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
  sea.lemma.end
} ensures {
  %ok = sea.const 1 : i1
  sea.yield %ok
}

// CHECK-LABEL: sea.program @main
// CHECK: sea.apply @split(%{{.*}}, %{{.*}} : i16, i16)
// CHECK: sea.apply @nullary()
sea.program @main {
  %a = sea.nondet "a" [0] : i16
  %b = sea.nondet "b" [1] : i16
  sea.apply @split(%a, %b : i16, i16)
  sea.apply @nullary()
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
