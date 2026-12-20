// The replay's validation catches a disagreement between the model and the
// interpreter: --x-replay-perturb (test only) flips the low bit of the
// model's value of every result of the named op before the comparison.
// Without it: sat, no mismatch; with it: exit 2, vc.replay-mismatch.
// RUN: sea-vc %s | FileCheck %s --check-prefix=PLAIN
// RUN: bash -c 'sea-vc --x-replay-perturb=sea.add %s > %t.z3 2>&1; test $? -eq 2'
// RUN: FileCheck %s --check-prefix=PERTURB < %t.z3
// RUN: %if bitwuzla %{ bash -c 'sea-vc --solver=bitwuzla --x-replay-perturb=sea.add %s > %t.bz 2>&1; test $? -eq 2' %}
// RUN: %if bitwuzla %{ FileCheck %s --check-prefix=PERTURB < %t.bz %}
// RUN: %if yices %{ bash -c 'sea-vc --solver=yices --x-replay-perturb=sea.add %s > %t.y 2>&1; test $? -eq 2' %}
// RUN: %if yices %{ FileCheck %s --check-prefix=PERTURB < %t.y %}
// PLAIN: validate: {{.*}}mismatches=0
// PLAIN: result: sat
// PERTURB: validate: {{.*}}mismatches=1
// PERTURB: mismatch: sea.add
// PERTURB: [vc.replay-mismatch]
// PERTURB: result: unknown

sea.program @p {
  %x = sea.nondet "x" [0] : i32
  %one = sea.const 1 : i32
  %y = sea.add %x, %one : i32
  %k = sea.const 5 : i32
  %c = sea.icmp ne, %y, %k : i32
  sea.assert %c
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
