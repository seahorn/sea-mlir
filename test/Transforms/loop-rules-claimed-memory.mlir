// The claimed memory of the loop write rules (docs/design/LoopWriteRules.md,
// section 3, "The claimed memory"): `<rule>=<head>@<k>` names the memory
// state component the rules are about; every other memory component is
// loop state. The option's syntax, its refusals, the manifest's writes,
// and the two-loop effect's operands.
// RUN: rm -rf %t && split-file --leading-lines %s %t
// DEFINE: %{rules} = sea-opt --mlir-print-debuginfo --sea-stamp-block-ids --sea-summarize-loops

// Without a claim the loop writes two memories: refused, the message says
// how to name one.
// RUN: not %{rules}='generate=inv footprint=1 strip-markers=true manifest=%t/n.json' %t/two.mlir -o /dev/null 2>&1 | FileCheck %s --check-prefix=NONE
// NONE: {footprint}: loop 1 of program @two refused: memory state components 1 and 2 are both written: name the one the rules are about, <rule>=<head>@<index> (the others are then loop state{{.*}}[summarize.write-memories]

// Claimed memory 1 (memsets): every rule applies; the asserts are about
// its updates only (one within, one distinct, one value), the store into
// memory 2 gets none; the manifest names the claim.
// RUN: %{rules}='generate=inv footprint=1@1 distinct=1@1 effect=1@1 pair=1@1 instrument-only=true manifest=%t/p.json' %t/two.mlir -o %t/p.mlir
// RUN: FileCheck %s --check-prefix=MAN < %t/p.json
// RUN: grep -c 'sea.loop.within' %t/p.mlir | FileCheck %s --check-prefix=ONE
// RUN: grep -c 'sea.loop.distinct' %t/p.mlir | FileCheck %s --check-prefix=ONE
// RUN: grep -c 'sea.loop.value' %t/p.mlir | FileCheck %s --check-prefix=ONE
// ONE: {{^}}1{{$}}
// MAN: "rules": [
// MAN: "rule": "effect",
// MAN-NEXT: "status": "applied"
// MAN: "rule": "pair",
// MAN-NEXT: "status": "applied"
// MAN: "writes": {
// MAN-NEXT: "base": 1,
// MAN-NEXT: "memory": 1,
// MAN-NEXT: "memory_by": "option",
// MAN-NEXT: "other_written": [
// MAN-NEXT: 2
// MAN-NEXT: ],
// MAN-NEXT: "updates": [
// MAN-NEXT: {
// MAN-NEXT: "at": "{{.*}}two.mlir:{{[0-9]+}}:11",
// MAN-NEXT: "length_sources": [],
// MAN-NEXT: "offset_sources": [
// MAN-NEXT: "state"
// MAN-NEXT: ],
// MAN-NEXT: "op": "sea.memset"
// MAN-NEXT: }
// MAN-NEXT: ]
// A loop with one written memory: memory_by is `writes`.
// RUN: %{rules}='generate=inv footprint=1 instrument-only=true manifest=%t/w.json' %t/one.mlir -o /dev/null
// RUN: FileCheck %s --check-prefix=WMAN < %t/w.json
// WMAN: "memory": 0,
// WMAN-NEXT: "memory_by": "writes",
// WMAN-NEXT: "other_written": [],

// Claimed memory 2 (an integer store): footprint and effect apply; the
// value assert reads the stored version of memory 2.
// RUN: %{rules}='generate=inv footprint=1@2 instrument-only=true manifest=%t/s.json' %t/two.mlir -o %t/s.mlir
// RUN: grep -c 'sea.loop.within' %t/s.mlir | FileCheck %s --check-prefix=ONE
// RUN: %{rules}='generate=inv effect=1@2 instrument-only=true manifest=%t/e.json' %t/two.mlir -o %t/e.mlir
// RUN: grep -c 'sea.loop.value' %t/e.mlir | FileCheck %s --check-prefix=ONE
// RUN: sea-opt %t/e.mlir | FileCheck %s --check-prefix=STORE
// RUN: FileCheck %s --check-prefix=STOREMAN < %t/e.json
// STORE: %[[G1:.*]] = sea.store %arg2[%arg5], %arg0 inplace
// STORE: sea.box.all
// STORE: sea.load %[[G1]][
// STOREMAN: "rule": "effect",
// STOREMAN-NEXT: "status": "applied"

// The index: not a number, empty, no head, two claims of one loop, an
// index past the state, an integer component.
// RUN: not %{rules}='generate=inv footprint=1@x strip-markers=true manifest=%t/x.json' %t/two.mlir -o /dev/null 2>&1 | FileCheck %s --check-prefix=SYNTAX
// RUN: not %{rules}='generate=inv footprint=1@ strip-markers=true manifest=%t/x.json' %t/two.mlir -o /dev/null 2>&1 | FileCheck %s --check-prefix=SYNTAX
// RUN: not %{rules}='generate=inv footprint=@1 strip-markers=true manifest=%t/x.json' %t/two.mlir -o /dev/null 2>&1 | FileCheck %s --check-prefix=SYNTAX
// RUN: not %{rules}='generate=inv pair=1@1+5@-1 strip-markers=true manifest=%t/x.json' %t/two.mlir -o /dev/null 2>&1 | FileCheck %s --check-prefix=SYNTAX
// SYNTAX: is not <head>@<index> with the state component index of the claimed memory{{.*}}[summarize.rule-memory]
// RUN: not %{rules}='generate=inv footprint=1@1 effect=1@2 strip-markers=true manifest=%t/x.json' %t/two.mlir -o /dev/null 2>&1 | FileCheck %s --check-prefix=TWICE
// TWICE: sea-summarize-loops{effect}: loop 1 is claimed with memories @1 and @2 (one claimed memory per loop){{.*}}[summarize.rule-memory]
// RUN: not %{rules}='generate=inv footprint=1@5 distinct=1 strip-markers=true manifest=%t/r.json' %t/two.mlir -o /dev/null 2>&1 | FileCheck %s --check-prefix=RANGE
// RUN: FileCheck %s --check-prefix=RANGEMAN < %t/r.json
// RANGE: {footprint}: loop 1 of program @two refused: the claimed memory @5 is not a memory state component (the loop has 3 state components){{.*}}[summarize.rule-memory]
// RANGE-NEXT: {distinct}: loop 1 of program @two refused{{.*}}[summarize.rule-memory]
// RANGEMAN: "refusal": "summarize.rule-memory",
// RUN: not %{rules}='generate=inv footprint=1@0 strip-markers=true manifest=%t/x.json' %t/two.mlir -o /dev/null 2>&1 | FileCheck %s --check-prefix=INT
// INT: {footprint}: loop 1 of program @two refused: the claimed memory @0 is not a memory state component (the loop has 3 state components, and this one is not a memory){{.*}}[summarize.rule-memory]

// The effect over two loops: the second loop starts from the first one's
// written memory only (Theorem E-k's init₂ m); its other memory taken from
// the first loop's exit is refused. The pair of the same loops is not:
// the pair program's second iteration starts from a fresh state.
// RUN: not %{rules}='effect=1@2+5@1 strip-markers=true manifest=%t/x.json' %t/late.mlir -o /dev/null 2>&1 | FileCheck %s --check-prefix=LATE
// LATE: {effect}: loops 1+5 of program @late refused: an input or an initial state value (other than the written memory) of the second loop is defined after the first loop{{.*}}[summarize.pair-operands]
// RUN: %{rules}='pair=1@2+5@1 strip-markers=true manifest=%t/l.json' %t/late.mlir -o /dev/null

//--- two.mlir
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @two {
  %n = sea.nondet "n" [1] : i64
  %a = sea.ptr.nondet "a" [2] : !sea.ptr<64>
  %b = sea.ptr.nondet "b" [3] : !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [4] : !m
  %g0 = sea.mem.nondet "g" [5] : !m
  %c0 = sea.const 0 : i64
  sea.loop iter(%c0, %m0, %g0 : i64, !m, !m) ins(%n, %a, %b : i64, !sea.ptr<64>, !sea.ptr<64>) exits [^done] {
  ^head(%i: i64, %m: !m, %g: !m, %n_: i64, %a_: !sea.ptr<64>, %b_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i64
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %l = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [4] offset 0 : !sea.ptr<64>, i64
    %m1 = sea.memset %m[%p], %v, %l inplace : !m
    %g1 = sea.store %g[%b_], %i inplace : !m, i64
    %c1 = sea.const 1 : i64
    %i1 = sea.add %i, %c1 : i64
    sea.loop.next %i1, %m1, %g1 : i64, !m, !m
  ^out:
    sea.loop.exit 0 (%i, %m, %g : i64, !m, !m)
  }
^done(%if: i64, %mf: !m, %gf: !m):
  sea.halt
}

//--- one.mlir
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @one {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<64>
  %c = sea.nondet "c" [2] : i1
  %m0 = sea.mem.nondet "m" [3] : !m
  sea.loop iter(%m0 : !m) ins(%a, %c : !sea.ptr<64>, i1) exits [^done] {
  ^head(%m: !m, %a_: !sea.ptr<64>, %c_: i1):
    sea.cond_br %c_, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %m1 = sea.store %m[%a_], %v inplace : !m, i8
    sea.loop.next %m1 : !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  }
^done(%mf: !m):
  sea.halt
}

//--- late.mlir
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @late {
  %n = sea.nondet "n" [1] : i64
  %a = sea.ptr.nondet "a" [2] : !sea.ptr<64>
  %sp = sea.ptr.nondet "sp" [3] : !sea.ptr<64>
  %z8 = sea.const 0 : i8
  %f0 = sea.mem.const %z8 shadow : !m
  %s0 = sea.mem.nondet "s" [4] : !m
  %c0 = sea.const 0 : i64
  sea.loop iter(%c0, %s0, %f0 : i64, !m, !m) ins(%n, %a, %sp : i64, !sea.ptr<64>, !sea.ptr<64>) exits [^mid] {
  ^head(%i: i64, %s: !m, %f: !m, %n_: i64, %a_: !sea.ptr<64>, %sp_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i64
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [8] offset 0 : !sea.ptr<64>, i64
    %f1 = sea.memset %f[%p], %v, %len inplace : !m
    %s1 = sea.store %s[%sp_], %i inplace : !m, i64
    %c1 = sea.const 1 : i64
    %i1 = sea.add %i, %c1 : i64
    sea.loop.next %i1, %s1, %f1 : i64, !m, !m
  ^out:
    sea.loop.exit 0 (%s, %f : !m, !m)
  } inv {
  ^bb0(%si: i64, %ss: !m, %sf: !m, %sn: i64, %sa: !sea.ptr<64>, %ssp: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i64
    sea.yield %ok
  }
^mid(%ms: !m, %mf: !m):
  sea.loop iter(%c0, %mf, %ms : i64, !m, !m) ins(%n, %a, %sp : i64, !sea.ptr<64>, !sea.ptr<64>) exits [^done] {
  ^head(%j: i64, %f: !m, %s: !m, %n_: i64, %a_: !sea.ptr<64>, %sp_: !sea.ptr<64>):
    %lt = sea.icmp ult, %j, %n_ : i64
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%j] strides [8] offset 4 : !sea.ptr<64>, i64
    %f1 = sea.memset %f[%p], %v, %len inplace : !m
    %s1 = sea.store %s[%sp_], %j inplace : !m, i64
    %c1 = sea.const 1 : i64
    %j1 = sea.add %j, %c1 : i64
    sea.loop.next %j1, %f1, %s1 : i64, !m, !m
  ^out:
    sea.loop.exit 0 (%f, %s : !m, !m)
  } inv {
  ^bb0(%sj: i64, %sf: !m, %ss: !m, %sn: i64, %sa: !sea.ptr<64>, %ssp: !sea.ptr<64>):
    %ok = sea.icmp ule, %sj, %sn : i64
    sea.yield %ok
  }
^done(%rf: !m, %rs: !m):
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
