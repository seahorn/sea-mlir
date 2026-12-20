// Fuzz block ids of sea.loop programs: every block of the program body and
// of every sea.loop body (nested ones too) has its own id, in the order of
// sea-stamp-block-ids (a block, then the body blocks of the sea.loop that
// ends it, then the next block). An inv region is no block a run enters:
// it has no id. The programs read no input, so every trial covers every
// block and edge.
// RUN: rm -rf %t && mkdir -p %t
// RUN: sea-run %s --program=nested --fuzz=5 --seed=1 --fuzz-coverage-out=%t/nested.cov | FileCheck %s --check-prefix=NSTAT
// RUN: FileCheck %s --check-prefix=NESTED < %t/nested.cov
// The ids agree with sea-stamp-block-ids: with both orders the entry is 0
// and the block after the outer loop is the last one.
// RUN: sea-opt --pass-pipeline='builtin.module(sea.program(sea-stamp-block-ids))' %s | FileCheck %s --check-prefix=STAMP
// --fuzz-serve: the new blocks of one run are distinct, with the same total.
// RUN: echo '{"inputs": {}}' | sea-run %s --program=nested --fuzz-serve | FileCheck %s --check-prefix=SERVE
// --fuzz-reachable reads a block's coverage by the same ids: ^dead, after
// the loop, is not entered (r = 2) and the file calls it unreachable; at
// its position in the program body (2) is the loop's ^b, which is entered.
// RUN: sea-run %s --program=reach --reach-targets=blocks | grep '^reach: ' | sed -e 's/ not-reached / unreachable /' -e 's/ reached / reachable /' > %t/reach.txt
// RUN: sea-run %s --program=reach --fuzz=5 --seed=1 --fuzz-reachable=%t/reach.txt | FileCheck %s --check-prefix=REACH

// NSTAT: fuzz.coverage: blocks=9 blocks-total=9 edges=11
// NESTED: totals: blocks-total=9
// NESTED-NEXT: block: 0
// NESTED-NEXT: block: 1
// NESTED-NEXT: block: 2
// NESTED-NEXT: block: 3
// NESTED-NEXT: block: 4
// NESTED-NEXT: block: 5
// NESTED-NEXT: block: 6
// NESTED-NEXT: block: 7
// NESTED-NEXT: block: 8
// NESTED-NEXT: edge: -1 0
// NESTED-NEXT: edge: 0 1
// NESTED-NEXT: edge: 1 2
// NESTED-NEXT: edge: 1 7
// NESTED-NEXT: edge: 2 3
// NESTED-NEXT: edge: 3 4
// NESTED-NEXT: edge: 3 5
// NESTED-NEXT: edge: 4 3
// NESTED-NEXT: edge: 5 6
// NESTED-NEXT: edge: 6 1
// NESTED-NEXT: edge: 7 8
// NESTED-NOT: block:
// NESTED-NOT: edge:
// STAMP-LABEL: sea.program @nested
// STAMP: sea.loop {{.*}}sea.block_ids = ["0"]
// STAMP: sea.cond_br {{.*}}sea.block_ids = ["1"]
// STAMP: sea.loop {{.*}}sea.block_ids = ["2"]
// STAMP: sea.cond_br {{.*}}sea.block_ids = ["3"]
// STAMP: sea.loop.next {{.*}}sea.block_ids = ["4"]
// STAMP: sea.loop.exit {{.*}}sea.block_ids = ["5"]
// STAMP: sea.yield
// STAMP: sea.loop.next {{.*}}sea.block_ids = ["6"]
// STAMP: sea.loop.exit {{.*}}sea.block_ids = ["7"]
// STAMP: sea.halt {{.*}}sea.block_ids = ["8"]
// SERVE: {"kind":"response","request":1,"status":"halted",{{.*}}"new":{"blocks":[0,1,2,3,4,5,6,7,8],{{.*}}"coverage":{"blocks":9,"blocks_total":9,
// REACH: fuzz.reachable: covered=4 reachable=4 unreachable=1 unknown=0 unknown-covered=0 unlisted=0
sea.program @nested {
  %z = sea.const 0 : i32
  sea.loop iter(%z : i32) exits [^done] {
  ^h(%i: i32):
    %two = sea.const 2 : i32
    %lt = sea.icmp ult, %i, %two : i32
    sea.cond_br %lt, ^b, ^o
  ^b:
    %z2 = sea.const 0 : i32
    sea.loop iter(%z2 : i32) exits [^inner_done] {
    ^h2(%j: i32):
      %two2 = sea.const 2 : i32
      %l2 = sea.icmp ult, %j, %two2 : i32
      sea.cond_br %l2, ^b2, ^o2
    ^b2:
      %one = sea.const 1 : i32
      %j1 = sea.add %j, %one : i32
      sea.loop.next %j1 : i32
    ^o2:
      sea.loop.exit 0
    } inv {
    ^bb0(%j: i32):
      %t = sea.const 1 : i1
      sea.yield %t
    }
  ^inner_done:
    %one = sea.const 1 : i32
    %i1 = sea.add %i, %one : i32
    sea.loop.next %i1 : i32
  ^o:
    sea.loop.exit 0
  }
^done:
  sea.halt
}

sea.program @reach {
  %z = sea.const 0 : i8
  sea.loop iter(%z : i8) exits [^after] {
  ^h(%i: i8):
    %two = sea.const 2 : i8
    %lt = sea.icmp ult, %i, %two : i8
    sea.cond_br %lt, ^b, ^o
  ^b:
    %one = sea.const 1 : i8
    %i1 = sea.add %i, %one : i8
    sea.loop.next %i1 : i8
  ^o:
    sea.loop.exit 0 (%i : i8)
  }
^after(%r: i8):
  %two2 = sea.const 2 : i8
  %c = sea.icmp ult, %r, %two2 : i8
  sea.cond_br %c, ^dead, ^live
^dead:
  sea.br ^end
^live:
  sea.br ^end
^end:
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
