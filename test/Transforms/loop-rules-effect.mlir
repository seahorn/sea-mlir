// The loop write rule effect of one loop in sea-summarize-loops
// (docs/design/LoopWriteRules.md, sections 4.2 and 4.4): the declarations,
// the obligations in the loop body (value and tile at loop.next, count at
// loop.exit, after footprint's within), the sea.box.set that replaces the
// written memory at the exit of the summarized loop, the manifest (roles
// value / tile / count, functions effect.value / effect.count, the exit's
// effect_value), and each refusal, an error per loop with the manifest
// still written.
// RUN: rm -rf %t && split-file --leading-lines %s %t
// DEFINE: %{rules} = sea-opt --mlir-print-debuginfo --sea-stamp-block-ids --sea-summarize-loops

// instrument-only: P', the loop with its asserts and nothing summarized.
// RUN: %{rules}='effect=1 instrument-only=true manifest=%t/p.json' %t/fx.mlir -o %t/p.mlir
// RUN: sea-opt %t/p.mlir | FileCheck %s --check-prefix=P
// RUN: FileCheck %s --check-prefix=PMAN < %t/p.json
// footprint's calls at the top of the head block (lo, len), within after
// each memset.
// P: ^bb0(%[[I:[^:]+]]: i32, %{{[^:]+}}: !sea.mem<!sea.ptr<64>, i8>, %[[N:[^:]+]]: i32, %[[A:[^:]+]]: !sea.ptr<64>):
// P-NEXT: %[[LO:[0-9]+]] = sea.call @fx.loop.1.fp.lo(%[[I]], %[[N]])
// P-NEXT: %[[LEN:[0-9]+]] = sea.call @fx.loop.1.fp.len(%[[I]], %[[N]])
// P: sea.memset
// P: %[[M2:[0-9]+]] = sea.memset
// P: %[[I1:[0-9]+]] = sea.add %[[I]], %{{[0-9]+}} : i32
// value: every byte of the tile [lo, lo + len) of the memory at loop.next
// holds value(lo + t).
// P-NEXT: %[[BOX:[0-9]+]] = sea.box.all (%[[T:[^)]+]]) = (0) to (%[[LEN]]) {
// P-NEXT: %[[E:[0-9]+]] = sea.add %[[LO]], %[[T]] : i64
// P-NEXT: %[[Q:[0-9]+]] = sea.ptr.add %[[A]], %[[E]]
// P-NEXT: %[[X:[0-9]+]] = sea.load %[[M2]][%[[Q]]]
// P-NEXT: %[[V:[0-9]+]] = sea.call @fx.loop.1.effect.value(%[[E]], %[[N]]) : (i64, i32) -> i8
// P-NEXT: %[[EQ:[0-9]+]] = sea.icmp eq, %[[X]], %[[V]] : i8
// P-NEXT: sea.yield %[[EQ]]
// P: sea.assert %[[BOX]]
// tile: lo(s') == lo + len, and lo + len does not wrap.
// P-NEXT: %[[LO1:[0-9]+]] = sea.call @fx.loop.1.fp.lo(%[[I1]], %[[N]])
// P-NEXT: %[[END:[0-9]+]] = sea.add %[[LO]], %[[LEN]] : i64
// P-NEXT: %[[ADJ:[0-9]+]] = sea.icmp eq, %[[LO1]], %[[END]] : i64
// P-NEXT: %[[NW:[0-9]+]] = sea.icmp uge, %[[END]], %[[LO]] : i64
// P-NEXT: %[[OK:[0-9]+]] = sea.and %[[ADJ]], %[[NW]] : i1
// P-NEXT: sea.assert %[[OK]]
// P-NEXT: sea.loop.next
// count at the exit: count_0(n, i) == lo; the exit is unchanged.
// P: %[[C:[0-9]+]] = sea.call @fx.loop.1.effect.count.0(%[[N]], %[[I]]) : (i32, i32) -> i64
// P-NEXT: %[[CE:[0-9]+]] = sea.icmp eq, %[[C]], %[[LO]] : i64
// P-NEXT: sea.assert %[[CE]]
// P-NEXT: sea.loop.exit 0
// P-NOT: sea.box.set
// P: sea.func private @fx.loop.1.fp.lo(i32, i32) -> i64
// P: sea.func private @fx.loop.1.effect.value(i64, i32) -> i8 attributes {sea.summary.generated = {head = "1", program = "fx", role = "effect.value"}}
// P-NEXT: sea.func private @fx.loop.1.effect.count.0(i32, i32) -> i64 attributes {sea.summary.generated = {exit = 0 : i64, head = "1", program = "fx", role = "effect.count"}}
// PMAN: "at_name": "sea.loop.within",
// PMAN: "at_name": "sea.loop.value",
// PMAN-NEXT: "role": "value"
// PMAN: "at_name": "sea.loop.tile",
// PMAN-NEXT: "role": "tile"
// PMAN: "at_name": "sea.loop.count",
// PMAN-NEXT: "role": "count"
// PMAN: "name": "fx.loop.1.effect.value",
// PMAN: "role": "effect.value"
// PMAN: "exit": 0,
// PMAN-NEXT: "name": "fx.loop.1.effect.count.0",
// PMAN: "role": "effect.count"
// PMAN: "rule": "footprint",
// PMAN-NEXT: "status": "applied"
// PMAN: "rests_on": [
// PMAN-NEXT: {
// PMAN-NEXT: "check": "check-inb",
// PMAN-NEXT: "program": "fx"
// PMAN: "rule": "effect",
// PMAN-NEXT: "status": "applied"
// PMAN: "status": "instrumented",

// Summarized: lo0 = lo(s0) before the loop; at the exit, after Post's
// fresh integer and its assume, the box.set over the loop's initial
// memory from b + lo0, count_0(n, i') - lo0 cells of value(lo0 + t); no
// fresh memory for the exit (its manifest entry names the value,
// effect_value, and its fresh_sites entry is null: exit 0 passes (i, m),
// so the sites are [6, null]).
// RUN: %{rules}='effect=1 strip-markers=true manifest=%t/s.json' %t/fx.mlir -o %t/s.mlir
// RUN: sea-opt %t/s.mlir | FileCheck %s --check-prefix=S
// RUN: FileCheck %s --check-prefix=SMAN < %t/s.json
// S: %[[N:[0-9]+]] = sea.nondet "n" [1] : i32
// S: %[[A:[0-9]+]] = sea.alloca
// S-NEXT: %[[M0:[0-9]+]] = sea.mem.nondet "m" [3]
// S-NEXT: %[[C0:[0-9]+]] = sea.const 0 : i32
// S-NEXT: %[[LO0:[0-9]+]] = sea.call @fx.loop.1.fp.lo(%[[C0]], %[[N]])
// S-NOT: sea.loop iter
// S: %[[V:[0-9]+]] = sea.nondet "sea.summary.exit" [6] : i32
// S-NOT: sea.mem.nondet "sea.summary.exit"
// S: sea.assume
// S-NEXT: %[[C:[0-9]+]] = sea.call @fx.loop.1.effect.count.0(%[[N]], %[[V]])
// S-NEXT: %[[CNT:[0-9]+]] = sea.sub %[[C]], %[[LO0]] : i64
// S-NEXT: %[[PTR:[0-9]+]] = sea.ptr.add %[[A]], %[[LO0]]
// S-NEXT: %[[SET:[0-9]+]] = sea.box.set %[[M0]][%[[PTR]]] (%[[T:[^)]+]]) = 0 to %[[CNT]] {
// S-NEXT: %[[E:[0-9]+]] = sea.add %[[LO0]], %[[T]] : i64
// S-NEXT: %[[X:[0-9]+]] = sea.call @fx.loop.1.effect.value(%[[E]], %[[N]])
// S-NEXT: sea.yield %[[X]] : i8
// S-NEXT: } inplace
// S-NEXT: sea.br ^{{.*}}(%[[V]], %[[SET]] : i32, !sea.mem<!sea.ptr<64>, i8>)
// SMAN: "role": "init"
// SMAN: "role": "within"
// SMAN: "role": "value"
// SMAN: "role": "tile"
// SMAN: "role": "count"
// SMAN: "role": "step"
// SMAN: "role": "exit"
// SMAN: "exits": [
// SMAN-NEXT: {
// SMAN-NEXT: "effect_value": 1,
// SMAN-NEXT: "fresh_sites": [
// SMAN-NEXT: 6,
// SMAN-NEXT: null
// SMAN-NEXT: ],
// SMAN: "status": "summarized",

// Refusals: one error per loop (the effect's kinds); the manifest lists
// each loop as refused; the pass fails. @loaded, whose offset is loaded
// from the written memory, is not refused: a warning. @other_memory, with
// a second memory state component, is not refused either: that memory is
// loop state (docs/design/LoopWriteRules.md, section 3, "The claimed
// memory").
// RUN: not %{rules}='generate=inv effect=1 strip-markers=true manifest=%t/r.json' %t/refuse.mlir -o %t/r.mlir 2> %t/r.err
// RUN: FileCheck %s --check-prefix=REF < %t/r.err
// RUN: not grep "@loaded refused" %t/r.err
// RUN: not grep "@other_memory refused" %t/r.err
// RUN: FileCheck %s --check-prefix=REFMAN < %t/r.json
// REF: {effect}: loop 1 of program @exit_writes refused: a sea.loop.exit passes a written version{{.*}}[summarize.effect-exit-writes]
// REF-NEXT: {effect}: loop 1 of program @exit_memory refused: a sea.loop.exit passes no version of the written memory{{.*}}[summarize.effect-exit-memory]
// REF-NEXT: {effect}: loop 1 of program @no_writes refused: the loop writes no memory{{.*}}[summarize.effect-exit-memory]
// REF-NEXT: {effect}: loop 1 of program @store refused: an update other than a sea.memset of constant length (sea.store{{.*}}[summarize.effect-write-op]
// REF-NEXT: {effect}: loop 1 of program @symlen refused: an update other than a sea.memset of constant length (sea.memset{{.*}}[summarize.effect-write-op]
// REF: Warning: sea-summarize-loops: loop 1 of program @loaded: writes with an offset or length read from a memory state component of the loop (1 from the written memory, 0 from another one){{.*}}[summarize.write-from-state-memory]
// REFMAN: "exit_writes": {
// REFMAN: "refusal": "summarize.effect-exit-writes",
// REFMAN-NEXT: "rules": [
// REFMAN-NEXT: {
// REFMAN-NEXT: "refusal": "summarize.effect-exit-writes",
// REFMAN-NEXT: "rule": "effect",
// REFMAN-NEXT: "status": "refused"
// REFMAN-NEXT: },
// REFMAN-NEXT: {
// REFMAN-NEXT: "rule": "footprint",
// REFMAN-NEXT: "status": "skipped"
// REFMAN: "status": "refused"

// A function name the module has already: footprint (implied) and effect
// are refused.
// RUN: not %{rules}='generate=inv effect=1 strip-markers=true manifest=%t/c.json' %t/clash.mlir -o /dev/null 2>&1 | FileCheck %s --check-prefix=CLASH
// CLASH: {footprint}: {{.*}} the module has a symbol @clash.loop.1.effect.count.0 already{{.*}}[summarize.rule-name-clash]
// CLASH-NEXT: {effect}: {{.*}}[summarize.rule-name-clash]

// hclean (tile_effect: the tile written at next holds no pointer pieces)
// is the summary refusal summarize.mem-pointer-pieces: the fx loop after
// a store of a pointer into its memory is refused.
// RUN: not %{rules}='effect=1 strip-markers=true manifest=%t/x.json' %t/ptr.mlir -o /dev/null 2>&1 | FileCheck %s --check-prefix=CLEAN
// CLEAN: {effect}: loop 1 of program @fxptr refused{{.*}}[summarize.mem-pointer-pieces]

//--- fx.mlir
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @fx {
  %n = sea.nondet "n" [1] : i32
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %m0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^done] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp slt, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %one = sea.const 1 : i8
    %l = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [8] offset 4 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %one, %l inplace : !m
    %q = sea.ptr.index %a_ [%i] strides [8] offset 0 : !sea.ptr<64>, i32
    %m2 = sea.memset %m1[%q], %one, %l inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m2 : i32, !m
  ^out:
    sea.loop.exit 0 (%i, %m : i32, !m)
  } inv {
  ^bb0(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %t = sea.const 1 : i1
    sea.yield %t
  } post 0 {
  ^bb0(%n_: i32, %a_: !sea.ptr<64>, %i0: i32, %m0_: !m, %vi: i32, %vm: !m):
    %ok = sea.icmp eq, %vi, %n_ : i32
    sea.yield %ok
  }
^done(%k: i32, %mf: !m):
  sea.halt
}

//--- ptr.mlir
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @fxptr {
  %n = sea.nondet "n" [1] : i32
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %mr = sea.mem.nondet "m" [3] : !m
  %m0 = sea.store %mr[%a], %a inplace : !m, !sea.ptr<64>
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %m0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^done] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp slt, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %one = sea.const 1 : i8
    %l = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [8] offset 4 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %one, %l inplace : !m
    %q = sea.ptr.index %a_ [%i] strides [8] offset 0 : !sea.ptr<64>, i32
    %m2 = sea.memset %m1[%q], %one, %l inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m2 : i32, !m
  ^out:
    sea.loop.exit 0 (%i, %m : i32, !m)
  } inv {
  ^bb0(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %t = sea.const 1 : i1
    sea.yield %t
  } post 0 {
  ^bb0(%n_: i32, %a_: !sea.ptr<64>, %i0: i32, %m0_: !m, %vi: i32, %vm: !m):
    %ok = sea.icmp eq, %vi, %n_ : i32
    sea.yield %ok
  }
^done(%k: i32, %mf: !m):
  sea.halt
}

//--- refuse.mlir
!m = !sea.mem<!sea.ptr<64>, i8>
// The exiting iteration writes: the exit passes the written version.
sea.program @exit_writes {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<64>
  %c = sea.nondet "c" [2] : i1
  %m0 = sea.mem.nondet "m" [3] : !m
  sea.loop iter(%m0 : !m) ins(%a, %c : !sea.ptr<64>, i1) exits [^done] {
  ^head(%m: !m, %a_: !sea.ptr<64>, %c_: i1):
    %v = sea.const 1 : i8
    %l = sea.const 1 : i64
    %m1 = sea.memset %m[%a_], %v, %l inplace : !m
    sea.cond_br %c_, ^next, ^out
  ^next:
    sea.loop.next %m1 : !m
  ^out:
    sea.loop.exit 0 (%m1 : !m)
  }
^done(%mf: !m):
  sea.halt
}
// A second memory state component, not written: loop state.
sea.program @other_memory {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<64>
  %c = sea.nondet "c" [2] : i1
  %m0 = sea.mem.nondet "m" [3] : !m
  %g0 = sea.mem.nondet "g" [4] : !m
  sea.loop iter(%m0, %g0 : !m, !m) ins(%a, %c : !sea.ptr<64>, i1) exits [^done] {
  ^head(%m: !m, %g: !m, %a_: !sea.ptr<64>, %c_: i1):
    sea.cond_br %c_, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %l = sea.const 1 : i64
    %m1 = sea.memset %m[%a_], %v, %l inplace : !m
    sea.loop.next %m1, %g : !m, !m
  ^out:
    sea.loop.exit 0 (%m, %g : !m, !m)
  }
^done(%mf: !m, %gf: !m):
  sea.halt
}
// An exit that passes no memory.
sea.program @exit_memory {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<64>
  %c = sea.nondet "c" [2] : i1
  %m0 = sea.mem.nondet "m" [3] : !m
  sea.loop iter(%m0 : !m) ins(%a, %c : !sea.ptr<64>, i1) exits [^done] {
  ^head(%m: !m, %a_: !sea.ptr<64>, %c_: i1):
    sea.cond_br %c_, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %l = sea.const 1 : i64
    %m1 = sea.memset %m[%a_], %v, %l inplace : !m
    sea.loop.next %m1 : !m
  ^out:
    sea.loop.exit 0
  }
^done:
  sea.halt
}
// A loop that writes no memory.
sea.program @no_writes {
  %c = sea.nondet "c" [1] : i1
  %m0 = sea.mem.nondet "m" [2] : !m
  sea.loop iter(%m0 : !m) ins(%c : i1) exits [^done] {
  ^head(%m: !m, %c_: i1):
    sea.cond_br %c_, ^body, ^out
  ^body:
    sea.loop.next %m : !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  }
^done(%mf: !m):
  sea.halt
}
// A store (the first stage takes memsets of constant length only).
sea.program @store {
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
// A memset of a symbolic length.
sea.program @symlen {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<64>
  %c = sea.nondet "c" [2] : i1
  %l = sea.nondet "l" [3] : i64
  %m0 = sea.mem.nondet "m" [4] : !m
  sea.loop iter(%m0 : !m) ins(%a, %c, %l : !sea.ptr<64>, i1, i64) exits [^done] {
  ^head(%m: !m, %a_: !sea.ptr<64>, %c_: i1, %l_: i64):
    sea.cond_br %c_, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %m1 = sea.memset %m[%a_], %v, %l_ inplace : !m
    sea.loop.next %m1 : !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  }
^done(%mf: !m):
  sea.halt
}
// The offset is loaded from memory.
sea.program @loaded {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<64>
  %c = sea.nondet "c" [2] : i1
  %m0 = sea.mem.nondet "m" [3] : !m
  sea.loop iter(%m0 : !m) ins(%a, %c : !sea.ptr<64>, i1) exits [^done] {
  ^head(%m: !m, %a_: !sea.ptr<64>, %c_: i1):
    sea.cond_br %c_, ^body, ^out
  ^body:
    %x = sea.load %m[%a_] : !m -> i8
    %p = sea.ptr.index %a_ [%x] strides [1] offset 0 : !sea.ptr<64>, i8
    %v = sea.const 1 : i8
    %l = sea.const 1 : i64
    %m1 = sea.memset %m[%p], %v, %l inplace : !m
    sea.loop.next %m1 : !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  }
^done(%mf: !m):
  sea.halt
}

//--- clash.mlir
!m = !sea.mem<!sea.ptr<64>, i8>
sea.func private @clash.loop.1.effect.count.0(i1) -> i64
sea.program @clash {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<64>
  %c = sea.nondet "c" [2] : i1
  %m0 = sea.mem.nondet "m" [3] : !m
  sea.loop iter(%m0 : !m) ins(%a, %c : !sea.ptr<64>, i1) exits [^done] {
  ^head(%m: !m, %a_: !sea.ptr<64>, %c_: i1):
    sea.cond_br %c_, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %l = sea.const 1 : i64
    %m1 = sea.memset %m[%a_], %v, %l inplace : !m
    sea.loop.next %m1 : !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  }
^done(%mf: !m):
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
