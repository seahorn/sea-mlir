// A --fuzz-sync file skipped for a value that does not fit its site is no
// trial: the guidance does not read its run, so the blocks that run
// entered before the bad value stay uncovered (docs/design/
// FuzzGuidance.md, step 3). The peer file takes the rare branch to ^r and
// gives its i8 site a value that does not fit. Random values (no
// dictionary) do not reach ^r. The run is timed, as in sync.mlir, so that
// the sync period passes and the peer directory is polled: a run of a few
// trials can end before the first poll.
// RUN: rm -rf %t && mkdir -p %t/peer
// RUN: printf '0=123456789\n1=999\n' > %t/peer/cov-1.txt
// RUN: sea-run %s --fuzz-time=0.5 --seed=1 --fuzz-dict=false --fuzz-sync=%t/peer --fuzz-sync-period=0.1 2>&1 | FileCheck %s

// CHECK: fuzz.coverage: blocks=2 blocks-total=3
// CHECK: fuzz.sync: imported=0 kept=0 skipped=1

sea.program @main {
  %a = sea.nondet "a" [0] : i32
  %k = sea.const 123456789 : i32
  %eq = sea.icmp eq, %a, %k : i32
  sea.cond_br %eq, ^r, ^done
^r:
  %b = sea.nondet "b" [1] : i8
  sea.br ^done
^done:
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
