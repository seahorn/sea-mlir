// sea-summarize-loops prints the values each obligation reads
// (docs/design/PureLoops.md, "Replay prints"): a failing Step shows the
// state the iteration starts from and the successor loop.next passes, a
// failing Post the exit values, each named by its block argument's
// NameLoc, else by its position. Strong prints of values the obligations
// use already: the query is byte-identical without them.

// Step: i += 2 leaves i <= 10 only at i = 9 (successor 11).
// RUN: bash -c 'sea-vc --lower --summarize-loops --program=step %s > %t.step 2>&1; test $? -eq 10'
// RUN: FileCheck %s --check-prefix=STEP < %t.step
// STEP:      replay: assert-op: {{.*}} name=sea.summary.step
// STEP:      print: loop.#0.init.i = 0 : ui32
// STEP-NEXT: print: loop.#0.in.n = 10 : ui32
// STEP-NEXT: print: loop.#0.state.i = 9 : ui32
// STEP-NEXT: print: loop.#0.next.i = 11 : ui32
// STEP-NEXT: validate:
// STEP:      summary-cex: unconfirmed loops=1

// A loop named by sea.loop_name prints in scopes of its name, also when
// it has block ids (docs/design/PureLoops.md, "Loop names").
// RUN: sea-opt --mlir-print-debuginfo --sea-stamp-block-ids %s -o %t.ids.mlir
// RUN: bash -c 'sea-vc --lower --summarize-loops --program=named %t.ids.mlir > %t.named 2>&1; test $? -eq 10'
// RUN: FileCheck %s --check-prefix=NAMED < %t.named
// NAMED:      replay: assert-op: {{.*}} name=sea.summary.step
// NAMED:      print: loop.scan.init.i = 0 : ui32
// NAMED-NEXT: print: loop.scan.in.n = 10 : ui32
// NAMED-NEXT: print: loop.scan.state.i = 9 : ui32
// NAMED-NEXT: print: loop.scan.next.i = 11 : ui32
// NAMED-NEXT: validate:

// The prints are records of the replay, text and jsonl alike.
// RUN: bash -c 'sea-vc --lower --summarize-loops --program=step --format=jsonl %s > %t.step.jsonl 2>/dev/null; test $? -eq 10'
// RUN: bash -c 'sea-vc --lower --summarize-loops --program=step %s > %t.step.txt 2>/dev/null; test $? -eq 10'
// RUN: %python %sea_src_root/utils/jsonl-check.py --text %t.step.txt --jsonl %t.step.jsonl --require print:path=loop.#0.next.i,scope=loop.#0.next,value=11

// Post: v == 10 fails at the exit value 11, which Inv allows.
// RUN: bash -c 'sea-vc --lower --summarize-loops --program=post %s > %t.post 2>&1; test $? -eq 10'
// RUN: FileCheck %s --check-prefix=POST < %t.post
// POST:      replay: assert-op: {{.*}} name=sea.summary.exit
// POST:      print: loop.#0.state.i = 11 : ui32
// POST-NEXT: print: loop.#0.exit.0.r = 11 : ui32
// POST-NEXT: validate:

// The successor is printed where it is computed, before the asserts
// that precede loop.next (a loop rule's, or the body's): i + 1 != 7.
// RUN: bash -c 'sea-vc --lower --summarize-loops --program=early %s > %t.early 2>&1; test $? -eq 10'
// RUN: FileCheck %s --check-prefix=EARLY < %t.early
// EARLY:      replay: assert-op: {{.*}}loop-summary-prints.mlir:{{[0-9]+}}:5{{$}}
// EARLY:      print: loop.#0.state.i = 6 : ui32
// EARLY-NEXT: print: loop.#0.next.i = 7 : ui32
// EARLY-NEXT: validate:

// Without NameLocs: the component's position; with block ids, the head.
// A memory component is not printed (positions keep their numbers).
// Two stages: the prints stay in the plain obligation program.
// RUN: sea-opt --mlir-print-debuginfo --sea-stamp-block-ids --sea-summarize-loops='strip-markers=true manifest=%t.m.json' %s -o %t.obl.mlir
// RUN: sea-vc --lower --program=unnamed %t.obl.mlir | FileCheck %s --check-prefix=PLAIN
// PLAIN:      replay: assert-op: {{.*}} name=sea.summary.step
// PLAIN:      print: loop.1.init.0 = 0 : ui32
// PLAIN-NEXT: print: loop.1.in.0 = 10 : ui32
// PLAIN-NEXT: print: loop.1.state.0 = 9 : ui32
// PLAIN-NEXT: print: loop.1.next.0 = 11 : ui32
// PLAIN-NEXT: validate:
// PLAIN:      result: sat

// The query is byte-identical with the prints and without them.
// RUN: sea-opt --mlir-print-debuginfo --sea-summarize-loops %s -o %t.p.mlir
// RUN: sed '/sea.print.scope "loop\./,/sea.print.end "loop\./d' %t.p.mlir > %t.n.mlir
// RUN: grep -c 'sea.print.scope "loop' %t.p.mlir | FileCheck %s --check-prefix=COUNT
// COUNT: 30
// RUN: not grep -q 'sea.print' %t.n.mlir
// RUN: sea-vc --lower --smt2 --program=step %t.p.mlir > %t.p.step.smt2 2>/dev/null
// RUN: sea-vc --lower --smt2 --program=step %t.n.mlir > %t.n.step.smt2 2>/dev/null
// RUN: grep -q check-sat %t.p.step.smt2
// RUN: diff %t.p.step.smt2 %t.n.step.smt2
// RUN: sea-vc --lower --smt2 --program=post %t.p.mlir > %t.p.post.smt2 2>/dev/null
// RUN: sea-vc --lower --smt2 --program=post %t.n.mlir > %t.n.post.smt2 2>/dev/null
// RUN: diff %t.p.post.smt2 %t.n.post.smt2
// RUN: sea-vc --lower --smt2 --program=early %t.p.mlir > %t.p.early.smt2 2>/dev/null
// RUN: sea-vc --lower --smt2 --program=early %t.n.mlir > %t.n.early.smt2 2>/dev/null
// RUN: diff %t.p.early.smt2 %t.n.early.smt2
// RUN: sea-vc --lower --smt2 --program=unnamed %t.p.mlir > %t.p.unnamed.smt2 2>/dev/null
// RUN: sea-vc --lower --smt2 --program=unnamed %t.n.mlir > %t.n.unnamed.smt2 2>/dev/null
// RUN: diff %t.p.unnamed.smt2 %t.n.unnamed.smt2
// A component Inv ignores and an exit value nothing reads are printed
// too, and still change nothing.
// RUN: sea-vc --lower --smt2 --program=unused %t.p.mlir > %t.p.unused.smt2 2>/dev/null
// RUN: sea-vc --lower --smt2 --program=unused %t.n.mlir > %t.n.unused.smt2 2>/dev/null
// RUN: grep -q check-sat %t.p.unused.smt2
// RUN: diff %t.p.unused.smt2 %t.n.unused.smt2
// RUN: sea-opt --mlir-print-debuginfo --sea-summarize-loops='strip-markers=true manifest=%t.m2.json' %s -o %t.sp.mlir
// RUN: sed '/sea.print.scope "loop\./,/sea.print.end "loop\./d' %t.sp.mlir > %t.sn.mlir
// RUN: sea-vc --lower --seam --smt2 --program=unused %t.sp.mlir > %t.sp.unused.smt2 2>/dev/null
// RUN: sea-vc --lower --seam --smt2 --program=unused %t.sn.mlir > %t.sn.unused.smt2 2>/dev/null
// RUN: grep -q check-sat %t.sp.unused.smt2
// RUN: diff %t.sp.unused.smt2 %t.sn.unused.smt2

sea.program @step {
  %n = sea.const 10 : i32 loc("n")
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) ins(%n : i32) exits [^done] {
  ^head(%i: i32 loc("i"), %n_: i32):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %two = sea.const 2 : i32
    %i1 = sea.add %i, %two : i32
    sea.loop.next %i1 : i32
  ^out:
    sea.loop.exit 0 (%i : i32)
  } inv {
  ^bb0(%i: i32, %n_: i32):
    %ok = sea.icmp ule, %i, %n_ : i32
    sea.yield %ok
  }
^done(%r: i32):
  sea.halt
}

sea.program @named {
  %n = sea.const 10 : i32 loc("n")
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) ins(%n : i32) exits [^done] {
  ^head(%i: i32 loc("i"), %n_: i32):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out {sea.loop_name = "scan"}
  ^body:
    %two = sea.const 2 : i32
    %i1 = sea.add %i, %two : i32
    sea.loop.next %i1 : i32
  ^out:
    sea.loop.exit 0 (%i : i32)
  } inv {
  ^bb0(%i: i32, %n_: i32):
    %ok = sea.icmp ule, %i, %n_ : i32
    sea.yield %ok
  }
^done(%r: i32):
  sea.halt
}

sea.program @post {
  %n = sea.const 10 : i32 loc("n")
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) ins(%n : i32) exits [^done] {
  ^head(%i: i32 loc("i"), %n_: i32):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %one = sea.const 1 : i32
    %i1 = sea.add %i, %one : i32
    sea.loop.next %i1 : i32
  ^out:
    sea.loop.exit 0 (%i : i32)
  } inv {
  ^bb0(%i: i32, %n_: i32):
    %c11 = sea.const 11 : i32
    %ok = sea.icmp ule, %i, %c11 : i32
    sea.yield %ok
  } post 0 {
  ^bb0(%n_: i32, %i0: i32, %v: i32):
    %ok = sea.icmp eq, %v, %n_ : i32
    sea.yield %ok
  }
^done(%r: i32 loc("r")):
  sea.halt
}

sea.program @early {
  %n = sea.const 10 : i32 loc("n")
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) ins(%n : i32) exits [^done] {
  ^head(%i: i32 loc("i"), %n_: i32):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %one = sea.const 1 : i32
    %i1 = sea.add %i, %one : i32
    %c7 = sea.const 7 : i32
    %ne = sea.icmp ne, %i1, %c7 : i32
    sea.assert %ne
    sea.loop.next %i1 : i32
  ^out:
    sea.loop.exit 0 (%i : i32)
  } inv {
  ^bb0(%i: i32, %n_: i32):
    %ok = sea.icmp ule, %i, %n_ : i32
    sea.yield %ok
  }
^done(%r: i32):
  sea.halt
}

sea.program @unnamed {
  %n = sea.const 10 : i32
  %c0 = sea.const 0 : i32
  %m0 = sea.mem.nondet "m" [1] : !sea.mem<!sea.ptr<64>, i8>
  sea.loop iter(%c0, %m0 : i32, !sea.mem<!sea.ptr<64>, i8>) ins(%n : i32) exits [^done] {
  ^head(%i: i32, %m: !sea.mem<!sea.ptr<64>, i8>, %n_: i32):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %two = sea.const 2 : i32
    %i1 = sea.add %i, %two : i32
    sea.loop.next %i1, %m : i32, !sea.mem<!sea.ptr<64>, i8>
  ^out:
    sea.loop.exit 0 (%i : i32)
  } inv {
  ^bb0(%i: i32, %m: !sea.mem<!sea.ptr<64>, i8>, %n_: i32):
    %ok = sea.icmp ule, %i, %n_ : i32
    sea.yield %ok
  }
^done(%r: i32):
  sea.halt
}

// j is ignored by Inv and the exit value nothing after the loop reads.
sea.program @unused {
  %n = sea.nondet "n" [1] : i32
  %c0 = sea.const 0 : i32
  %j0 = sea.nondet "j" [2] : i32
  sea.loop iter(%c0, %j0 : i32, i32) ins(%n : i32) exits [^done] {
  ^head(%i: i32, %j: i32, %n_: i32):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %one = sea.const 1 : i32
    %i1 = sea.add %i, %one : i32
    %j1 = sea.mul %j, %j : i32
    sea.loop.next %i1, %j1 : i32, i32
  ^out:
    sea.loop.exit 0 (%j : i32)
  } inv {
  ^bb0(%i: i32, %j: i32, %n_: i32):
    %ok = sea.icmp ule, %i, %n_ : i32
    sea.yield %ok
  }
^done(%r: i32):
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
