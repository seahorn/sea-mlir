// RUN: sea-vc %s --lower --mem=lambda | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower | FileCheck %s --check-prefixes=EXPANDED,UNSAT
// RUN: sea-vc %s --lower --seam --seam-stats | FileCheck %s --check-prefixes=GEN,UNSAT
// RUN: sea-vc %s --lower --seam --seam-box-set=symbolic --seam-stats | FileCheck %s --check-prefixes=EXPANDED,UNSAT

// sea.box.set of a pointer-indexed shadow memory read at other offsets
// (pair keys, sea-lower-shadow): kept under --seam (one mgen term over the
// keys) and --mem=lambda (the definition); a constant count is expanded
// into stores before the keys are made otherwise (docs/design/BoxSet.md,
// "Pair keys").

// GEN-NOT: vc.box-set
// GEN: seam.rule.row.mgen
// EXPANDED-NOT: seam.rule.row.mgen
// UNSAT: result: unsat

!s = !sea.mem<!sea.ptr<64>, i8, keyed>

// a pointer-indexed shadow memory read at offsets: pair keys
sea.program @pair_shadow {
  %i = sea.nondet "i" [0] : i64
  %z = sea.const 0 : i8
  %s0 = sea.mem.const %z shadow : !s
  %c16 = sea.const 16 : i64
  %a = sea.alloca %c16 align 8 [1] : i64 -> !sea.ptr<64>
  %n = sea.const 3 : i64
  %s1 = sea.box.set %s0[%a] (%t) = 0 to %n stride 4 {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !s
  %c4 = sea.const 4 : i64
  %q = sea.ptr.add %a, %c4 : !sea.ptr<64>, i64
  %x = sea.load %s1[%q] : !s -> i8
  %one = sea.const 1 : i8
  %ok = sea.icmp eq, %x, %one : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
