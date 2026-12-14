// RUN: sea-vc %s --seam --seam-stats --seam-check --program=split | FileCheck %s --check-prefixes=SPLIT,UNSAT,VALID
// RUN: sea-vc %s --mem=lambda --program=split | FileCheck %s --check-prefix=UNSAT
// REQUIRES: z3

// The mgen key rewrites of pair-key-in.mlir on a leaf of row.mgen-split
// (docs/design/BoxSet.md, "Pair keys"): a placed program (no --lower)
// whose read key is a block argument, the key of a's offset j on one edge
// and of b's on the other. The leaf of b is apart (shadow.key-apart, a
// skip); the leaf of a stays open and its alignment and count tests are
// on the offsets (shadow.key-aligned, shadow.key-in). The run: stride 4,
// count 16 through sea-lower-shadow's clamp; cell (a, 4t) holds t + 1.
// The verdict is the one of --mem=lambda.

// SPLIT: seam.rule.row.mgen-split: 1
// SPLIT: seam.rule.shadow.key-aligned: {{[1-9]}}
// SPLIT: seam.rule.shadow.key-in: {{[1-9]}}
// UNSAT: result: unsat
// VALID: seam-check: {{.*}} invalid=0

module {
  sea.program @split {
    %0 = sea.const 4611686018427387904 : i64
    %z = sea.const 0 : i8
    %c64 = sea.const 64 : i64
    %c2 = sea.const 2 : i64
    %c3 = sea.const 3 : i64
    %c0 = sea.const 0 : i64
    %one = sea.const 1 : i8
    %a = sea.segment "stack.3" base 3221224960 : i64 size 256 : i64 align 8 kind "stack" : !sea.addr<64>
    %b = sea.segment "stack.4" base 3221224448 : i64 size 256 : i64 align 8 kind "stack" : !sea.addr<64>
    %n = sea.const 16 : i64
    %c = sea.nondet "c" [2] : i1
    %j = sea.nondet "j" [3] : i64
    %s0 = sea.mem.const %z shadow : !sea.mem<!sea.key<64>, i8, keyed>
    %small = sea.icmp ule, %n, %c64 : i64
    sea.assume %small
    %o0 = sea.zext %c0 : i64 to i65
    %ka = sea.shadow.key %a, %o0 : !sea.addr<64>, i65 -> !sea.key<64>
    %lt = sea.icmp ult, %n, %0 : i64
    %nn = sea.select %lt, %n, %0 : i64
    %s1 = sea.box.set %s0[%ka] (%t) = 0 to %nn stride 4 {
      %v = sea.trunc %t : i64 to i8
      %v1 = sea.add %v, %one : i8
      sea.yield %v1 : i8
    } inplace : !sea.mem<!sea.key<64>, i8, keyed>
    %m = sea.shl %n, %c2 : i64
    %inr = sea.icmp ult, %j, %m : i64
    sea.assume %inr
    %oj = sea.zext %j : i64 to i65
    %kj = sea.shadow.key %a, %oj : !sea.addr<64>, i65 -> !sea.key<64>
    %kb = sea.shadow.key %b, %oj : !sea.addr<64>, i65 -> !sea.key<64>
    sea.cond_br %c, ^ba, ^bb
  ^ba:
    sea.br ^bb1(%kj : !sea.key<64>)
  ^bb:
    sea.br ^bb1(%kb : !sea.key<64>)
  ^bb1(%k: !sea.key<64>):
    %x = sea.load %s1[%k] : !sea.mem<!sea.key<64>, i8, keyed> -> i8
    %cc = sea.lshr %j, %c2 : i64
    %ct = sea.trunc %cc : i64 to i8
    %ct1 = sea.add %ct, %one : i8
    %lo = sea.and %j, %c3 : i64
    %al = sea.icmp eq, %lo, %c0 : i64
    %want0 = sea.select %al, %ct1, %z : i8
    %want = sea.select %c, %want0, %z : i8
    %e = sea.icmp eq, %x, %want : i8
    sea.assert %e
    sea.halt
  }
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
