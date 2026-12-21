// The fuzz program map (FuzzMap, include/sea/Interp/FuzzMap.h;
// docs/design/FuzzGuidance.md, section 3): its ids on programs with a CFG
// loop, nested sea.loop ops with inv / post regions, unrolled copies,
// box bodies, an axiom instance and a sea.cond_br to one block twice; and,
// checked by the driver on random runs of the interpreter, every block
// entry is an edge of the map, every assume passed or blocking is a gate,
// every comparison evaluated is listed and a site's dynamic context is
// what the run gives it (unittests/FuzzMap).
// RUN: sea-fuzz-map-test %s | FileCheck %s

// A CFG loop: ^h and ^body are a WTO component, so the site read in ^body
// has a dynamic context and the one in the entry has none. ^body branches
// to ^h twice: one edge. The assume of ^exit is a negated comparison; the
// one of ^fail is followed by assert false. The addr.cmp's width is the
// address width.
// CHECK-LABEL: program: @cfg blocks=5 edges=6 gates=3 cmps=5 sites=2
// CHECK-NEXT: block: 0 entry loop=-
// CHECK-NEXT: block: 1 head loop=-
// CHECK-NEXT: block: 2 twice loop=-
// CHECK-NEXT: block: 3 out loop=-
// CHECK-NEXT: block: 4 fail loop=-
// CHECK-NEXT: edge: 0 -1 0
// CHECK-NEXT: edge: 1 0 1
// CHECK-NEXT: edge: 2 1 2
// CHECK-NEXT: edge: 3 1 3
// CHECK-NEXT: edge: 4 2 1
// CHECK-NEXT: edge: 5 3 4
// CHECK-NEXT: gate: 0 le assume=1 axiom=0 before-assert-false=0 cmp=2 negated=1
// CHECK-NEXT: gate: 1 aok assume=1 axiom=0 before-assert-false=0 cmp=3 negated=0
// CHECK-NEXT: gate: 2 pre assume=1 axiom=0 before-assert-false=1 cmp=4 negated=0
// CHECK-NEXT: cmp: 0 lt pred=ult width=8 role=branch
// CHECK-NEXT: cmp: 1 small pred=ult width=8 role=branch
// CHECK-NEXT: cmp: 2 gt pred=ugt width=8 role=assume
// CHECK-NEXT: cmp: 3 acmp pred=ule width=16 role=assume
// CHECK-NEXT: cmp: 4 eq pred=eq width=8 role=assume
// CHECK-NEXT: site: 0 n site=1 memory=0 ctx=- dynamic=0
// CHECK-NEXT: site: 1 x site=2 memory=0 ctx=- dynamic=1
// CHECK-NEXT: checked: @cfg runs=64 edges-taken=6
sea.program @cfg {
  %n = sea.nondet "n" [1] : i8 loc("n")
  %z = sea.const 0 : i8
  sea.br ^h(%z : i8) loc("entry")
^h(%i: i8):
  %lt = sea.icmp ult, %i, %n : i8 loc("lt")
  sea.cond_br %lt, ^body, ^exit loc("head")
^body:
  %x = sea.nondet "x" [2] : i8 loc("x")
  %one = sea.const 1 : i8
  %i1 = sea.add %i, %one : i8
  %small = sea.icmp ult, %x, %n : i8 loc("small")
  sea.cond_br %small, ^h(%i1 : i8), ^h(%i1 : i8) loc("twice")
^exit:
  %t = sea.const 1 : i1
  %gt = sea.icmp ugt, %i, %n : i8 loc("gt")
  %le = sea.xor %gt, %t : i1
  sea.assume %le loc("le")
  %p = sea.zext %n : i8 to i16
  %a = sea.addr.from_int %p : i16 to !sea.addr<16>
  %z16 = sea.const 0 : i16
  %b = sea.addr.from_int %z16 : i16 to !sea.addr<16>
  %ac = sea.addr.cmp ule, %b, %a : !sea.addr<16> loc("acmp")
  sea.assume %ac loc("aok")
  sea.br ^fail loc("out")
^fail:
  %e = sea.icmp eq, %i, %n : i8 loc("eq")
  sea.assume %e loc("pre")
  %f = sea.const 0 : i1
  sea.assert %f
  sea.halt loc("fail")
}

// Nested sea.loop ops: the blocks of a loop body follow the block that the
// loop ends, then the next block of the region (the order of
// sea-stamp-block-ids). sea.loop goes to its head, loop.next to its loop's
// head, loop.exit to the exit it names. The inv and post regions are no
// blocks; their comparisons are listed (role value). Every site in a loop
// body has a dynamic context.
// CHECK-LABEL: program: @nested blocks=9 edges=11 gates=1 cmps=4 sites=2
// CHECK-NEXT: block: 0 outer loop=-
// CHECK-NEXT: block: 1 ohead loop=outer
// CHECK-NEXT: block: 2 inner loop=outer
// CHECK-NEXT: block: 3 ihead loop=inner
// CHECK-NEXT: block: 4 inext loop=inner
// CHECK-NEXT: block: 5 iexit loop=inner
// CHECK-NEXT: block: 6 onext loop=outer
// CHECK-NEXT: block: 7 oexit loop=outer
// CHECK-NEXT: block: 8 done loop=-
// CHECK-NEXT: edge: 0 -1 0
// CHECK-NEXT: edge: 1 0 1
// CHECK-NEXT: edge: 2 1 2
// CHECK-NEXT: edge: 3 1 7
// CHECK-NEXT: edge: 4 2 3
// CHECK-NEXT: edge: 5 3 4
// CHECK-NEXT: edge: 6 3 5
// CHECK-NEXT: edge: 7 4 3
// CHECK-NEXT: edge: 8 5 6
// CHECK-NEXT: edge: 9 6 1
// CHECK-NEXT: edge: 10 7 8
// CHECK-NEXT: gate: 0 got assume=1 axiom=0 before-assert-false=0 cmp=- negated=0
// CHECK-NEXT: cmp: 0 olt pred=ult width=32 role=branch
// CHECK-NEXT: cmp: 1 ilt pred=ult width=32 role=branch
// CHECK-NEXT: cmp: 2 inv pred=ule width=32 role=value
// CHECK-NEXT: cmp: 3 post pred=eq width=32 role=value
// CHECK-NEXT: site: 0 a site=1 memory=0 ctx=- dynamic=1
// CHECK-NEXT: site: 1 b site=2 memory=0 ctx=- dynamic=1
// CHECK-NEXT: checked: @nested runs=64 edges-taken=11
sea.program @nested {
  %z = sea.const 0 : i32
  %two = sea.const 2 : i32
  sea.loop iter(%z : i32) ins(%two : i32) exits [^done] {
  ^oh(%i: i32, %n: i32):
    %olt = sea.icmp ult, %i, %n : i32 loc("olt")
    %a = sea.nondet "a" [1] : i1 loc("a")
    sea.cond_br %olt, ^ob, ^oo loc("ohead")
  ^ob:
    %z2 = sea.const 0 : i32
    sea.loop iter(%z2 : i32) ins(%n : i32) exits [^idone] {
    ^ih(%j: i32, %m: i32):
      %ilt = sea.icmp ult, %j, %m : i32 loc("ilt")
      sea.cond_br %ilt, ^ib, ^io loc("ihead")
    ^ib:
      %b = sea.nondet "b" [2] : i1 loc("b")
      %one = sea.const 1 : i32
      %j1 = sea.add %j, %one : i32
      sea.loop.next %j1 : i32 loc("inext")
    ^io:
      sea.loop.exit 0 (%j : i32) loc("iexit")
    } inv {
    ^bb0(%j: i32, %m: i32):
      %ok = sea.icmp ule, %j, %m : i32 loc("inv")
      sea.yield %ok
    } post 0 {
    ^bb0(%m: i32, %j0: i32, %v: i32):
      %ok = sea.icmp eq, %v, %m : i32 loc("post")
      sea.yield %ok
    } loc("inner")
  ^idone(%r: i32):
    %one = sea.const 1 : i32
    %i1 = sea.add %i, %one : i32
    sea.loop.next %i1 : i32 loc("onext")
  ^oo:
    sea.loop.exit 0 loc("oexit")
  } loc("outer")
^done:
  %t = sea.const 1 : i1
  sea.assume %t loc("got")
  sea.halt loc("done")
}

// Unrolled copies: the sites carry their contexts; no loop, so no dynamic
// context.
// CHECK-LABEL: program: @unrolled blocks=1 edges=1 gates=0 cmps=1 sites=2
// CHECK: site: 0 c0 site=7 memory=0 ctx=[0] dynamic=0
// CHECK-NEXT: site: 1 c1 site=7 memory=0 ctx=[1] dynamic=0
// CHECK-NEXT: checked: @unrolled runs=64 edges-taken=1
sea.program @unrolled {
  %x = sea.nondet "nd" [7] ctx [0] : i32 loc("c0")
  %y = sea.nondet "nd" [7] ctx [1] : i32 loc("c1")
  %e = sea.icmp eq, %x, %y : i32 loc("e")
  sea.halt loc("h")
}

// Box bodies are no blocks; their comparisons are listed. The memory site
// is a site.
// CHECK-LABEL: program: @boxes blocks=1 edges=1 gates=1 cmps=3 sites=1
// CHECK-NEXT: block: 0 h loop=-
// CHECK-NEXT: edge: 0 -1 0
// CHECK-NEXT: gate: 0 g assume=1 axiom=0 before-assert-false=0 cmp=- negated=0
// CHECK-NEXT: cmp: 0 inset pred=ult width=64 role=value
// CHECK-NEXT: cmp: 1 inall pred=ule width=8 role=value
// CHECK-NEXT: cmp: 2 top pred=ne width=8 role=value
// CHECK-NEXT: site: 0 m site=0 memory=1 ctx=- dynamic=0
// CHECK-NEXT: checked: @boxes runs=64 edges-taken=1
!m8 = !sea.mem<!sea.addr<8>, i8>
sea.program @boxes {
  %m0 = sea.mem.nondet "m" [0] : !m8 loc("m")
  %c10 = sea.const 10 : i8
  %a = sea.addr.from_int %c10 : i8 to !sea.addr<8>
  %n = sea.const 3 : i64
  %m1 = sea.box.set %m0[%a] (%t) = 0 to %n {
    %k = sea.const 2 : i64
    %s = sea.icmp ult, %t, %k : i64 loc("inset")
    %v = sea.zext %s : i1 to i8
    sea.yield %v : i8
  } inplace : !m8
  %all = sea.box.all (%i) = (0) to (%n) {
    %i8 = sea.trunc %i : i64 to i8
    %p = sea.addr.add %a, %i8 : !sea.addr<8>, i8
    %x = sea.load %m1[%p] : !m8 -> i8
    %one = sea.const 1 : i8
    %le = sea.icmp ule, %x, %one : i8 loc("inall")
    sea.yield %le
  }
  sea.assume %all loc("g")
  %y = sea.load %m1[%a] : !m8 -> i8
  %z = sea.const 0 : i8
  %nz = sea.icmp ne, %y, %z : i8 loc("top")
  sea.halt loc("h")
}

// An axiom instance (an assume marked sea.axiom, listed in the program's
// sea.axioms) is a gate with axiom=1.
// CHECK-LABEL: program: @axiom blocks=1 edges=1 gates=1 cmps=1 sites=1
// CHECK: gate: 0 inst assume=1 axiom=1 before-assert-false=0 cmp=0 negated=0
// CHECK: checked: @axiom runs=64 edges-taken=1
sea.program @axiom attributes {sea.axioms = ["ax"]} {
  %x = sea.nondet "x" [1] : i8 loc("x")
  %z = sea.const 0 : i8
  %ge = sea.icmp uge, %x, %z : i8 loc("ge")
  sea.assume %ge {sea.axiom = "ax"} loc("inst")
  sea.halt loc("h")
}

// A sea.loop with loop.exit 1 inside a CFG loop, and a sea.unreachable gate.
// CHECK-LABEL: program: @mix blocks=11 edges=14 gates=1 cmps=2 sites=4
// CHECK-NEXT: block: 0 entry loop=-
// CHECK-NEXT: block: 1 head loop=-
// CHECK-NEXT: block: 2 lp loop=-
// CHECK-NEXT: block: 3 lhead loop=lp
// CHECK-NEXT: block: 4 lb loop=lp
// CHECK-NEXT: block: 5 lnext loop=lp
// CHECK-NEXT: block: 6 lexit1 loop=lp
// CHECK-NEXT: block: 7 lexit0 loop=lp
// CHECK-NEXT: block: 8 d1 loop=-
// CHECK-NEXT: block: 9 d2 loop=-
// CHECK-NEXT: block: 10 unr loop=-
// CHECK-NEXT: edge: 0 -1 0
// CHECK-NEXT: edge: 1 0 1
// CHECK-NEXT: edge: 2 1 2
// CHECK-NEXT: edge: 3 1 10
// CHECK-NEXT: edge: 4 2 3
// CHECK-NEXT: edge: 5 3 4
// CHECK-NEXT: edge: 6 3 7
// CHECK-NEXT: edge: 7 4 6
// CHECK-NEXT: edge: 8 4 5
// CHECK-NEXT: edge: 9 5 3
// CHECK-NEXT: edge: 10 6 9
// CHECK-NEXT: edge: 11 7 8
// CHECK-NEXT: edge: 12 8 1
// CHECK-NEXT: edge: 13 9 1
// CHECK-NEXT: gate: 0 unr assume=0 axiom=0 before-assert-false=0 cmp=- negated=0
// CHECK-NEXT: cmp: 0 lt pred=ult width=8 role=branch
// CHECK-NEXT: cmp: 1 jl pred=ult width=32 role=branch
// CHECK-NEXT: site: 0 n site=1 memory=0 ctx=- dynamic=0
// CHECK-NEXT: site: 1 b site=2 memory=0 ctx=- dynamic=1
// CHECK-NEXT: site: 2 c site=3 memory=0 ctx=- dynamic=1
// CHECK-NEXT: site: 3 k site=4 memory=0 ctx=- dynamic=0
// CHECK-NEXT: checked: @mix runs=64 edges-taken=14
sea.program @mix {
  %n = sea.nondet "n" [1] : i8 loc("n")
  %z = sea.const 0 : i8
  sea.br ^h(%z : i8) loc("entry")
^h(%i: i8):
  %lt = sea.icmp ult, %i, %n : i8 loc("lt")
  sea.cond_br %lt, ^body, ^exit loc("head")
^body:
  %z2 = sea.const 0 : i32
  %two = sea.const 2 : i32
  sea.loop iter(%z2 : i32) ins(%two : i32) exits [^d1, ^d2] {
  ^lh(%j: i32, %m: i32):
    %b = sea.nondet "b" [2] : i1 loc("b")
    %jl = sea.icmp ult, %j, %m : i32 loc("jl")
    sea.cond_br %jl, ^lb, ^lo loc("lhead")
  ^lb:
    %one = sea.const 1 : i32
    %j1 = sea.add %j, %one : i32
    sea.cond_br %b, ^lo2, ^ln loc("lb")
  ^ln:
    sea.loop.next %j1 : i32 loc("lnext")
  ^lo2:
    sea.loop.exit 1 loc("lexit1")
  ^lo:
    sea.loop.exit 0 loc("lexit0")
  } loc("lp")
^d1:
  %c = sea.nondet "c" [3] : i8 loc("c")
  %o = sea.const 1 : i8
  %i1 = sea.add %i, %o : i8
  sea.br ^h(%i1 : i8) loc("d1")
^d2:
  %o2 = sea.const 1 : i8
  %i2 = sea.add %i, %o2 : i8
  sea.br ^h(%i2 : i8) loc("d2")
^exit:
  %k = sea.nondet "k" [4] : i8 loc("k")
  sea.unreachable loc("unr")
}

// CHECK: failures: 0

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
