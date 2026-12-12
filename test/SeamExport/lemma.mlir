// sea-seam-export refuses a module with lemmas (docs/design/Lemmas.md):
// status 1, a lemma-specific message, nothing on stdout.
// RUN: not sea-seam-export %s > %t.out 2> %t.err
// RUN: FileCheck %s < %t.err
// RUN: not test -s %t.out

// CHECK: the input has lemmas (sea.lemma / sea.apply)

sea.lemma @l requires {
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

sea.program @main {
  %x = sea.nondet "x" [0] : i8
  sea.apply @l(%x : i8)
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
