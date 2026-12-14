// The parts of an assert in a helper inlined at two call sites
// (callsite(<callee> at <caller>)): `at` is the assert's own innermost
// position, the same for both; ` inlined-at=` after it (jsonl
// `at_inlined`, an array) names the call sites, innermost caller first, as
// on the replay lines, and tells the parts apart. fail-at= gets
// fail-at-inlined= (jsonl `fail_at_inlined`), and the assumed asserts'
// locations one ` inlined-at=` after each, as assert-path
// (jsonl `at_inlined`, manifest `assumed_at_inlined`: arrays parallel to
// the locations, as `path_inlined`). A part whose assert was not inlined
// has none.
// RUN: sea-vc %s --program=two --lower --split-asserts --split-asserts-log | FileCheck %s --check-prefix=SPLIT
// RUN: sea-vc %s --program=two --lower --split-asserts --split-asserts-log --format=jsonl | FileCheck %s --check-prefix=SPLITJ
// RUN: sea-vc %s --program=two --lower --split-asserts --split-asserts-log > %t.split.txt
// RUN: sea-vc %s --program=two --lower --split-asserts --split-asserts-log --format=jsonl > %t.split.jsonl
// RUN: %python %sea_src_root/utils/jsonl-check.py --text %t.split.txt --jsonl %t.split.jsonl \
// RUN:   --require split-asserts.part:at_inlined,fail_at_inlined --require split-asserts.assumed:at_inlined
// RUN: rm -rf %t.dir
// RUN: sea-vc %s --program=two --lower --split-asserts --vcgen-only --split-asserts-dir=%t.dir > /dev/null
// RUN: %python -c "import json,sys; [print('part', p['index'], p['at'], p.get('at_inlined'), p['assumed_at'], p.get('assumed_at_inlined')) for p in json.load(open(sys.argv[1]))['parts']]" %t.dir/manifest.json | FileCheck %s --check-prefix=MAN
// RUN: not sea-vc %s --program=amb --lower --split-asserts --split=@t.c:5 > %t.amb.out 2> %t.amb.err
// RUN: FileCheck %s --check-prefix=AMB --input-file=%t.amb.err
// RUN: sea-vc %s --program=inb --check-inb --check-inb-range-fold=off --lower --seam --ackermannize=off | FileCheck %s --check-prefix=INB
// RUN: sea-vc %s --program=inb --check-inb --check-inb-range-fold=off --lower --seam --ackermannize=off --format=jsonl | FileCheck %s --check-prefix=INBJ

// SPLIT: split-asserts.part: 0 at=main.c:9:3 assumed=0 result=unsat
// SPLIT-NOT: inlined-at=
// SPLIT: split-asserts.assumed: 0 none
// SPLIT: split-asserts.part: 1 at=h.c:3:5 inlined-at=main.c:10:3 assumed=1 result=unsat
// SPLIT-NOT: fail-at=
// SPLIT: split-asserts.assumed: 1 main.c:9:3 part=0{{$}}
// SPLIT: split-asserts.part: 2 at=h.c:3:5 inlined-at=g.c:7:2,main.c:11:3 assumed=2 result=sat
// SPLIT-SAME: fail-at=h.c:3:5 fail-at-inlined=g.c:7:2,main.c:11:3
// SPLIT: split-asserts.assumed: 2 main.c:9:3 part=0 h.c:3:5 inlined-at=main.c:10:3 part=1{{$}}
// SPLIT: result: sat
// SPLITJ: {"kind":"split-asserts.part","part":0,"at":"main.c:9:3","assumed":0,
// SPLITJ: {"kind":"split-asserts.assumed","part":0,"at":[],"parts":[],"text"
// SPLITJ: {"kind":"split-asserts.part","part":1,"at":"h.c:3:5","at_inlined":["main.c:10:3"],"assumed":1,
// SPLITJ: {"kind":"split-asserts.assumed","part":1,"at":["main.c:9:3"],"parts":[0],"text"
// SPLITJ: {"kind":"split-asserts.part","part":2,"at":"h.c:3:5","at_inlined":["g.c:7:2","main.c:11:3"],"assumed":2,
// SPLITJ-SAME: "fail_at":"h.c:3:5","fail_at_inlined":["g.c:7:2","main.c:11:3"]
// SPLITJ: {"kind":"split-asserts.assumed","part":2,"at":["main.c:9:3","h.c:3:5"],"at_inlined":{{\[\[\],\["main.c:10:3"\]\]}},"parts":[0,1],"text"
// MAN: part 0 main.c:9:3 None [] None
// MAN: part 1 h.c:3:5 ['main.c:10:3'] ['main.c:9:3'] None
// MAN: part 2 h.c:3:5 ['g.c:7:2', 'main.c:11:3'] ['main.c:9:3', 'h.c:3:5'] {{\[\[\], \['main.c:10:3'\]\]}}
sea.program @two {
  %x = sea.nondet "x" [0] : i8
  %c10 = sea.const 10 : i8
  %c11 = sea.const 11 : i8
  %c12 = sea.const 12 : i8
  %c5 = sea.const 5 : i8
  %pre = sea.icmp ult, %x, %c10 : i8
  sea.assume %pre
  %a0 = sea.icmp ult, %x, %c12 : i8
  sea.assert %a0 loc("main.c":9:3)
  %a1 = sea.icmp ult, %x, %c11 : i8 loc(callsite("h.c":3:5 at "main.c":10:3))
  sea.assert %a1 loc(callsite("h.c":3:5 at "main.c":10:3))
  %a2 = sea.icmp ne, %x, %c5 : i8 loc(callsite("h.c":3:5 at callsite("g.c":7:2 at "main.c":11:3)))
  sea.assert %a2 loc(callsite("h.c":3:5 at callsite("g.c":7:2 at "main.c":11:3)))
  sea.halt
}

// --check-inb: a store in a helper inlined at two lines, one in bounds,
// one out: the check parts share `at` (the store), `inlined-at` names the
// caller.
// INB: check-inb.part: 0 id=0 at=h.c:5:3 inlined-at=main.c:10:3 result=unsat
// INB-NOT: fail-at
// INB: check-inb.part: 1 id=1 at=h.c:5:3 inlined-at=main.c:11:3 result=sat
// INB-SAME: fail-at=h.c:5:3 fail-at-inlined=main.c:11:3
// INB: result: sat
// INBJ: {"kind":"check-inb.part","part":0,"id":0,"at":"h.c:5:3","at_inlined":["main.c:10:3"],
// INBJ: {"kind":"check-inb.part","part":1,"id":1,"at":"h.c:5:3","at_inlined":["main.c:11:3"],
// INBJ-SAME: "fail_at":"h.c:5:3","fail_at_inlined":["main.c:11:3"]
// An ambiguous split selector stops the job (vc.split-target, the AMB
// case of split/split-asserts-selectors.mlir, its program inlined at
// main.c:20:3): the part is named by its position and call sites.
// AMB: --split-asserts part 0 (at=t.c:10:3 inlined-at=main.c:20:3, no part run): split selector '@t.c:5' is ambiguous
// AMB: [vc.split-target]
sea.program @amb {
  %v0 = sea.nondet "x" [1] : i8 loc(callsite("t.c":4:7 at "main.c":20:3))
  %v1 = sea.const 7 : i8
  %v2 = sea.icmp ult, %v0, %v1 : i8 loc(callsite("t.c":5:10 at "main.c":20:3))
  %v3 = sea.icmp ne, %v0, %v1 : i8 loc(callsite("t.c":5:10 at "main.c":20:3))
  %v4 = sea.and %v2, %v3 : i1 loc(callsite("t.c":5:3 at "main.c":20:3))
  %t = sea.const 1 : i1
  %v5 = sea.and %v4, %t : i1 loc(callsite("t.c":6:3 at "main.c":20:3))
  sea.cond_br %v4, ^left, ^right loc(callsite("t.c":7:3 at "main.c":20:3))
^left:
  %v6 = sea.icmp eq, %v0, %v1 : i8 loc(callsite("t.c":8:3 at "main.c":20:3))
  sea.br ^join(%v6 : i1) loc(callsite("t.c":8:9 at "main.c":20:3))
^right:
  sea.br ^join(%v5 : i1) loc(callsite("t.c":9:3 at "main.c":20:3))
^join(%v7 : i1):
  sea.assert %v7 loc(callsite("t.c":10:3 at "main.c":20:3))
  sea.halt
}

!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @inb {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c16 = sea.const 16 : i64
  %a = sea.malloc %c16 align 8 [1] : i64 -> !sea.ptr<64>
  %i = sea.nondet "i" [2] : i64
  %c15 = sea.const 15 : i64
  %lt = sea.icmp ult, %i, %c15 : i64
  sea.assume %lt
  %p = sea.ptr.add %a, %i : !sea.ptr<64>, i64
  %v = sea.const 1 : i8
  %m1 = sea.store %m0[%p], %v inplace : !m, i8 loc(callsite("h.c":5:3 at "main.c":10:3))
  %c1 = sea.const 1 : i64
  %q = sea.ptr.add %p, %c1 : !sea.ptr<64>, i64
  %w = sea.const 2 : i16
  %m2 = sea.store %m1[%q], %w inplace : !m, i16 loc(callsite("h.c":5:3 at "main.c":11:3))
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
