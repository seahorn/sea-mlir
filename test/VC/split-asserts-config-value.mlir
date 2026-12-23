// An option of the parts whose value has no form in a config file (parts.cfg):
// an error that names it, before any part runs.
// RUN: not sea-vc %s --lower --split-asserts '--z3-tactic=a<CFGDIR>b' 2>&1 | FileCheck %s
// CHECK-NOT: split-asserts.part
// CHECK: Error: --split-asserts: --z3-tactic=a<CFGDIR>b: a newline or <CFGDIR> in a value has no form in a config file {{.*}}[vc.config-value]
// CHECK-NOT: split-asserts.part
sea.program @p {
  %x = sea.nondet "x" [0] : i8
  %y = sea.nondet "y" [1] : i8
  %a = sea.icmp ule, %x, %y : i8
  sea.assert %a
  %b = sea.icmp ule, %y, %x : i8
  sea.assert %b
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
