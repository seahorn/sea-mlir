// sea-summarize-loops prints no sea.box.all claim (docs/design/PureLoops.md,
// "Replay prints"): a strong print would take it out of assert polarity
// (error box-all.use-print) and into the witness cone of
// sea-merge-witnesses. A tag line says so; the query is the same.

// RUN: rm -rf %t && split-file %s %t
// RUN: sea-vc --lower --summarize-loops --box-all-expand=0 %t/ok.mlir 2>&1 | FileCheck %s --check-prefix=BOXOK
// RUN: sea-vc --lower --summarize-loops --box-all-expand=0 --merge-witnesses %t/ok.mlir 2>&1 | FileCheck %s --check-prefixes=BOXOK,MERGE
// MERGE: vc.merge-witnesses: candidates=1 merged=0 refused=0
// BOXOK-NOT: Error
// BOXOK: result: unsat
// RUN: bash -c 'sea-vc --lower --summarize-loops --box-all-expand=0 %t/bad.mlir > %t.box 2>&1; test $? -eq 10'
// RUN: FileCheck %s --check-prefix=BOXBAD < %t.box
// BOXBAD:      replay: assert-op: {{.*}} name=sea.summary.step
// BOXBAD:      print: loop.#0.state.1 = true
// BOXBAD-NEXT: print: loop.#0.next.0 = {{[0-9]+}} : ui64
// BOXBAD-NEXT: print: loop.#0.next.1 = <unprinted: box.all claim>
// RUN: sea-opt --mlir-print-debuginfo --sea-summarize-loops %t/bad.mlir -o %t.p.mlir
// RUN: sed '/sea.print.scope "loop\./,/sea.print.end "loop\./d' %t.p.mlir > %t.n.mlir
// RUN: not grep -q 'sea.print' %t.n.mlir
// RUN: sea-vc --lower --box-all-expand=0 --merge-witnesses --smt2 %t.p.mlir > %t.p.box.smt2 2>/dev/null
// RUN: sea-vc --lower --box-all-expand=0 --merge-witnesses --smt2 %t.n.mlir > %t.n.box.smt2 2>/dev/null
// RUN: grep -q check-sat %t.p.box.smt2
// RUN: diff %t.p.box.smt2 %t.n.box.smt2

//--- ok.mlir
// The box.all claim of every index below n is the loop's state ok.
sea.program @boxok {
  %n = sea.nondet "n" [0] : i64
  %c0 = sea.const 0 : i64
  %t1 = sea.const 1 : i1
  sea.loop iter(%c0, %t1 : i64, i1) ins(%n : i64) exits [^done] {
  ^head(%i: i64, %ok: i1, %n_: i64):
    %lt = sea.icmp ult, %i, %n_ : i64
    sea.cond_br %lt, ^body, ^out
  ^body:
    %one = sea.const 1 : i64
    %i1 = sea.add %i, %one : i64
    %q = sea.box.all (%t) = (0) to (%n_) {
      %s = sea.icmp ult, %t, %n_ : i64
      sea.yield %s
    }
    %q2 = sea.and %q, %ok : i1
    sea.loop.next %i1, %q2 : i64, i1
  ^out:
    sea.loop.exit 0 (%i : i64)
  } inv {
  ^bb0(%i: i64, %ok: i1, %n_: i64):
    sea.yield %ok
  }
^done(%r: i64):
  sea.halt
}

//--- bad.mlir
// The claim t < 100 fails for n > 100.
sea.program @boxbad {
  %n = sea.nondet "n" [0] : i64
  %c0 = sea.const 0 : i64
  %t1 = sea.const 1 : i1
  sea.loop iter(%c0, %t1 : i64, i1) ins(%n : i64) exits [^done] {
  ^head(%i: i64, %ok: i1, %n_: i64):
    %lt = sea.icmp ult, %i, %n_ : i64
    sea.cond_br %lt, ^body, ^out
  ^body:
    %one = sea.const 1 : i64
    %i1 = sea.add %i, %one : i64
    %c100 = sea.const 100 : i64
    %q = sea.box.all (%t) = (0) to (%n_) {
      %s = sea.icmp ult, %t, %c100 : i64
      sea.yield %s
    }
    sea.loop.next %i1, %q : i64, i1
  ^out:
    sea.loop.exit 0 (%i : i64)
  } inv {
  ^bb0(%i: i64, %ok: i1, %n_: i64):
    sea.yield %ok
  }
^done(%r: i64):
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
