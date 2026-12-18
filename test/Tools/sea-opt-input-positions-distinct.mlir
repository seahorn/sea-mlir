// RUN: sea-opt %s --mlir-print-debuginfo --mlir-print-local-scope 2>%t.err | FileCheck %s
// RUN: not FileCheck %s --check-prefix=ERR < %t.err
//
// sea-opt pairs the parsed module with a second parse of its chunk to fill
// name-only locations (sea::copyInputPositions). A distinct attribute is a
// new attribute on every parse; the pairing compares the two parses' by
// what they reference, so a module with distinct attributes (here also a
// fused location's distinct metadata) gets its positions, and keeps its
// own distinct attributes: the one in the location is the one in the
// attribute.

// ERR: [opt.input-positions]
// CHECK:      sea.halt {{{.*}}tag = distinct[[[D:[0-9]+]]]<>
// CHECK-SAME: loc(fused<distinct[[[D]]]<>>["h"("{{.*}}sea-opt-input-positions-distinct.mlir":[[#@LINE+3]]:3)])
// CHECK:      } loc("prog"("{{.*}}sea-opt-input-positions-distinct.mlir":[[#@LINE+1]]:1))
sea.program @a {
  sea.halt {other = distinct[1]<unit>, tag = distinct[0]<unit>} loc(fused<distinct[0]<unit>>["h"])
} loc("prog")

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
