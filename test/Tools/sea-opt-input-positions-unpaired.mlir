// RUN: sea-opt %s --mlir-print-debuginfo --mlir-print-local-scope 2>%t.err | FileCheck %s
// RUN: FileCheck %s --check-prefix=ERR < %t.err
//
// sea-opt fills name-only locations by parsing the input again and pairing
// its ops with the parsed module's (sea::copyInputPositions). A distinct
// attribute is a new attribute on every parse, so the two parses do not
// pair: sea-opt says so (warning opt.input-positions) and the location keeps
// no position.

// ERR: [opt.input-positions]
// CHECK: sea.halt {tag = distinct[0]<>} loc("h")
sea.program @a {
  sea.halt {tag = distinct[0]<unit>} loc("h")
} loc("prog")

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
