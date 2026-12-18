// RUN: not sea-opt %s --split-input-file --mlir-print-debuginfo --mlir-print-local-scope 2>%t.err | FileCheck %s
// RUN: FileCheck %s --check-prefix=ERR < %t.err
//
// sea-opt gives a name-only location its op's position in the input
// (docs/reference/output-formats.md, "Locations"), per chunk of
// --split-input-file: the chunk is the one the module's location names
// (the container MlirOptMain makes is located at its chunk's start). The
// middle chunk fails verification and is never filled; the last chunk,
// the next one filled, gets its own lines, not the middle chunk's.

// CHECK:      sea.program @a {
// CHECK-NEXT:   sea.halt loc("h"("{{.*}}sea-opt-input-positions.mlir":[[#@LINE+8]]:3))
// CHECK-NEXT: } loc("prog"("{{.*}}sea-opt-input-positions.mlir":[[#@LINE+6]]:1))
// CHECK:      sea.program @p {
// CHECK-NEXT:   sea.halt loc("h"("{{.*}}sea-opt-input-positions.mlir":[[#@LINE+16]]:3))
// CHECK:      sea.program @r {
// CHECK-NEXT:   sea.halt loc("h"("{{.*}}sea-opt-input-positions.mlir":[[#@LINE+17]]:3))
// ERR: redefinition of symbol named 'p'
sea.program @a {
  sea.halt loc("h")
} loc("prog")
// -----
sea.program @p {
  sea.halt loc("h")
} loc("prog")
sea.program @p {
  sea.halt loc("h")
} loc("prog")
// -----
sea.program @p {
  sea.halt loc("h")
} loc("prog")
sea.program @r {
  sea.halt loc("h")
} loc("prog")

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
