// A site has one value per (site, context) and trial (docs/design/
// Unroll.md, "Nondet in a loop and replay"): a nondet read again in a loop
// reads a value of its own in each iteration, so the assert that a later
// read equals the first fails. Its failing input names the contexts, and
// replays.
// RUN: rm -rf %t.d
// RUN: sea-run %s --fuzz=500 --seed=1 --fuzz-out=%t.d | FileCheck %s
// RUN: sea-run %s --input-file=%t.d/failure-1.txt | FileCheck %s --check-prefix=REPLAY

// CHECK: fuzz.failure:
// CHECK: assert-failed=1
// REPLAY: nondet: site=0 ctx=[1]
// REPLAY: status: assert-failed
sea.program @main {
  %zero = sea.const 0 : i32
  sea.br ^loop(%zero, %zero : i32, i32)
^loop(%i : i32, %prev : i32):
  %x = sea.nondet "nondet_u32" [0] : i32
  %isfirst = sea.icmp eq, %i, %zero : i32
  %same = sea.icmp eq, %x, %prev : i32
  %ok = sea.or %isfirst, %same : i1
  sea.assert %ok
  %one = sea.const 1 : i32
  %next = sea.add %i, %one : i32
  %c3 = sea.const 3 : i32
  %more = sea.icmp ult, %next, %c3 : i32
  sea.cond_br %more, ^loop(%next, %x : i32, i32), ^done
^done:
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
