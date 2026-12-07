// The shipped nla profile (profiles/nla.cfg) loads by name and sets its z3
// parameters and tactic; after canonical (whose --z3-tactic it replaces)
// and seam-wide it keeps them.
// RUN: env -u SEA_MLIR_PROFILE_PATH sea-vc %s --config=nla | FileCheck %s --check-prefix=PROF
// RUN: env -u SEA_MLIR_PROFILE_PATH sea-vc %s --config=seam --config=canonical --config=nla | FileCheck %s --check-prefix=LATER
// RUN: env -u SEA_MLIR_PROFILE_PATH sea-vc %s --config=seam-wide --config=nla | FileCheck %s --check-prefix=WIDE
// PROF: vc.config: {{.*}}nla.cfg
// PROF: solver.z3-tactic: sat{{$}}
// PROF-NEXT: solver.z3-param: sat.smt=true
// PROF-NEXT: solver.z3-param: smt.bv.solver=2
// PROF: result: sat
// LATER: vc.config: {{.*}}canonical.cfg
// LATER: vc.config: {{.*}}nla.cfg
// LATER: solver.z3-tactic: sat{{$}}
// LATER-NEXT: solver.z3-param: sat.smt=true
// LATER: result: sat
// WIDE: vc.config: {{.*}}seam-wide.cfg
// WIDE: vc.config: {{.*}}nla.cfg
// WIDE: seam.premises: assumed
// WIDE: solver.z3-tactic: sat{{$}}
// WIDE: result: sat
sea.program @p {
  %x = sea.nondet "nondet_u8" [0] : i8
  %y = sea.nondet "nondet_u8" [1] : i8
  %m = sea.mul %x, %y : i8
  %c6 = sea.const 6 : i8
  %ok = sea.icmp ne, %m, %c6 : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
