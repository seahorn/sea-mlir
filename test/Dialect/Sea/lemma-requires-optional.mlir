// RUN: sea-opt %s | FileCheck %s
// RUN: sea-opt %s | sea-opt | FileCheck %s
// RUN: sea-opt %s --mlir-print-op-generic | FileCheck %s --check-prefix=GEN
// RUN: sea-opt %s --mlir-print-op-generic | sea-opt | FileCheck %s

// requires is optional on sea.lemma (docs/design/Lemmas.md): left out, it
// is the constant true, a region `sea.const 1 : i1; sea.yield` over the
// lemma's arguments (ensures' block arguments) that the parser builds; the
// printer leaves out a requires of exactly that form and writes every
// other one.

// left out: the generic form has the true region with ensures' arguments
// CHECK-LABEL: sea.lemma @absent body {
// GEN-LABEL: sym_name = "absent"
// GEN-NEXT: ^bb0(%{{.*}}: i8, %{{.*}}: i16):
// GEN-NEXT: "sea.const"() <{value = true}> : () -> i1
// GEN-NEXT: "sea.yield"
sea.lemma @absent body {
^bb0(%x: i8, %y: i16):
  sea.lemma.end
} ensures {
^bb0(%x: i8, %y: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
}

// written as the constant true: printed left out
// CHECK-LABEL: sea.lemma @written_true body {
sea.lemma @written_true requires {
^bb0(%x: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%x: i8):
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %ok = sea.icmp eq, %x, %x : i8
  sea.yield %ok
}

// a condition: printed
// CHECK-LABEL: sea.lemma @cond requires {
// CHECK: sea.icmp ult
// CHECK: } body {
sea.lemma @cond requires {
^bb0(%x: i8):
  %c = sea.const 10 : i8
  %ok = sea.icmp ult, %x, %c : i8
  sea.yield %ok
} body {
^bb0(%x: i8):
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %c = sea.const 11 : i8
  %ok = sea.icmp ult, %x, %c : i8
  sea.yield %ok
}

// true, but not that exact form (another op in the block): printed
// CHECK-LABEL: sea.lemma @true_and_more requires {
// CHECK: sea.const 1 : i8
sea.lemma @true_and_more requires {
^bb0(%x: i8):
  %u = sea.const 1 : i8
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

// true with an attribute on its constant: printed (the attribute kept)
// CHECK-LABEL: sea.lemma @true_attr requires {
// CHECK: sea.const true {note = "kept"}
sea.lemma @true_attr requires {
^bb0(%x: i8):
  %ok = sea.const 1 : i1 {note = "kept"}
  sea.yield %ok
} body {
^bb0(%x: i8):
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
}

// false: printed
// CHECK-LABEL: sea.lemma @false_pre requires {
// CHECK: sea.const false
sea.lemma @false_pre requires {
^bb0(%x: i8):
  %ok = sea.const 0 : i1
  sea.yield %ok
} body {
^bb0(%x: i8):
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
}

// an axiom with when and no requires; trigger needs a requires that is
// true, which an absent one is
// CHECK-LABEL: sea.lemma @g_pos axiom trigger when {
// CHECK: } ensures {
sea.func private @g(i8) -> i8 attributes {sea.uf}
sea.lemma @g_pos axiom trigger when {
^bb0(%x: i8):
  %z = sea.const 0 : i8
  %ok = sea.icmp ne, %x, %z : i8
  sea.yield %ok
} ensures {
^bb0(%x: i8):
  %r = sea.call @g(%x) : (i8) -> i8
  %z = sea.const 0 : i8
  %ok = sea.icmp ne, %r, %z : i8
  sea.yield %ok
}

// no arguments
// CHECK-LABEL: sea.lemma @nullary body {
sea.lemma @nullary body {
  sea.lemma.end
} ensures {
  %ok = sea.const 1 : i1
  sea.yield %ok
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
