// Refusals around the elaboration of procedures
// (docs/design/Procedures.md, sections 2 and 3).
// RUN: split-file %s %t
// A procedure has no address: sea-inline-procs refuses sea.func_addr of one.
// RUN: not sea-opt %t/addr.mlir --sea-inline-procs 2>&1 | FileCheck %s --check-prefix=ADDR
// ADDR: [proc.func-addr]
// The VC lowering does not inline: a call left is a named error, in the
// pipeline and in sea-lower-seaimp alone.
// RUN: not sea-opt %t/call.mlir --sea-vc-lower 2>&1 | FileCheck %s --check-prefix=LOWER
// RUN: not sea-opt %t/call.mlir --sea-lower-seaimp 2>&1 | FileCheck %s --check-prefix=LOWER
// LOWER: [lower.proc-call]
// LOWER-NOT: postcondition
// A side file holds sea.func ops only.
// RUN: not sea-vc %t/call.mlir --link=%t/side.mlir 2>&1 | FileCheck %s --check-prefix=SIDE
// RUN: not sea-run %t/call.mlir --link=%t/side.mlir 2>&1 | FileCheck %s --check-prefix=SIDE
// SIDE: 'seaimp.proc' in side file {{.*}}[link.side-op]
// The top-level lists admit seaimp.proc (input.top-level-op, sea-split-lemmas).
// RUN: sea-vc %t/call.mlir | FileCheck %s --check-prefix=TOP
// RUN: sea-opt %t/call.mlir --mlir-print-debuginfo --sea-split-lemmas=which=main | FileCheck %s --check-prefix=SPLIT
// TOP: result: unsat
// SPLIT: seaimp.proc @p

//--- addr.mlir
seaimp.proc @p() {
  seaimp.return
}
sea.program @main {
  %f = sea.func_addr @p : !sea.ptr<64>
  seaimp.call @p() : () -> ()
  sea.halt
}

//--- call.mlir
seaimp.proc @p(%x: i8) -> i8 {
  seaimp.return %x : i8
}
sea.program @main {
  %a = sea.nondet "a" [0] : i8
  %r = seaimp.call @p(%a) : (i8) -> i8
  %ok = sea.icmp eq, %r, %a : i8
  sea.assert %ok
  sea.halt
}

//--- side.mlir
seaimp.proc @q() {
  seaimp.return
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
