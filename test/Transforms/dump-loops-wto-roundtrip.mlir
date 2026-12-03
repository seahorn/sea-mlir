// The WTO is a function of the CFG and the successor order: printing a
// program and parsing it again (custom and generic form) gives the same
// WTO, also with stable block ids (sea.block_ids) as the names.
// The wto.* lines go to stderr: the module printed by a run of the pass
// parses again.
// RUN: sea-opt --sea-dump-loops="format=wto edges=true" %s -o /dev/null 2> %t.direct
// RUN: sea-opt --sea-dump-loops=format=wto %s 2>/dev/null | sea-opt --sea-dump-loops="format=wto edges=true" -o /dev/null 2> %t.custom
// RUN: sea-opt %s --mlir-print-op-generic | sea-opt --sea-dump-loops="format=wto edges=true" -o /dev/null 2> %t.generic
// RUN: diff %t.direct %t.custom
// RUN: diff %t.direct %t.generic
// RUN: FileCheck %s < %t.direct
// CHECK-LABEL: wto.program: nested
// CHECK:       wto: ^bb0 (^bb1 (^bb2 ^bb3) ^bb4) ^bb5
// CHECK-LABEL: wto.program: ids
// CHECK-NEXT:  wto.names: block-ids
// CHECK-NEXT:  wto: e (h b) x
sea.program @nested {
  sea.br ^h1
^h1:
  %b1 = sea.nondet "nondet_bool" [0] : i1
  sea.cond_br %b1, ^h2, ^exit
^h2:
  %b2 = sea.nondet "nondet_bool" [1] : i1
  sea.cond_br %b2, ^body2, ^latch1
^body2:
  sea.br ^h2
^latch1:
  sea.br ^h1
^exit:
  sea.assert %b1
  sea.halt
}

sea.program @ids {
  sea.br ^h {sea.block_ids = ["e"]}
^h:
  %b = sea.nondet "nondet_bool" [0] : i1
  sea.cond_br %b, ^body, ^exit {sea.block_ids = ["h"]}
^body:
  sea.br ^h {sea.block_ids = ["b", "b2"]}
^exit:
  sea.assert %b
  sea.halt {sea.block_ids = ["x"]}
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
