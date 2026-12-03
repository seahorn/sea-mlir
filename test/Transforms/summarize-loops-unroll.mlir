// RUN: sea-opt --pass-pipeline='builtin.module(sea.program(sea-lcssa,sea-unroll{bound=2}))' %s | FileCheck %s

// sea-unroll keeps a site with a context outside every loop (the
// summarized iteration of a sea.loop, at [*]: sea-summarize-loops): it
// is never copied, so its context is not extended; the sites in the loop
// get theirs.
// CHECK-LABEL: sea.program @kept
// CHECK: sea.nondet "s" [1] ctx [*] : i1
// CHECK-NOT: ctx [*,
// CHECK: sea.nondet "c" [2] ctx [0] : i1
// CHECK: sea.nondet "c" [2] ctx [1] : i1
sea.program @kept {
  %s = sea.nondet "s" [1] ctx [*] : i1
  sea.br ^h
^h:
  %c = sea.nondet "c" [2] : i1
  sea.cond_br %c, ^h, ^x
^x:
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
