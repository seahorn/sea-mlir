// RUN: sea-vc --lower --summarize-loops --program=flags %s | FileCheck %s --check-prefix=PROVE
// RUN: sea-vc --lower --summarize-loops --mem=lambda --program=flags %s | FileCheck %s --check-prefix=PROVE
// RUN: bash -c 'sea-vc --lower --summarize-loops --program=flags_bad %s > %t.one 2>&1; test $? -eq 10'
// RUN: FileCheck %s --check-prefix=ONE < %t.one
// RUN: sea-opt --mlir-print-debuginfo --sea-summarize-loops='strip-markers=true manifest=%t.json' %s -o %t.obl.mlir
// RUN: FileCheck %s --check-prefix=OBL < %t.obl.mlir
// RUN: sea-vc --lower --program=flags %t.obl.mlir | FileCheck %s --check-prefix=PROVE
// RUN: sea-vc --lower --seam --program=flags %t.obl.mlir | FileCheck %s --check-prefix=PROVE-SEAM
// RUN: sea-vc --lower --program=flags_bad %t.obl.mlir | FileCheck %s --check-prefix=TWO
// RUN: sea-vc --lower --seam --program=flags_bad %t.obl.mlir | FileCheck %s --check-prefix=TWO
// RUN: sea-vc --lower --mem=lambda --program=flags_bad %t.obl.mlir | FileCheck %s --check-prefix=TWO
// A loop whose state holds a shadow memory (flags, one per byte of a, set
// by the body) is summarized: the iteration starts from an arbitrary
// shadow memory, `sea.mem.nondet ... shadow` (docs/design/
// ShadowMemories.md, section 11). Its accesses stay no program accesses:
// the flag at a + i lies past the end of a for i >= 4, with no bounds
// premise (PROVE-SEAM). @flags is proved. @flags_bad has a wrong
// invariant (the step reads a flag of the fresh memory, which the
// invariant says nothing about): one stage, the sat is unconfirmed for
// the original (exit 10); two stages, the obligation program's sat
// replays, the fresh shadow memory's cells included.
!m = !sea.mem<!sea.ptr<64>, i8>

// PROVE: result: unsat
// PROVE-SEAM: seam.premises: assumed accesses=0
// PROVE-SEAM: result: unsat
// ONE: name=sea.summary.step
// ONE: summary-cex: unconfirmed loops=1
// OBL-LABEL: sea.program @flags
// OBL: sea.mem.nondet "sea.summary.state" [{{[0-9]+}}] shadow : !sea.mem<!sea.ptr<64>, i8> loc
// TWO: memread: site={{[0-9]+}} addr={{.*}} width=8 value={{[1-9][0-9]*}}
// TWO: replay: assert-failed
// TWO: validate: checked={{[0-9]+}} mismatches=0
// TWO: result: sat

sea.program @flags {
  %n = sea.nondet "n" [1] : i32
  %c4 = sea.const 4 : i64
  %a = sea.alloca %c4 align 1 [2] : i64 -> !sea.ptr<64>
  %z = sea.const 0 : i8
  %f0 = sea.mem.const %z shadow : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %f0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^done] {
  ^head(%i: i32, %f: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %i64 = sea.zext %i : i32 to i64
    %p = sea.ptr.add %a_, %i64 : !sea.ptr<64>, i64
    %one = sea.const 1 : i8
    %f1 = sea.store %f[%p], %one inplace : !m, i8
    %x = sea.load %f1[%p] : !m -> i8
    %set = sea.icmp eq, %x, %one : i8
    sea.assert %set
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %f1 : i32, !m
  ^out:
    sea.loop.exit 0 (%i : i32)
  } inv {
  ^bb0(%i: i32, %f: !m, %n_: i32, %a_: !sea.ptr<64>):
    %ok = sea.icmp ule, %i, %n_ : i32
    sea.yield %ok
  } post 0 {
  ^bb0(%n_: i32, %a_: !sea.ptr<64>, %i0: i32, %f0_: !m, %r: i32):
    %ok = sea.icmp eq, %r, %n_ : i32
    sea.yield %ok
  }
^done(%r: i32):
  %e = sea.icmp eq, %r, %n : i32
  sea.assert %e
  sea.halt
}

// The step adds the flag at a + i, 0 on every run of the program (nothing
// wrote it yet), arbitrary in the fresh memory: Inv i <= n is not
// inductive for the summary.
sea.program @flags_bad {
  %n = sea.nondet "n" [1] : i32
  %c4 = sea.const 4 : i64
  %a = sea.alloca %c4 align 1 [2] : i64 -> !sea.ptr<64>
  %z = sea.const 0 : i8
  %f0 = sea.mem.const %z shadow : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %f0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^done] {
  ^head(%i: i32, %f: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %i64 = sea.zext %i : i32 to i64
    %p = sea.ptr.add %a_, %i64 : !sea.ptr<64>, i64
    %x = sea.load %f[%p] : !m -> i8
    %one = sea.const 1 : i8
    %f1 = sea.store %f[%p], %one inplace : !m, i8
    %x32 = sea.zext %x : i8 to i32
    %c1 = sea.const 1 : i32
    %i1a = sea.add %i, %c1 : i32
    %i1 = sea.add %i1a, %x32 : i32
    sea.loop.next %i1, %f1 : i32, !m
  ^out:
    sea.loop.exit 0 (%i : i32)
  } inv {
  ^bb0(%i: i32, %f: !m, %n_: i32, %a_: !sea.ptr<64>):
    %ok = sea.icmp ule, %i, %n_ : i32
    sea.yield %ok
  }
^done(%r: i32):
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
