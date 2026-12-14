// The loop write rule pair of one loop in sea-summarize-loops
// (docs/design/LoopWriteRules.md, sections 4.3, 4.4 and 6): the rank
// declaration and its obligation at loop.next, the write-once claim of
// instrument-only (a shadow memory in the loop's state), the pair program
// (copy A from a fresh state marks its writes in a ghost G, copy B from a
// fresh state of a larger rank checks its writes against G; the asserts of
// the copies become assumes), the manifest (roles rank / once / pair, the
// pair program's entry with rests_on), and each refusal, an error per
// loop with the manifest still written.
// RUN: rm -rf %t && split-file --leading-lines %s %t
// DEFINE: %{rules} = sea-opt --mlir-print-debuginfo --sea-stamp-block-ids --sea-summarize-loops

// instrument-only: P', with the rank obligation and the write-once claim:
// W = sea.mem.const 0 shadow, the last state component; before the write
// an assert that its bytes are unmarked in W, then W marks them; every
// loop.next passes the marked W.
// RUN: %{rules}='pair=1 instrument-only=true manifest=%t/p.json' %t/px.mlir -o %t/p.mlir
// RUN: sea-opt %t/p.mlir | FileCheck %s --check-prefix=P
// RUN: FileCheck %s --check-prefix=PMAN < %t/p.json
// P: %[[W0:[0-9]+]] = sea.mem.const %{{[0-9]+}} shadow
// P-NEXT: sea.loop iter(%{{[0-9]+}}, %{{[0-9]+}}, %[[W0]] : i32, !sea.mem<!sea.ptr<64>, i8>, !sea.mem<!sea.ptr<64>, i8>)
// P-NEXT: ^bb0(%[[I:[^:]+]]: i32, %[[M:[^:]+]]: !sea.mem<!sea.ptr<64>, i8>, %[[W:[^:]+]]: !sea.mem<!sea.ptr<64>, i8>, %[[N:[^:]+]]: i32, %{{[^:]+}}: !sea.ptr<64>):
// P-NEXT: %[[RNK:[0-9]+]] = sea.call @px.loop.1.rank(%[[I]], %[[N]]) : (i32, i32) -> i64
// P: %[[Z:[0-9]+]] = sea.const 0 : i8
// P-NEXT: %[[ONE:[0-9]+]] = sea.const 1 : i8
// P: %[[PTR:[0-9]+]] = sea.ptr.index
// P-NEXT: %[[BOX:[0-9]+]] = sea.box.all (%[[T:[^)]+]]) = (0) to (%[[LEN:[0-9]+]]) {
// P-NEXT: %[[Q:[0-9]+]] = sea.ptr.add %[[PTR]], %[[T]]
// P-NEXT: %[[X:[0-9]+]] = sea.load %[[W]][%[[Q]]]
// P-NEXT: sea.icmp eq, %[[X]], %[[Z]] : i8
// P: sea.assert %[[BOX]]
// P-NEXT: %[[W1:[0-9]+]] = sea.memset %[[W]][%[[PTR]]], %[[ONE]], %[[LEN]] inplace
// P-NEXT: %[[M1:[0-9]+]] = sea.memset %[[M]][%[[PTR]]]
// rank(s) <u rank(s') at loop.next.
// P: %[[I1:[0-9]+]] = sea.add %[[I]]
// P-NEXT: %[[RNK1:[0-9]+]] = sea.call @px.loop.1.rank(%[[I1]], %[[N]])
// P-NEXT: %[[LT:[0-9]+]] = sea.icmp ult, %[[RNK]], %[[RNK1]] : i64
// P-NEXT: sea.assert %[[LT]]
// P-NEXT: sea.loop.next %[[I1]], %[[M1]], %[[W1]]
// The exit passes no W; inv takes W as a state component.
// P: sea.loop.exit 0(%[[I]], %[[M]] : i32, !sea.mem<!sea.ptr<64>, i8>)
// P: } inv {
// P-NEXT: ^bb0(%{{[^:]+}}: i32, %{{[^:]+}}: !sea.mem<!sea.ptr<64>, i8>, %{{[^:]+}}: !sea.mem<!sea.ptr<64>, i8>, %{{[^:]+}}: i32, %{{[^:]+}}: !sea.ptr<64>):
// P-NOT: sea.program @px.pair
// P: sea.func private @px.loop.1.rank(i32, i32) -> i64 attributes {sea.summary.generated = {head = "1", program = "px", role = "rank"}}
// PMAN: "at_name": "sea.loop.once",
// PMAN-NEXT: "role": "once"
// PMAN: "at_name": "sea.loop.rank",
// PMAN-NEXT: "role": "rank"
// PMAN: "name": "px.loop.1.rank",
// PMAN: "role": "rank"
// PMAN: "rule": "pair",
// PMAN-NEXT: "status": "applied"
// PMAN: "status": "instrumented",

// Summarized: the rank assert in the iteration program, and the pair
// program @px.pair.1 after it.
// RUN: %{rules}='pair=1 strip-markers=true manifest=%t/s.json' %t/px.mlir -o %t/s.mlir
// RUN: sea-opt %t/s.mlir | FileCheck %s --check-prefix=S
// RUN: FileCheck %s --check-prefix=SMAN < %t/s.json
// S-LABEL: sea.program @px {
// S: sea.call @px.loop.1.rank
// S: sea.assert
// S-LABEL: sea.program @px.pair.1 attributes {sea.pair_iteration
// The prefix, then A: a fresh state with Inv; the loop's block keeps its
// ids.
// S: %[[N:[0-9]+]] = sea.nondet "n" [1] : i32
// S: %[[A:[0-9]+]] = sea.alloca
// S: %[[SA:[0-9]+]] = sea.nondet "sea.pair.a.state" [5] : i32
// S-NEXT: %[[MA:[0-9]+]] = sea.mem.nondet "sea.pair.a.state" [6]
// S-NEXT: %[[INVA:[0-9]+]] = sea.icmp ule, %[[SA]], %[[N]] : i32
// S-NEXT: sea.assume %[[INVA]]
// S-NEXT: sea.br ^bb1(%[[SA]], %[[MA]], %[[N]], %[[A]] : {{.*}}) {sea.block_ids = ["0"]}
// A's body: G unmarked at the top of A, marked after each write; the
// body's site renumbered (4 -> 7); its asserts assumed.
// S: ^bb1(
// S-NEXT: %[[GZ:[0-9]+]] = sea.const 0 : i8
// S-NEXT: %[[G0:[0-9]+]] = sea.mem.const %[[GZ]] shadow
// S: %[[GONE:[0-9]+]] = sea.const 1 : i8
// S-NEXT: sea.nondet "v" [7] : i8
// S-NEXT: %[[LA:[0-9]+]] = sea.const 4 : i64
// S-NEXT: %[[PA:[0-9]+]] = sea.ptr.index
// S-NEXT: sea.memset
// S-NEXT: %[[G1:[0-9]+]] = sea.memset %[[G0]][%[[PA]]], %[[GONE]], %[[LA]] inplace
// S: sea.assume
// A's loop.next continues to B with G, its exit is unreachable.
// S-NEXT: sea.br ^[[BENTRY:bb[0-9]+]](%[[G1]] : {{.*}}) {sea.block_ids = ["2"]}
// S: sea.unreachable {sea.block_ids = ["3"]}
// B: a fresh state with Inv and rank(s_a) <u rank(s_b).
// S: ^[[BENTRY]](%[[GB:[0-9]+]]: !sea.mem{{.*}}):
// S-NEXT: %[[SB:[0-9]+]] = sea.nondet "sea.pair.b.state" [8] : i32
// S-NEXT: sea.mem.nondet "sea.pair.b.state" [9]
// S-NEXT: %[[INVB:[0-9]+]] = sea.icmp ule, %[[SB]], %[[N]] : i32
// S-NEXT: sea.assume %[[INVB]]
// S-NEXT: %[[RA:[0-9]+]] = sea.call @px.loop.1.rank(%[[SA]], %[[N]])
// S-NEXT: %[[RB:[0-9]+]] = sea.call @px.loop.1.rank(%[[SB]], %[[N]])
// S-NEXT: %[[LT:[0-9]+]] = sea.icmp ult, %[[RA]], %[[RB]] : i64
// S-NEXT: sea.assume %[[LT]]
// S-NEXT: sea.br {{.*}} {sea.block_ids = ["0.pb0"]}
// B's body: before the write, its bytes are unmarked in G; B's blocks get
// derived ids; loop.next and loop.exit halt.
// S: sea.cond_br %{{[0-9]+}}, ^bb{{[0-9]+}}, ^bb{{[0-9]+}} {sea.block_ids = ["1.b"]}
// S: sea.nondet "v" [10] : i8
// S: %[[PB:[0-9]+]] = sea.ptr.index
// S-NEXT: %[[BOX:[0-9]+]] = sea.box.all (%[[T:[^)]+]]) = (0) to (%{{[0-9]+}}) {
// S-NEXT: %[[Z:[0-9]+]] = sea.const 0 : i8
// S-NEXT: %[[Q:[0-9]+]] = sea.ptr.add %[[PB]], %[[T]]
// S-NEXT: %[[X:[0-9]+]] = sea.load %[[GB]][%[[Q]]]
// S-NEXT: sea.icmp eq, %[[X]], %[[Z]] : i8
// S: sea.assert %[[BOX]]
// S-NEXT: sea.memset
// S-NOT: sea.assert
// S: sea.halt {sea.block_ids = ["2.b"]}
// S: sea.halt {sea.block_ids = ["3.b"]}
// The code after the loop is gone (only the exits reach it).
// S-NOT: sea.const 10 : i32
// S: sea.func private @px.loop.1.rank
// SMAN: "rule": "pair",
// SMAN-NEXT: "status": "applied"
// SMAN: "px.pair.1": {
// SMAN-NEXT: "asserts": [
// SMAN-NEXT: {
// SMAN-NEXT: "at": "{{.*}}px.mlir:{{[0-9]+}}:11",
// SMAN-NEXT: "at_name": "sea.pair.disjoint",
// SMAN-NEXT: "role": "pair"
// SMAN: "fresh_sites": {
// SMAN-NEXT: "a": [
// SMAN-NEXT: 5,
// SMAN-NEXT: 6
// SMAN-NEXT: ],
// SMAN-NEXT: "b": [
// SMAN-NEXT: 8,
// SMAN-NEXT: 9
// SMAN: "iteration_sites": {
// SMAN-NEXT: "a": [
// SMAN-NEXT: 7
// SMAN-NEXT: ],
// SMAN-NEXT: "b": [
// SMAN-NEXT: 10
// SMAN-NEXT: ],
// SMAN-NEXT: "body": [
// SMAN-NEXT: 4
// SMAN: "kind": "pair",
// SMAN-NEXT: "loops": [
// SMAN-NEXT: {
// SMAN-NEXT: "head": "1",
// SMAN-NEXT: "program": "px"
// SMAN: "prefix_loops": [],
// The pair program rests on every assert of the iteration program (the
// assumed ones listed once, by location), on its in-bounds check, and on
// the pair program's own.
// SMAN-NEXT: "rests_on": [
// SMAN-NEXT: {
// SMAN-NEXT: "asserts": "all",
// SMAN-NEXT: "assumed": [
// SMAN-NEXT: {
// SMAN-NEXT: "at": "{{.*}}px.mlir:{{[0-9]+}}:5",
// SMAN-NEXT: "at_name": "sea.loop.rank"
// SMAN-NEXT: }
// SMAN-NEXT: ],
// SMAN-NEXT: "dropped": [],
// SMAN-NEXT: "program": "px"
// SMAN-NEXT: },
// SMAN-NEXT: {
// SMAN-NEXT: "check": "check-inb",
// SMAN-NEXT: "program": "px"
// SMAN-NEXT: },
// SMAN-NEXT: {
// SMAN-NEXT: "check": "check-inb",
// SMAN-NEXT: "program": "px.pair.1"

// Refusals: one error per loop; the manifest lists each loop as refused;
// the pass fails.
// RUN: not %{rules}='generate=inv pair=1 strip-markers=true manifest=%t/r.json' %t/refuse.mlir -o %t/r.mlir 2> %t/r.err
// RUN: FileCheck %s --check-prefix=REF < %t/r.err
// RUN: FileCheck %s --check-prefix=REFMAN < %t/r.json
// REF-DAG: loop 1 of program @twoblocks refused: the updates are in more than one block {{.*}}[summarize.pair-cfg]
// REF-DAG: loop 1 of program @rotated refused: an update lies on a path to a sea.loop.exit {{.*}}[summarize.pair-cfg]
// REF-DAG: loop 1 of program @skip refused: the block of the updates does not dominate every sea.loop.next {{.*}}[summarize.pair-cfg]
// REF-DAG: loop 1 of program @scatter refused: a write's offset or length is not a function of the head's arguments {{.*}}[summarize.write-not-state]
// REFMAN-DAG: "refusal": "summarize.pair-cfg",
// REFMAN-DAG: "refusal": "summarize.write-not-state",
// REFMAN-NOT: "status": "summarized"

// A loop without a summary before the pair's loop (the prefix cannot
// summarize it), and a module that has the pair program's name already.
// RUN: not %{rules}='pair=5,1 strip-markers=true manifest=%t/r2.json' %t/prefix.mlir -o %t/r2.mlir 2> %t/r2.err
// RUN: FileCheck %s --check-prefix=PRE < %t/r2.err
// PRE-DAG: loop 5 of program @pre refused: a sea.loop before it has no summary, or one that sea-summarize-loops refuses{{.*}}[summarize.pair-prefix-loop]
// PRE-DAG: loop 1 of program @px refused: the module has a symbol @px.pair.1 already {{.*}}[summarize.rule-name-clash]

// Two loops joined by `+` for a rule that takes one loop (footprint):
// named.
// RUN: not %{rules}='footprint=1+5 strip-markers=true manifest=%t/r3.json' %t/prefix.mlir -o %t/r3.mlir 2>&1 | FileCheck %s --check-prefix=PLUS
// PLUS: head id '1+5' names no sea.loop of the module {{.*}}of the rules only pair and effect take several loops, <h1>+<h2>) [summarize.rule-head]

//--- px.mlir
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @px {
  %n = sea.nondet "n" [1] : i32
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %m0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^done] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.nondet "v" [4] : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [4] offset 0 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%i, %m : i32, !m)
  } inv {
  ^bb0(%si: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^done(%ri: i32, %rm: !m):
  %ten = sea.const 10 : i32
  %le = sea.icmp ule, %ri, %ten : i32
  sea.assert %le
  sea.halt
}

//--- refuse.mlir
!m = !sea.mem<!sea.ptr<64>, i8>

// two writes in two blocks: pair-cfg
sea.program @twoblocks {
  %n = sea.nondet "n" [1] : i32
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %m0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^done] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %p = sea.ptr.index %a_ [%i] strides [2] offset 0 : !sea.ptr<64>, i32
    %m1 = sea.store %m[%p], %v inplace : !m, i8
    sea.br ^more
  ^more:
    %q = sea.ptr.index %a_ [%i] strides [2] offset 1 : !sea.ptr<64>, i32
    %m2 = sea.store %m1[%q], %v inplace : !m, i8
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m2 : i32, !m
  ^out:
    sea.loop.exit 0 (%i, %m : i32, !m)
  }
^done(%ri: i32, %rm: !m):
  sea.halt
}

// a rotated loop: the write, then the test; the write is on the path to
// the exit: pair-cfg
sea.program @rotated {
  %n = sea.nondet "n" [1] : i32
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %m0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^done] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %v = sea.const 1 : i8
    %p = sea.ptr.index %a_ [%i] strides [1] offset 0 : !sea.ptr<64>, i32
    %m1 = sea.store %m[%p], %v inplace : !m, i8
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    %lt = sea.icmp ult, %i1, %n_ : i32
    sea.cond_br %lt, ^next, ^out
  ^next:
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%i1, %m1 : i32, !m)
  }
^done(%ri: i32, %rm: !m):
  sea.halt
}

// the write's block does not dominate the second loop.next: pair-cfg
sea.program @skip {
  %n = sea.nondet "n" [1] : i32
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %m0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^done] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %odd = sea.trunc %i : i32 to i1
    sea.cond_br %odd, ^write, ^plain
  ^write:
    %v = sea.const 1 : i8
    %p = sea.ptr.index %a_ [%i] strides [1] offset 0 : !sea.ptr<64>, i32
    %m1 = sea.store %m[%p], %v inplace : !m, i8
    sea.loop.next %i1, %m1 : i32, !m
  ^plain:
    sea.loop.next %i1, %m : i32, !m
  ^out:
    sea.loop.exit 0 (%i, %m : i32, !m)
  }
^done(%ri: i32, %rm: !m):
  sea.halt
}

// an offset read from memory: write-not-state
sea.program @scatter {
  %n = sea.nondet "n" [1] : i32
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %t0 = sea.mem.nondet "t" [4] : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %m0 : i32, !m) ins(%n, %a, %t0 : i32, !sea.ptr<64>, !m) exits [^done] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>, %t: !m):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %pi = sea.ptr.index %a_ [%i] strides [1] offset 0 : !sea.ptr<64>, i32
    %k = sea.load %t[%pi] : !m -> i8
    %v = sea.const 1 : i8
    %p = sea.ptr.index %a_ [%k] strides [1] offset 0 : !sea.ptr<64>, i8
    %m1 = sea.store %m[%p], %v inplace : !m, i8
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%i, %m : i32, !m)
  }
^done(%ri: i32, %rm: !m):
  sea.halt
}

//--- prefix.mlir
!m = !sea.mem<!sea.ptr<64>, i8>

// a loop without a summary before the pair's loop: pair-prefix-loop
sea.program @pre {
  %n = sea.nondet "n" [1] : i32
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) ins(%n : i32) exits [^mid] {
  ^head(%i: i32, %n_: i32):
    %lt = sea.icmp ult, %i, %n_ : i32
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.cond_br %lt, ^next, ^out
  ^next:
    sea.loop.next %i1 : i32
  ^out:
    sea.loop.exit 0 (%i : i32)
  }
^mid(%k: i32):
  sea.loop iter(%c0, %m0 : i32, !m) ins(%k, %a : i32, !sea.ptr<64>) exits [^done] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %p = sea.ptr.index %a_ [%i] strides [1] offset 0 : !sea.ptr<64>, i32
    %m1 = sea.store %m[%p], %v inplace : !m, i8
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%i, %m : i32, !m)
  } inv {
  ^bb0(%si: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^done(%ri: i32, %rm: !m):
  sea.halt
}

// the module has a symbol of the pair program's name: rule-name-clash
sea.program @px {
  %n = sea.nondet "n" [1] : i32
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %m0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^done] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %p = sea.ptr.index %a_ [%i] strides [1] offset 0 : !sea.ptr<64>, i32
    %m1 = sea.store %m[%p], %v inplace : !m, i8
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%i, %m : i32, !m)
  } inv {
  ^bb0(%si: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^done(%ri: i32, %rm: !m):
  sea.halt
}
sea.program @px.pair.1 {
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
