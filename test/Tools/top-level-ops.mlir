// RUN: sea-run %s --program=p --input=0=3 2>&1 | FileCheck %s --check-prefix=INTERP
// RUN: sea-vc %s --program=p --lower 2>&1 | FileCheck %s --check-prefix=VC
// RUN: printf 'sea.program @q {\n  sea.halt\n}\nmodule {\n}\n' > %t.stray.mlir
// RUN: not sea-run %t.stray.mlir 2>&1 | FileCheck %s --check-prefix=STRAY
// RUN: not sea-vc %t.stray.mlir --lower 2>&1 | FileCheck %s --check-prefix=STRAY

// Top-level ops of a sea-run / sea-vc input (docs/design/PureFunctions.md):
// sea.program and sea.func only. A macro is not a program and is skipped
// when a program is selected; any other op is an error, not skipped in
// silence.

// INTERP-NOT: input.top-level-op
// INTERP: status: halted
// VC-NOT: input.top-level-op
// VC: result: unsat
// STRAY: 'builtin.module' at the top level{{.*}}[input.top-level-op]

sea.func @unused(%x: i32) -> i32 {
  sea.return %x : i32
}

sea.program @p {
  %x = sea.nondet "x" [0] : i32
  %c = sea.icmp eq, %x, %x : i32
  sea.assert %c
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
