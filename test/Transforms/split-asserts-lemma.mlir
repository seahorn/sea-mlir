// RUN: not sea-opt %s --sea-split-asserts 2>&1 | FileCheck %s
// RUN: sea-opt %s --sea-lower-lemmas --sea-split-asserts | FileCheck %s --check-prefix=LOWERED

// An application after the last assert would be in no part: its requires
// checked by none. Unlowered lemmas are refused; lowered ones are split.
// CHECK: Error: {{.*}}sea.lemma{{.*}}[split-asserts.lemma]
// LOWERED: sea.program @main.assert0

sea.lemma @f requires {
^bb0(%x: i8):
  %t = sea.const true
  sea.yield %t
} body {
^bb0(%x: i8):
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %t = sea.const true
  sea.yield %t
}

sea.program @main {
  %x = sea.nondet "x" [0] : i8
  %b = sea.nondet "b" [1] : i1
  sea.assert %b
  sea.apply @f(%x : i8)
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
