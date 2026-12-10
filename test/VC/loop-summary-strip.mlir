// RUN: sea-opt --mlir-print-debuginfo --sea-summarize-loops='strip-markers=true manifest=%t.json' %s -o %t.obl.mlir
// RUN: sea-opt --emit-bytecode --sea-summarize-loops='strip-markers=true manifest=%t.bc.json' %s -o %t.obl.bc
// RUN: sea-vc --lower --program=bad_step %t.obl.bc | FileCheck %s --check-prefix=STEPAT
// RUN: not sea-opt --sea-summarize-loops='manifest=%t.no.json' %s -o %t.no.mlir 2>&1 | FileCheck %s --check-prefix=NODEBUG
// RUN: not sea-opt --emit-bytecode=false --sea-summarize-loops='manifest=%t.no.json' %s -o %t.no.mlir 2>&1 | FileCheck %s --check-prefix=NODEBUG
// RUN: sea-vc --lower --reach --program=vacuous %t.obl.mlir | FileCheck %s --check-prefix=VAC
// RUN: FileCheck %s --check-prefix=MAN < %t.json
// RUN: sea-vc --lower --program=count %t.obl.mlir | FileCheck %s --check-prefix=PROVE
// RUN: sea-vc --lower --program=bad_step %t.obl.mlir > %t.step
// RUN: FileCheck %s --check-prefix=STEP < %t.step
// RUN: FileCheck %s --check-prefix=STEPAT < %t.step
// RUN: FileCheck %s --check-prefix=MANAT < %t.json
// RUN: sea-vc --lower --reach --program=count %t.obl.mlir | FileCheck %s --check-prefix=REACH
// RUN: sea-opt --sea-summarize-loops %s -o %t.marked.mlir
// RUN: bash -c 'sea-vc --lower --program=bad_step %t.marked.mlir > %t.marked 2>&1; test $? -eq 10'
// RUN: FileCheck %s --check-prefix=MARKED < %t.marked

// The two stages (docs/design/PureLoops.md, "Summaries in two stages"):
// sea-opt writes the obligation program without the summary markers and
// a manifest; sea-vc treats it as any program. A failing obligation is a
// sat with status 0, replayed exactly on the obligation program (the
// fresh state and the body's sites are ordinary sites, no ctx=[*]), and
// its assert-op names the location the manifest gives for that role.
// Other jobs, such as --reach, need no summary knowledge. The same
// program with the markers kept is still unconfirmed (exit status 10).

// PROVE: result: unsat
// STEP: nondet: site=2 callee=sea.summary.state
// STEP-NOT: ctx=[*]
// STEP: replay: assert-failed
// STEP-NOT: summary-cex
// STEP: result: sat
// REACH: reach: {{.*}}
// REACH-NOT: summary-cex
// MARKED: summary-cex: unconfirmed loops=1
// Bytecode keeps the locations the manifest names (STEPAT above); text
// without --mlir-print-debuginfo does not, so the manifest is refused.
// NODEBUG: [summarize.manifest-no-debuginfo]
// MAN: "bad_step": {
// MAN: "state": [
// MAN-NEXT: {
// MAN-NEXT: "fresh_site": 2,
// MAN: "stripped": true
// The failing step obligation: the replay's assert-op and the manifest's
// step entry name the same location (STEPAT, MANAT at loop.next below).

sea.program @count {
  %n = sea.nondet "n" [1] : i32
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) ins(%n : i32) exits [^done] {
  ^head(%i: i32, %n_: i32):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1 : i32
  ^out:
    sea.loop.exit 0 (%i : i32)
  } inv {
  ^bb0(%i: i32, %n_: i32):
    %ok = sea.icmp ule, %i, %n_ : i32
    sea.yield %ok
  } post 0 {
  ^bb0(%n_: i32, %i0: i32, %v: i32):
    %ok = sea.icmp eq, %v, %n_ : i32
    sea.yield %ok
  }
^done(%r: i32):
  %e = sea.icmp eq, %r, %n : i32
  sea.assert %e
  sea.halt
}

// Step fails: i < n, i + 2 can pass n.
sea.program @bad_step {
  %n = sea.nondet "n" [1] : i32
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) ins(%n : i32) exits [^done] {
  ^head(%i: i32, %n_: i32):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %c2 = sea.const 2 : i32
    %i1 = sea.add %i, %c2 : i32
    // STEPAT: replay: assert-op: {{.*}}loop-summary-strip.mlir:[[@LINE+3]]:5 name=sea.summary.step
    // MANAT: "at": "{{.*}}loop-summary-strip.mlir:[[@LINE+2]]:5",
    // MANAT-NEXT: "at_name": "sea.summary.step",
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

// Vacuity is a plain --reach job on the obligation program: Inv i >= n
// leaves the body no state, so the body's assert and the step obligation
// are unreachable (reach reports the asserts after the lowering, as
// assumes).
sea.program @vacuous {
  %n = sea.nondet "n" [1] : i32
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) ins(%n : i32) exits [^done] {
  ^head(%i: i32, %n_: i32):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %c7 = sea.const 7 : i32
    %ne = sea.icmp ne, %i, %c7 : i32
    // VAC-DAG: reach: loop-summary-strip.mlir:[[@LINE+1]]:5 unreachable op=sea.assume {{.*}}
    sea.assert %ne
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    // VAC-DAG: reach: loop-summary-strip.mlir:[[@LINE+1]]:5 unreachable op=sea.assume {{.*}}name=sea.summary.step
    sea.loop.next %i1 : i32
  ^out:
    sea.loop.exit 0 (%i : i32)
  } inv {
  ^bb0(%i: i32, %n_: i32):
    %ok = sea.icmp uge, %i, %n_ : i32
    sea.yield %ok
  }
^done(%r: i32):
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
