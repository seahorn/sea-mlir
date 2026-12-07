// RUN: not sea-opt --sea-lcssa %s 2>&1 | FileCheck %s --check-prefix=LCSSA
// RUN: not sea-opt --sea-split-critical-edges %s 2>&1 | FileCheck %s --check-prefix=SCE
// RUN: not sea-opt --sea-prune-edges %s 2>&1 | FileCheck %s --check-prefix=PRUNE
// RUN: not sea-opt --sea-merge-asserts %s 2>&1 | FileCheck %s --check-prefix=MERGE
// RUN: not sea-opt --sea-recover-asserts %s 2>&1 | FileCheck %s --check-prefix=RECOVER
// RUN: not sea-opt --sea-unroll=bound=3 %s 2>&1 | FileCheck %s --check-prefix=UNROLL
// RUN: sea-opt --sea-inline-loops --sea-lcssa %s | FileCheck %s --check-prefix=INLINED

// Passes that rewrite CFG edges refuse a sea.loop, whose exit edges take
// no operands (docs/design/PureLoops.md): sea-lcssa when a value would
// leave a CFG loop on such an edge (here %i, used after the loop),
// sea-split-critical-edges, sea-prune-edges, sea-merge-asserts and
// sea-recover-asserts always
// (the landing and exit blocks would be branch targets inside the body);
// sea-unroll refuses any sea.loop (a loop's copies would need contexts on its body sites).
// After sea-inline-loops they run as on any CFG.
// LCSSA: lcssa.loop-exit
// SCE: split-critical-edges.loop-op
// PRUNE: prune-edges.loop-op
// MERGE: merge-asserts.loop-op
// RECOVER: recover-asserts.loop-op
// UNROLL: unroll.loop-op
// INLINED-NOT: sea.loop
// INLINED: sea.halt
sea.program @incfg {
  %z = sea.const 0 : i32
  sea.br ^h(%z : i32)
^h(%i: i32):
  %two = sea.const 2 : i32
  %lt = sea.icmp ult, %i, %two : i32
  sea.cond_br %lt, ^b, ^done(%i : i32)
^b:
  %one = sea.const 1 : i32
  %i1 = sea.add %i, %one : i32
  %z2 = sea.const 0 : i32
  sea.loop iter(%z2 : i32) ins(%i1 : i32) exits [^h, ^done] {
  ^h2(%j: i32, %i1_: i32):
    %two2 = sea.const 2 : i32
    %l2 = sea.icmp ult, %j, %two2 : i32
    sea.cond_br %l2, ^b2, ^o2
  ^b2:
    %v = sea.nondet "v" [7] : i32
    %one2 = sea.const 1 : i32
    %j1 = sea.add %j, %one2 : i32
    %c9 = sea.const 9 : i32
    %brk = sea.icmp eq, %v, %c9 : i32
    sea.cond_br %brk, ^x, ^n
  ^x:
    sea.loop.exit 1 (%j : i32)
  ^n:
    sea.loop.next %j1 : i32
  ^o2:
    sea.loop.exit 0 (%i1_ : i32)
  }
^done(%r: i32):
  sea.print "r" %r : i32
  sea.print "i" %i : i32
  %k = sea.const 1 : i32
  %ok = sea.icmp ne, %r, %k : i32
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
