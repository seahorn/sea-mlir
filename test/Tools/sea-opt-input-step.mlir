// RUN: sea-opt %s --mlir-print-debuginfo --mlir-print-local-scope --mlir-print-ir-after-all -o /dev/null 2>&1 | FileCheck %s --check-prefix=DUMP
// RUN: sea-opt %s --mlir-generate-reproducer=%t.repro.mlir -o /dev/null
// RUN: FileCheck %s --check-prefix=REPRO < %t.repro.mlir
// RUN: sea-opt %t.repro.mlir --run-reproducer -o /dev/null
//
// sea-opt fills the positions of name-only locations before the first pass
// of a pipeline; to an empty pipeline it adds a pass that changes nothing.
// That pass shows in IR dumps as sea-opt's input step, with the positions
// filled, and a reproducer that names it replays.

// DUMP: IR Dump After sea-opt input step
// DUMP: sea.halt loc("h"("{{.*}}sea-opt-input-step.mlir":[[#@LINE+3]]:3))
// REPRO: pipeline: "builtin.module(sea-input-positions)"
sea.program @a {
  sea.halt loc("h")
} loc("prog")

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
