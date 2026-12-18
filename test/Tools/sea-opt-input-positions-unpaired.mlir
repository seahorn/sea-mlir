// RUN: sea-opt %s --mlir-print-debuginfo --mlir-print-local-scope 2>%t.err | FileCheck %s
// RUN: FileCheck %s --check-prefix=ERR < %t.err
//
// sea-opt fills name-only locations by parsing the input again and pairing
// its ops with the parsed module's (sea::copyInputPositions). A
// dense_resource blob gets a new name on the second parse (the context
// holds the first parse's blob1, so the second one is blob1_1): the two
// parses do not pair, sea-opt says so (warning opt.input-positions) and
// the location keeps no position.

// ERR: [opt.input-positions]
// CHECK: sea.halt {tag = dense_resource<blob1> : tensor<1xi8>} loc("h")
sea.program @a {
  sea.halt {tag = dense_resource<blob1> : tensor<1xi8>} loc("h")
} loc("prog")

{-#
  dialect_resources: {
    builtin: {
      blob1: "0x0100000001"
    }
  }
#-}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
