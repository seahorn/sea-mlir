// sea-dump-loops{format=wto} on an irreducible CFG: the cycle ^bb1 <-> ^bb2
// is entered at both blocks from the entry. The WTO is still printed (the
// head is the block the search reaches first, the cond_br's true target
// ^bb1); the CFG is marked irreducible, naming the block entered other than
// at the head.
// The pass reports, it does not refuse.
// RUN: sea-opt --sea-dump-loops=format=wto %s -o /dev/null 2>&1 | FileCheck %s
// CHECK:      wto: ^bb0 (^bb1 ^bb2) ^bb3
// CHECK-NEXT: wto.cfg: irreducible block=^bb2 edge=^bb0->^bb2
// CHECK-NOT:  wto.loop-info
sea.program @irreducible {
  %b = sea.nondet "nondet_bool" [0] : i1
  sea.cond_br %b, ^a, ^c
^a:
  %x = sea.nondet "nondet_bool" [1] : i1
  sea.cond_br %x, ^c, ^exit
^c:
  sea.br ^a
^exit:
  sea.assert %b
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
