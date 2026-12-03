// RUN: not sea-opt --sea-unroll=bound=2 %s -split-input-file 2>&1 | FileCheck %s

// An irreducible CFG is refused, naming a block of the cycle (the target
// of the edge that enters the loop other than at its head).
// CHECK: block ^bb2 is entered from ^bb0{{.*}}[unroll.irreducible]
sea.program @irreducible {
  %c = sea.nondet "c" [0] : i1
  sea.cond_br %c, ^a, ^b
^a:
  sea.br ^b
^b:
  sea.br ^a
}

// -----

// Loop-closed form is required (sea-lcssa first).
// CHECK: [unroll.not-lcssa]
sea.program @not_lcssa {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  sea.br ^h(%z : i32)
^h(%i: i32):
  %c = sea.icmp ult, %i, %one : i32
  %j = sea.add %i, %one : i32
  sea.cond_br %c, ^h(%j : i32), ^x
^x:
  sea.print "i" %i : i32
  sea.halt
}

// -----

// A site with a context in a loop: unrolled already. (One outside every
// loop is never copied and keeps its context: summarize-loops-unroll.mlir.)
// CHECK: [unroll.site-context]
sea.program @twice {
  sea.br ^h
^h:
  %c = sea.nondet "c" [0] ctx [1] : i1
  sea.cond_br %c, ^h, ^x
^x:
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
