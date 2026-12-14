// The loop write rule pair of two loops, pair=<h1>+<h2>, in
// sea-summarize-loops (docs/design/LoopWriteRules.md, sections 4.3, 4.4
// and 6, Theorem P2): the pair program (copy A of the first loop's body
// marks its writes in G and goes to B from its sea.loop.next and from its
// sea.loop.exit, copy B of the second loop's body checks its writes
// against G; no rank), the write-once claim of instrument-only over both
// loops (a shadow memory through the first loop's exits into the second
// loop's state), the manifest, and each refusal, an error per pair with
// the manifest still written.
// RUN: rm -rf %t && split-file --leading-lines %s %t
// DEFINE: %{rules} = sea-opt --mlir-print-debuginfo --sea-stamp-block-ids --sea-summarize-loops

// instrument-only: W starts before the first loop, in its state; each
// loop checks and marks its write; the first loop's exit passes W, which
// enters the second loop's state.
// RUN: %{rules}='pair=1+5 instrument-only=true manifest=%t/p.json' %t/ok.mlir -o %t/p.mlir
// RUN: sea-opt %t/p.mlir | FileCheck %s --check-prefix=P
// RUN: FileCheck %s --check-prefix=PMAN < %t/p.json
// P: %[[W0:[0-9]+]] = sea.mem.const %{{[0-9]+}} shadow
// P-NEXT: sea.loop iter(%{{[0-9]+}}, %{{[0-9]+}}, %[[W0]] : {{.*}}) exits[^[[MID:bb[0-9]+]]]
// P-NEXT: ^bb0(%{{[^:]+}}: i32, %[[M:[^:]+]]: !sea.mem<!sea.ptr<64>, i8>, %[[W:[^:]+]]: !sea.mem<!sea.ptr<64>, i8>,
// P: %[[X:[0-9]+]] = sea.load %[[W]]
// P: sea.assert
// P-NEXT: %[[W1:[0-9]+]] = sea.memset %[[W]]
// P: sea.loop.next %{{[0-9]+}}, %{{[0-9]+}}, %[[W1]] :
// P: sea.loop.exit 0(%[[M]], %[[W]] : !sea.mem<!sea.ptr<64>, i8>, !sea.mem<!sea.ptr<64>, i8>)
// P: ^[[MID]](%[[MM:[0-9]+]]: !sea.mem<!sea.ptr<64>, i8>, %[[WM:[0-9]+]]: !sea.mem<!sea.ptr<64>, i8>):
// P-NEXT: sea.loop iter(%{{[0-9]+}}, %[[MM]], %[[WM]] :
// P-NEXT: ^bb0(%{{[^:]+}}: i32, %[[M2:[^:]+]]: !sea.mem<!sea.ptr<64>, i8>, %[[W2:[^:]+]]: !sea.mem<!sea.ptr<64>, i8>,
// P: sea.load %[[W2]]
// P: sea.assert
// P-NEXT: %[[W3:[0-9]+]] = sea.memset %[[W2]]
// P: sea.loop.next %{{[0-9]+}}, %{{[0-9]+}}, %[[W3]] :
// The second loop's exit passes no W.
// P: sea.loop.exit 0(%[[M2]] : !sea.mem<!sea.ptr<64>, i8>)
// P-NOT: sea.program @hv.pair
// Both loops list the rule and their sea.loop.once assert.
// PMAN: "at_name": "sea.loop.once",
// PMAN-NEXT: "role": "once"
// PMAN: "head": "1",
// PMAN: "heads": [
// PMAN-NEXT: "1",
// PMAN-NEXT: "5"
// PMAN-NEXT: ],
// PMAN-NEXT: "rule": "pair",
// PMAN-NEXT: "status": "applied"
// PMAN: "at_name": "sea.loop.once",
// PMAN-NEXT: "role": "once"
// PMAN: "head": "5",
// PMAN: "rule": "pair",
// PMAN-NEXT: "status": "applied"

// Summarized: the pair program @hv.pair.1.5, A from the first loop's body,
// B from the second's.
// RUN: %{rules}='pair=1+5 strip-markers=true manifest=%t/s.json' %t/ok.mlir -o %t/s.mlir
// RUN: sea-opt %t/s.mlir | FileCheck %s --check-prefix=S
// RUN: FileCheck %s --check-prefix=SMAN < %t/s.json
// RUN: FileCheck %s --check-prefix=SRULE < %t/s.json
// Both loops' entries name the pair program.
// SRULE: "head": "1",
// SRULE: "heads": [
// SRULE: "pair_program": "hv.pair.1.5",
// SRULE-NEXT: "rule": "pair",
// SRULE-NEXT: "status": "applied"
// SRULE: "head": "5",
// SRULE: "pair_program": "hv.pair.1.5",
// S-LABEL: sea.program @hv.pair.1.5 attributes {sea.pair_iteration
// S: %[[N:[0-9]+]] = sea.and
// S: %[[SA:[0-9]+]] = sea.nondet "sea.pair.a.state" [6] : i32
// S-NEXT: sea.mem.nondet "sea.pair.a.state" [7]
// S-NEXT: %[[INVA:[0-9]+]] = sea.icmp ule, %[[SA]], %[[N]] : i32
// S-NEXT: sea.assume %[[INVA]]
// S-NEXT: sea.br ^bb1({{.*}}) {sea.block_ids = ["0"]}
// G unmarked at the top of A, marked after the write.
// S: ^bb1(
// S-NEXT: %[[GZ:[0-9]+]] = sea.const 0 : i8
// S-NEXT: %[[G0:[0-9]+]] = sea.mem.const %[[GZ]] shadow
// S: sea.nondet "v" [8] : i8
// S: %[[G1:[0-9]+]] = sea.memset %[[G0]]
// A's sea.loop.next goes to B with the marked G, its exit (no write on
// that path) with the unmarked G.
// S: sea.br ^[[BENTRY:bb[0-9]+]](%[[G1]] : {{.*}}) {sea.block_ids = ["2"]}
// S: sea.br ^[[BENTRY]](%[[G0]] : {{.*}}) {sea.block_ids = ["3"]}
// B: the second loop's fresh state and invariant, no rank.
// S: ^[[BENTRY]](%[[GB:[0-9]+]]: !sea.mem{{.*}}):
// S-NEXT: sea.nondet "sea.pair.b.state" [9] : i32
// S-NEXT: sea.mem.nondet "sea.pair.b.state" [10]
// S-NEXT: %[[INVB:[0-9]+]] = sea.icmp ule
// S-NEXT: sea.assume %[[INVB]]
// S-NEXT: sea.br {{.*}} {sea.block_ids = ["0.pb0"]}
// S: {sea.block_ids = ["5.b"]}
// S: sea.nondet "v" [11] : i8
// S: %[[PB:[0-9]+]] = sea.ptr.index {{.*}} offset 4
// S-NEXT: %[[BOX:[0-9]+]] = sea.box.all
// S-NEXT: sea.const 0 : i8
// S-NEXT: %[[Q:[0-9]+]] = sea.ptr.add %[[PB]]
// S-NEXT: sea.load %[[GB]][%[[Q]]]
// S: sea.assert %[[BOX]]
// S: sea.halt {sea.block_ids = ["6.b"]}
// S: sea.halt {sea.block_ids = ["7.b"]}
// S-NOT: sea.loop
// SMAN: "hv.pair.1.5": {
// SMAN: "fresh_sites": {
// SMAN-NEXT: "a": [
// SMAN-NEXT: 6,
// SMAN-NEXT: 7
// SMAN: "b": [
// SMAN-NEXT: 9,
// SMAN-NEXT: 10
// The body sites of each loop and their copies, aligned.
// SMAN: "iteration_sites": {
// SMAN-NEXT: "a": [
// SMAN-NEXT: 8
// SMAN: "b": [
// SMAN-NEXT: 11
// SMAN: "body": [
// SMAN-NEXT: 4
// SMAN: "body_b": [
// SMAN-NEXT: 5
// SMAN: "kind": "pair",
// SMAN-NEXT: "loops": [
// SMAN-NEXT: {
// SMAN-NEXT: "head": "1",
// SMAN-NEXT: "program": "hv"
// SMAN-NEXT: },
// SMAN-NEXT: {
// SMAN-NEXT: "head": "5",
// SMAN-NEXT: "program": "hv"
// SMAN: "rests_on": [
// SMAN-NEXT: {
// SMAN-NEXT: "asserts": "all",
// SMAN: "check": "check-inb",
// SMAN-NEXT: "program": "hv"
// SMAN: "check": "check-inb",
// SMAN-NEXT: "program": "hv.pair.1.5"

// Three loops: one pair program per pair; a pair over a loop in between
// (1+9: the third loop's memory comes from the second loop's exit) is
// pair-chain; under instrument-only a loop in two pairs is refused.
// RUN: %{rules}='pair=1+5,5+9 strip-markers=true manifest=%t/t.json' %t/tri.mlir -o %t/t.mlir
// RUN: sea-opt %t/t.mlir | FileCheck %s --check-prefix=TRI
// TRI: sea.program @tri {
// TRI-DAG: sea.program @tri.pair.1.5 attributes {sea.pair_iteration
// TRI-DAG: sea.program @tri.pair.5.9 attributes {sea.pair_iteration
// RUN: not %{rules}='pair=1+9 strip-markers=true manifest=%t/t2.json' %t/tri.mlir -o %t/t2.mlir 2>&1 | FileCheck %s --check-prefix=TRICHAIN
// TRICHAIN: loops 1+9 of program @tri refused: the second loop's written memory does not descend from the first loop's exit memory {{.*}}[summarize.pair-chain]
// RUN: not %{rules}='pair=1+5,5+9 instrument-only=true manifest=%t/t3.json' %t/tri.mlir -o %t/t3.mlir 2> %t/t3.err
// RUN: FileCheck %s --check-prefix=TRIONCE < %t/t3.err
// TRIONCE-DAG: loops 1+5 of program @tri refused: a loop of it is in another pair of loops {{.*}}[summarize.pair-cfg]
// TRIONCE-DAG: loops 5+9 of program @tri refused: a loop of it is in another pair of loops {{.*}}[summarize.pair-cfg]

// Refusals: an error per pair, the manifest written, the pass fails.
// RUN: not %{rules}='pair=1+5 strip-markers=true manifest=%t/r.json' %t/refuse.mlir -o %t/r.mlir 2> %t/r.err
// RUN: FileCheck %s --check-prefix=REF < %t/r.err
// RUN: FileCheck %s --check-prefix=REFMAN < %t/r.json
// REF-DAG: loops 1+5 of program @chain refused: the second loop's written memory does not descend from the first loop's exit memory (sea.mem.nondet) {{.*}}[summarize.pair-chain]
// REF-DAG: loops 1+5 of program @operands refused: an input of the second loop is defined after the first loop {{.*}}[summarize.pair-operands]
// REF-DAG: loops 1+5 of program @joined refused: the first loop: the updates are in more than one block {{.*}}[summarize.pair-cfg]
// REFMAN: "chain": {
// REFMAN: "head": "1",
// REFMAN: "refusal": "summarize.pair-chain",
// REFMAN-NEXT: "rules": [
// REFMAN-NEXT: {
// REFMAN-NEXT: "heads": [
// REFMAN: "refusal": "summarize.pair-chain",
// REFMAN-NEXT: "rule": "pair",
// REFMAN-NEXT: "status": "refused"
// REFMAN: "head": "5",
// REFMAN: "refusal": "summarize.pair-chain",

// The first loop writes on a branch that joins before the test: its
// sea.loop.next and its sea.loop.exit are reached from the block of the
// update without that block dominating them. Accepting it would prove a
// program that writes bytes 0..3 twice (n = 0, c = 1: L1's exiting
// iteration and L2's first).
// RUN: not %{rules}='pair=1+8 strip-markers=true manifest=%t/j.json' %t/nondom.mlir -o %t/j.mlir 2>&1 | FileCheck %s --check-prefix=NONDOM
// NONDOM: loops 1+8 of program @nondom refused: the first loop: a sea.loop.next is reached from the block of the updates without that block dominating it {{.*}}[summarize.pair-cfg]

// The order: L2 before L1 is pair-chain (the second loop's memory does
// not come from the first's exit).
// RUN: not %{rules}='pair=5+1 strip-markers=true manifest=%t/o.json' %t/ok.mlir -o %t/o.mlir 2>&1 | FileCheck %s --check-prefix=ORDER
// ORDER: loops 5+1 of program @hv refused: the second loop's written memory does not descend from the first loop's exit memory (sea.mem.nondet) {{.*}}[summarize.pair-chain]

// A memset between the loops, then a branch to the second loop's block:
// the pair program is made; the write-once claim, which passes W from the
// first loop's exit block to the second loop directly, is refused.
// RUN: %{rules}='pair=1+6 strip-markers=true manifest=%t/a.json' %t/apart.mlir -o %t/a.mlir
// RUN: sea-opt %t/a.mlir | FileCheck %s --check-prefix=APART
// APART: sea.program @apart.pair.1.6 attributes {sea.pair_iteration
// RUN: not %{rules}='pair=1+6 instrument-only=true manifest=%t/a2.json' %t/apart.mlir -o %t/a2.mlir 2>&1 | FileCheck %s --check-prefix=APARTONCE
// APARTONCE: loops 1+6 of program @apart refused: the second loop is not in the block the first loop exits to {{.*}}[summarize.pair-cfg]

// A loop without a summary before the first loop (pair-prefix-loop), a
// pair whose first loop has no summary (rule-head), and a module that has
// the pair program's name already (rule-name-clash).
// RUN: not %{rules}='pair=5+9,1+5 strip-markers=true manifest=%t/x.json' %t/prefix.mlir -o %t/x.mlir 2> %t/x.err
// RUN: FileCheck %s --check-prefix=PRE < %t/x.err
// PRE-DAG: loops 5+9 of program @pre refused: a sea.loop before the first loop has no summary, or one that sea-summarize-loops refuses{{.*}}[summarize.pair-prefix-loop]
// PRE-DAG: loops 1+5 of program @pre refused: loop 1 has no summary and generate= is not given {{.*}}[summarize.rule-head]
// PRE-DAG: loops 1+5 of program @hv refused: the module has a symbol @hv.pair.1.5 already {{.*}}[summarize.rule-name-clash]

// Malformed and unmatched pairs.
// RUN: not %{rules}='pair=1+5+9 strip-markers=true manifest=%t/y.json' %t/ok.mlir -o %t/y.mlir 2>&1 | FileCheck %s --check-prefix=THREE
// THREE: sea-summarize-loops{pair}: '1+5+9' is not <h1>+<h2> with two different head ids (the rule pair takes one loop or two) [summarize.rule-head]
// RUN: not %{rules}='pair=1+1 strip-markers=true manifest=%t/y.json' %t/ok.mlir -o %t/y.mlir 2>&1 | FileCheck %s --check-prefix=SAMEHEAD
// SAMEHEAD: '1+1' is not <h1>+<h2> with two different head ids {{.*}}[summarize.rule-head]
// RUN: not %{rules}='pair=1+9 strip-markers=true manifest=%t/y.json' %t/ok.mlir -o %t/y.mlir 2>&1 | FileCheck %s --check-prefix=NOLOOP
// NOLOOP: head ids '1+9' name no two sea.loop of one program (loop names: sea-stamp-block-ids) [summarize.rule-head]

//--- ok.mlir
!m = !sea.mem<!sea.ptr<64>, i8>
// Two loops in sequence (use 3 of section 1.2, reduced): the first writes
// bytes 8 * i .. 8 * i + 3, the second 8 * j + 4 .. 8 * j + 7.
sea.program @hv {
  %nn = sea.nondet "n" [1] : i32
  %three = sea.const 3 : i32
  %n = sea.and %nn, %three : i32
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %m0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^mid] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.nondet "v" [4] : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [8] offset 0 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  } inv {
  ^bb0(%si: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^mid(%mm: !m):
  sea.loop iter(%c0, %mm : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^done] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.nondet "v" [5] : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [8] offset 4 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  } inv {
  ^bb0(%si: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^done(%rm: !m):
  sea.halt
}

//--- refuse.mlir
!m = !sea.mem<!sea.ptr<64>, i8>

// the second loop writes another memory: pair-chain
sea.program @chain {
  %nn = sea.nondet "n" [1] : i32
  %three = sea.const 3 : i32
  %n = sea.and %nn, %three : i32
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %m0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^mid] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [8] offset 0 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  } inv {
  ^bb0(%si: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^mid(%mm: !m):
  %mo = sea.mem.nondet "o" [4] : !m
  sea.loop iter(%c0, %mo : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^done] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [8] offset 4 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  } inv {
  ^bb0(%si: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^done(%rm: !m):
  sea.halt
}

// the second loop takes a pointer computed between the loops: pair-operands
sea.program @operands {
  %nn = sea.nondet "n" [1] : i32
  %three = sea.const 3 : i32
  %n = sea.and %nn, %three : i32
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %m0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^mid] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [8] offset 0 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  } inv {
  ^bb0(%si: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^mid(%mm: !m):
  %c4 = sea.const 4 : i64
  %a4 = sea.ptr.add %a, %c4 : !sea.ptr<64>, i64
  sea.loop iter(%c0, %mm : i32, !m) ins(%n, %a4 : i32, !sea.ptr<64>) exits [^done] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [8] offset 0 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  } inv {
  ^bb0(%si: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^done(%rm: !m):
  sea.halt
}

// the first loop writes in two blocks: pair-cfg
sea.program @joined {
  %nn = sea.nondet "n" [1] : i32
  %three = sea.const 3 : i32
  %n = sea.and %nn, %three : i32
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %m0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^mid] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [8] offset 0 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v, %len inplace : !m
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %q = sea.ptr.index %a_ [%i] strides [8] offset 2 : !sea.ptr<64>, i32
    %m2 = sea.memset %m1[%q], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m2 : i32, !m
  ^out:
    sea.loop.exit 0 (%m1 : !m)
  } inv {
  ^bb0(%si: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^mid(%mm: !m):
  sea.loop iter(%c0, %mm : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^done] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [8] offset 4 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  } inv {
  ^bb0(%si: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^done(%rm: !m):
  sea.halt
}

//--- nondom.mlir
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @nondom {
  %nn = sea.nondet "n" [1] : i32
  %three = sea.const 3 : i32
  %n = sea.and %nn, %three : i32
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %m0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^mid] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %c = sea.nondet "c" [4] : i1
    sea.cond_br %c, ^w, ^skip
  ^w:
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [8] offset 0 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v, %len inplace : !m
    sea.br ^join(%m1 : !m)
  ^skip:
    sea.br ^join(%m : !m)
  ^join(%mj: !m):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %mj : i32, !m
  ^out:
    sea.loop.exit 0 (%mj : !m)
  } inv {
  ^bb0(%si: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^mid(%mm: !m):
  sea.loop iter(%n, %mm : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^done] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %c4 = sea.const 4 : i32
    %lt = sea.icmp ult, %i, %c4 : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [8] offset 0 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  } inv {
  ^bb0(%si: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %k4 = sea.const 4 : i32
    %ok = sea.icmp ule, %si, %k4 : i32
    sea.yield %ok
  }
^done(%rm: !m):
  sea.halt
}

//--- apart.mlir
!m = !sea.mem<!sea.ptr<64>, i8>

// a memset between the loops, in another block than the second loop: pair-cfg for the write-once claim only
sea.program @apart {
  %nn = sea.nondet "n" [1] : i32
  %three = sea.const 3 : i32
  %n = sea.and %nn, %three : i32
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %m0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^mid] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [8] offset 0 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  } inv {
  ^bb0(%si: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^mid(%mm: !m):
  %z8 = sea.const 0 : i8
  %one = sea.const 1 : i64
  %mz = sea.memset %mm[%a], %z8, %one inplace : !m
  sea.br ^go
^go:
  sea.loop iter(%c0, %mz : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^done] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [8] offset 4 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  } inv {
  ^bb0(%si: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^done(%rm: !m):
  sea.halt
}

//--- prefix.mlir
!m = !sea.mem<!sea.ptr<64>, i8>

// a loop without a summary before the first loop: pair-prefix-loop
sea.program @pre {
  %nn = sea.nondet "n" [1] : i32
  %three = sea.const 3 : i32
  %n = sea.and %nn, %three : i32
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) ins(%n : i32) exits [^first] {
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
^first(%k: i32):
  sea.loop iter(%c0, %m0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^mid] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [8] offset 0 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  } inv {
  ^bb0(%si: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^mid(%mm: !m):
  sea.loop iter(%c0, %mm : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^done] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [8] offset 4 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  } inv {
  ^bb0(%si: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^done(%rm: !m):
  sea.halt
}

// the module has a symbol of the pair program's name: rule-name-clash
sea.program @hv {
  %nn = sea.nondet "n" [1] : i32
  %three = sea.const 3 : i32
  %n = sea.and %nn, %three : i32
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %m0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^mid] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [8] offset 0 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  } inv {
  ^bb0(%si: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^mid(%mm: !m):
  sea.loop iter(%c0, %mm : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^done] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [8] offset 4 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  } inv {
  ^bb0(%si: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^done(%rm: !m):
  sea.halt
}

sea.program @hv.pair.1.5 {
  sea.halt
}

//--- tri.mlir
!m = !sea.mem<!sea.ptr<64>, i8>

// three loops in sequence (the first, the second at +4, the third at +2)
sea.program @tri {
  %nn = sea.nondet "n" [1] : i32
  %three = sea.const 3 : i32
  %n = sea.and %nn, %three : i32
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %m0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^mid] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [8] offset 0 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  } inv {
  ^bb0(%si: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^mid(%mm: !m):
  sea.loop iter(%c0, %mm : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^mid2] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [8] offset 4 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  } inv {
  ^bb0(%si: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^mid2(%m2: !m):
  sea.loop iter(%c0, %m2 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^done] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [8] offset 2 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  } inv {
  ^bb0(%si: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^done(%rm: !m):
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
