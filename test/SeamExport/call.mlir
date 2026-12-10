// sea-seam-export inlines macro calls first, as sea-vc does
// (docs/design/PureFunctions.md, section 3): the call of a sea.func is
// exported as the macro's ops on the operands (before, vc.unsupported-op).
// RUN: sea-seam-export %s --lane=raw | %python %S/Inputs/show.py | FileCheck %s
// CHECK: root %{{[0-9]+}} sea.add bv: add(nd.1_0, 1)
sea.func @inc(%x: i8) -> i8 {
  %one = sea.const 1 : i8
  %y = sea.add %x, %one : i8
  sea.return %y : i8
}
sea.program @main {
  %a = sea.nondet "a" [1] : i8
  %r = sea.call @inc(%a) : (i8) -> i8
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
