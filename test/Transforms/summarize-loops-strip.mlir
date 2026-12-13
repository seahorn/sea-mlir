// RUN: sea-opt --mlir-print-debuginfo --sea-summarize-loops='strip-markers=true manifest=%t.json' %s 2>%t.err | FileCheck %s
// RUN: FileCheck %s --check-prefix=MAN < %t.json
// RUN: FileCheck %s --check-prefix=NONAME < %t.json
// RUN: FileCheck %s --check-prefix=EDGE < %t.json
// RUN: FileCheck %s --check-prefix=WARN < %t.err
// RUN: sea-opt --mlir-print-debuginfo --sea-summarize-loops='manifest=-' %s 2>/dev/null | FileCheck %s --check-prefix=KEEP
// RUN: not sea-opt --sea-summarize-loops='strip-markers=true' %s 2>&1 | FileCheck %s --check-prefix=NOMAN
// RUN: sea-opt --sea-summarize-loops %s 2>/dev/null > %t.sum.mlir
// RUN: not sea-opt --mlir-print-debuginfo --sea-summarize-loops='strip-markers=true manifest=%t.2.json' %t.sum.mlir 2>&1 | FileCheck %s --check-prefix=MARKED

// sea-summarize-loops{strip-markers manifest=} (docs/design/PureLoops.md,
// "Summaries in two stages"): the obligation program without the markers
// that make sea-vc call its sat unconfirmed (the attribute sea.summarized,
// the context entry `*` of the summarized iteration's sites), and the
// manifest that keeps what they said: per loop, the fresh site of each
// state component and exit value, the body's sites, and the role of each
// obligation and body assert, named by its location.

// CHECK-LABEL: sea.program @count {
// CHECK-NOT: ctx
// CHECK: sea.nondet "sea.summary.state" [3] : i32
// CHECK: sea.nondet "x" [2] : i32
// CHECK: sea.nondet "sea.summary.exit" [4] : i32
// CHECK-LABEL: sea.program @nested

// The manifest: keys in alphabetical order.
// MAN: "format": "sea-summary-manifest",
// MAN: "count": {
// MAN: "asserts": [
// MAN: "at": "{{.*}}summarize-loops-strip.mlir:[[#LOOP:]]:3",
// MAN-NEXT: "at_name": "sea.summary.init",
// MAN-NEXT: "role": "init"
// MAN: "at": "{{.*}}summarize-loops-strip.mlir:[[#LOOP+8]]:5",
// MAN-NEXT: "role": "body"
// MAN: "at": "{{.*}}summarize-loops-strip.mlir:[[#LOOP+10]]:5",
// MAN-NEXT: "at_name": "sea.summary.step",
// MAN-NEXT: "role": "step"
// MAN: "at": "{{.*}}summarize-loops-strip.mlir:[[#LOOP+12]]:5",
// MAN-NEXT: "at_name": "sea.summary.exit",
// MAN-NEXT: "exit": 0,
// MAN-NEXT: "role": "exit"
// MAN: "at": "{{.*}}summarize-loops-strip.mlir:[[#LOOP]]:3",
// MAN-NEXT: "exits": [
// MAN-NEXT: {
// MAN-NEXT: "fresh_sites": [
// MAN-NEXT: 4
// MAN-NEXT: ],
// MAN-NEXT: "index": 0,
// MAN-NEXT: "post": true,
// MAN-NEXT: "values": [
// MAN-NEXT: {
// MAN-NEXT: "name": "r",
// MAN-NEXT: "type": "i32"
// The names: of the head block's argument (state `i`), else of the
// loop's operand (input `n`), of the exit block's argument (exit value
// `r`); none when no NameLoc names the value (@ambig's state).
// MAN: "head": "1",
// MAN-NEXT: "index": 0,
// MAN-NEXT: "ins": [
// MAN-NEXT: {
// MAN-NEXT: "name": "n",
// MAN-NEXT: "type": "i32"
// MAN: "iteration_sites": [
// MAN-NEXT: 2
// MAN-NEXT: ],
// MAN-NEXT: "state": [
// MAN-NEXT: {
// MAN-NEXT: "fresh_site": 3,
// MAN-NEXT: "name": "i",
// MAN-NEXT: "type": "i32"
// MAN: "status": "summarized"
// (its init operand %c0 is named, but a state takes no name from it)
// NONAME: "ambig": {
// NONAME: "state": [
// NONAME-NEXT: {
// NONAME-NEXT: "fresh_site": 0,
// NONAME-NEXT: "type": "i32"

// @two: an input's head argument name (`bound`) wins over its operand's
// (`n`); a constant input takes the constant's name (`seven`); an exit
// without Post_j has no fresh sites but lists its values, named or not.
// EDGE: "two": {
// EDGE: "exits": [
// EDGE-NEXT: {
// EDGE-NEXT: "fresh_sites": [],
// EDGE-NEXT: "index": 0,
// EDGE-NEXT: "post": false,
// EDGE-NEXT: "values": [
// EDGE-NEXT: {
// EDGE-NEXT: "name": "r",
// EDGE-NEXT: "type": "i32"
// EDGE-NEXT: },
// EDGE-NEXT: {
// EDGE-NEXT: "type": "i32"
// EDGE-NEXT: }
// EDGE-NEXT: ]
// EDGE: "ins": [
// EDGE-NEXT: {
// EDGE-NEXT: "name": "bound",
// EDGE-NEXT: "type": "i32"
// EDGE-NEXT: },
// EDGE-NEXT: {
// EDGE-NEXT: "name": "seven",
// EDGE-NEXT: "type": "i32"
// EDGE-NEXT: }
// EDGE-NEXT: ],
// MAN: "nested": {
// MAN: "refusal": "summarize.nested",
// MAN-NEXT: "status": "refused"
// MAN: "stripped": true,
// MAN-NEXT: "version": 2

// A refused loop keeps its summary.
// WARN-DAG: [summarize.nested]
// Two asserts at one location: the manifest cannot tell them apart.
// WARN-DAG: the manifest names an assert by a location that is not unique in program @ambig: 'x.c:3:1'{{.*}}[summarize.manifest-ambiguous]

// Without strip-markers the markers stay; the manifest says so.
// KEEP: "stripped": false
// KEEP: sea.program @count attributes {sea.summarized = 1 : i64}
// KEEP: ctx [*]

// NOMAN: [summarize.strip-no-manifest]
// MARKED: [summarize.strip-marked-input]

sea.program @count {
  %n = sea.nondet "n" [1] : i32 loc("n")
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) ins(%n : i32) exits [^done] {
  ^head(%i: i32 loc("i"), %n_: i32):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out {sea.block_ids = ["1"]}
  ^body:
    %x = sea.nondet "x" [2] : i32
    %c1 = sea.const 1 : i32
    %ok = sea.icmp ule, %i, %n_ : i32
    sea.assert %ok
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
^done(%r: i32 loc("r")):
  sea.halt
}

sea.program @nested {
  %c0 = sea.const 0 : i32
  sea.br ^outer
^outer:
  %c = sea.nondet "c" [1] : i1
  sea.loop iter(%c0 : i32) exits [^next] {
  ^h(%i: i32):
    sea.loop.exit 0
  } inv {
  ^bb0(%i: i32):
    %t = sea.const 1 : i1
    sea.yield %t
  }
^next:
  sea.cond_br %c, ^outer, ^end
^end:
  sea.halt
}

sea.program @ambig {
  %c0 = sea.const 0 : i32 loc("c0")
  sea.loop iter(%c0 : i32) exits [^done] {
  ^h(%i: i32):
    %t = sea.const 1 : i1
    sea.assert %t loc("x.c":3:1)
    sea.loop.exit 0
  } inv {
  ^bb0(%i: i32):
    %t = sea.const 1 : i1
    sea.yield %t
  }
^done:
  %t = sea.const 1 : i1
  sea.assert %t loc("x.c":3:1)
  sea.halt
}

sea.program @two {
  %n = sea.nondet "n" [1] : i32 loc("n")
  %k = sea.const 7 : i32 loc("seven")
  %c0 = sea.const 0 : i32 loc("zero")
  sea.loop iter(%c0 : i32) ins(%n, %k : i32, i32) exits [^mid, ^mid2] {
  ^head(%i: i32, %n_: i32 loc("bound"), %k_: i32):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out {sea.block_ids = ["1"]}
  ^body:
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    %eq = sea.icmp eq, %i1, %k_ : i32
    sea.cond_br %eq, ^out2, ^cont
  ^cont:
    sea.loop.next %i1 : i32
  ^out:
    sea.loop.exit 0 (%i, %k_ : i32, i32)
  ^out2:
    sea.loop.exit 1 (%i1 : i32)
  } inv {
  ^bb0(%i: i32, %n_: i32, %k_: i32):
    %t = sea.const 1 : i1
    sea.yield %t
  } post 1 {
  ^bb0(%n_: i32, %k_: i32, %i0: i32, %v: i32):
    %t = sea.const 1 : i1
    sea.yield %t
  }
^mid(%r: i32 loc("r"), %s: i32):
  sea.br ^go
^mid2(%r2: i32):
  sea.br ^go
^go:
  sea.loop iter(%c0 : i32) ins(%k : i32) exits [^done] {
  ^h2(%j: i32, %k2: i32):
    %lt = sea.icmp ult, %j, %k2 : i32
    sea.cond_br %lt, ^b2, ^o2 {sea.block_ids = ["2"]}
  ^b2:
    sea.loop.next %j : i32
  ^o2:
    sea.loop.exit 0
  } inv {
  ^bb0(%j: i32, %k2: i32):
    %t = sea.const 1 : i1
    sea.yield %t
  }
^done:
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
