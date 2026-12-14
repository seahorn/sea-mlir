// sea-vc --split-asserts --split-asserts-only=<selector> checks one assert:
// the one whose `split-asserts.part` line has the selector's fields
// (name=, at=, inlined-at=, conjunct=, ctx=, part=; a lone word is a name).
// Its part is the one of the full split, the other asserts assumed on the
// way to it and not checked: `split-asserts.only:` says how many, and under=
// names `earlier-asserts` when the checked assert rests on some. Exactly
// one assert must match: none or several is an error, no part run.
// RUN: sea-vc %s --program=p --lower --range-fold=on --split-asserts --split-asserts-only=claim.ne | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --program=p --lower --range-fold=on --split-asserts --split-asserts-only=at=main.c:13:3 | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --program=p --lower --range-fold=on --split-asserts --split-asserts-only=part=2 | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --program=p --lower --range-fold=on --split-asserts --split-asserts-only=name=claim.range | FileCheck %s --check-prefix=FPART
// RUN: sea-vc %s --program=p --lower --range-fold=on --split-asserts --split-asserts-only=claim.lt | FileCheck %s --check-prefix=FSPLIT
// RUN: not sea-vc %s --program=p --lower --range-fold=on --split-asserts --split-asserts-only=nosuch > %t.none.out 2> %t.none.err
// RUN: FileCheck %s --check-prefix=NONE --input-file=%t.none.err
// RUN: FileCheck %s --check-prefix=NORUN --input-file=%t.none.out
// RUN: not sea-vc %s --program=two --lower --split-asserts --split-asserts-only=chk 2>&1 | FileCheck %s --check-prefix=AMB
// RUN: not sea-vc %s --program=two --lower --split-asserts --split-asserts-only=chk 2>/dev/null | FileCheck %s --check-prefix=NORUN --allow-empty
// RUN: sea-vc %s --program=two --lower --split-asserts "--split-asserts-only=name=chk inlined-at=main.c:11:3" | FileCheck %s --check-prefix=PICK
// RUN: sea-vc %s --program=p --lower --range-fold=on --split-asserts --split-asserts-only=claim.ne --format=jsonl | FileCheck %s --check-prefix=JSON
// RUN: sea-vc %s --program=p --lower --range-fold=on --split-asserts --split-asserts-only=claim.ne > %t.txt
// RUN: sea-vc %s --program=p --lower --range-fold=on --split-asserts --split-asserts-only=claim.ne --format=jsonl > %t.jsonl
// RUN: %python %sea_src_root/utils/jsonl-check.py --text %t.txt --jsonl %t.jsonl \
// RUN:   --require split-asserts.only:part,asserts,unchecked --require split-asserts.under:under
// RUN: not sea-vc %s --program=two --lower --split-asserts --split-asserts-only=chk --format=jsonl | FileCheck %s --check-prefix=JSONAMB
// RUN: rm -rf %t.dir
// RUN: sea-vc %s --program=p --lower --range-fold=on --split-asserts --split-asserts-only=claim.ne --vcgen-only --split-asserts-dir=%t.dir > /dev/null
// RUN: %python -c "import json,sys; m=json.load(open(sys.argv[1])); print('only', m['only']['part'], m['only']['selector'], [p['index'] for p in m['parts']])" %t.dir/manifest.json | FileCheck %s --check-prefix=MAN
// RUN: not sea-vc %s --program=p --lower --split-asserts-only=claim.ne 2>&1 | FileCheck %s --check-prefix=NOSPLIT
// RUN: not sea-vc %s --program=p --lower --split-asserts --split-asserts-only=foo=1 2>&1 | FileCheck %s --check-prefix=SYNTAX

// A failing assert: the part's sat and model, as in the full split.
// SAT: split-asserts.split: folded=1 parts=3 trivial=1 to-solve=2
// SAT-NEXT: split-asserts.only: part=1 asserts=4 unchecked=3
// SAT-NEXT: split-asserts.part: 1 at=main.c:12:3 name=claim.ne assumed=1 result=sat status=0 {{.*}}fail-at=main.c:12:3
// SAT-NEXT: nondet: site=0 callee=x width=8 value=5 part=1{{$}}
// SAT-NOT: split-asserts.part:
// SAT: split-asserts.parts: total=1 unsat=0 sat=1
// SAT: split-asserts.under: earlier-asserts
// SAT: result: sat

// A holding assert: unsat under the two asserts before it.
// UNSAT: split-asserts.only: part=2 asserts=4 unchecked=3
// UNSAT-NOT: split-asserts.part:
// UNSAT: split-asserts.part: 2 at=main.c:13:3 assumed=2 result=unsat status=0 time=
// UNSAT-NOT: split-asserts.part:
// UNSAT: split-asserts.parts: total=1 unsat=1 sat=0
// UNSAT: split-asserts.under: earlier-asserts
// UNSAT: result: unsat

// Folded in its own part, assuming nothing: no solver, nothing assumed.
// FPART: split-asserts.only: part=0 asserts=4 unchecked=3
// FPART-NEXT: split-asserts.part: 0 at=main.c:10:3 name=claim.range assumed=0 result=unsat status=0 folded=part{{$}}
// FPART-NEXT: split-asserts.parts: total=0
// FPART: split-asserts.under: none
// FPART: result: unsat

// Folded before the split: what the folds used is not known, so the
// asserts are assumed.
// FSPLIT: split-asserts.only: part=3 asserts=4 unchecked=3
// FSPLIT-NEXT: split-asserts.part: 3 at=main.c:9:3 name=claim.lt result=unsat status=0 folded=split{{$}}
// FSPLIT: split-asserts.under: earlier-asserts
// FSPLIT: result: unsat

// NONE: --split-asserts-only='nosuch': no assert matches (4 asserts; no part run)
// NONE-NEXT: part=0 at=main.c:10:3 name=claim.range
// NONE-NEXT: part=1 at=main.c:12:3 name=claim.ne
// NONE-NEXT: part=2 at=main.c:13:3
// NONE-NEXT: part=3 at=main.c:9:3 name=claim.lt [vc.split-asserts-only-none]
// NORUN-NOT: split-asserts.part
// NORUN-NOT: result: {{sat|unsat}}

// One name at two call sites: ambiguous, then told apart by inlined-at=.
// AMB: --split-asserts-only='chk': 2 asserts match (no part run); add fields
// AMB-NEXT: part=0 at=h.c:3:5 inlined-at=main.c:10:3 name=chk
// AMB-NEXT: part=1 at=h.c:3:5 inlined-at=main.c:11:3 name=chk [vc.split-asserts-only-ambiguous]
// AMB-NOT: split-asserts.part:
// PICK: split-asserts.only: part=1 asserts=2 unchecked=1
// PICK-NEXT: split-asserts.part: 1 at=h.c:3:5 inlined-at=main.c:11:3 name=chk assumed=1 result=sat
// PICK: result: sat

// JSON: {"kind":"split-asserts.only","part":1,"asserts":4,"unchecked":3,"text"
// JSON: {"kind":"split-asserts.part","part":1,"at":"main.c:12:3","at_name":"claim.ne","assumed":1,"result":"sat"
// JSON: {"kind":"split-asserts.under","under":"earlier-asserts","text"
// JSONAMB: {"kind":"diag","level":"error","tag":"vc.split-asserts-only-ambiguous",{{.*}}"notes":["  part=0 at=h.c:3:5 inlined-at=main.c:10:3 name=chk","  part=1 at=h.c:3:5 inlined-at=main.c:11:3 name=chk"]

// The job directory holds the selected part only.
// MAN: only 1 claim.ne [1]

// NOSPLIT: --split-asserts-only needs --split-asserts {{.*}}[vc.split-asserts-config]
// SYNTAX: --split-asserts-only='foo=1': unknown field 'foo' {{.*}}[vc.split-asserts-only-syntax]
sea.program @p {
  %x = sea.nondet "x" [0] : i8
  %c10 = sea.const 10 : i8
  %c20 = sea.const 20 : i8
  %c5 = sea.const 5 : i8
  %pre = sea.icmp ult, %x, %c10 : i8
  sea.assume %pre
  // settled by the assume before the split
  %a0 = sea.icmp ult, %x, %c10 : i8
  sea.assert %a0 loc("claim.lt"("main.c":9:3))
  // settled by ranges, in its part
  %a1 = sea.icmp ult, %x, %c20 : i8
  sea.assert %a1 loc("claim.range"("main.c":10:3))
  sea.print "x" = "nd.0" : i8
  // fails for x = 5
  %a2 = sea.icmp ne, %x, %c5 : i8
  sea.assert %a2 loc("claim.ne"("main.c":12:3))
  // holds (y + y is even), for the solver to say
  %y = sea.nondet "y" [1] : i8
  %yy = sea.add %y, %y : i8
  %c21 = sea.const 21 : i8
  %a3 = sea.icmp ne, %yy, %c21 : i8
  sea.assert %a3 loc("main.c":13:3)
  sea.halt
}

// one name, inlined at two call sites
sea.program @two {
  %x = sea.nondet "x" [0] : i8
  %c10 = sea.const 10 : i8
  %c11 = sea.const 11 : i8
  %c5 = sea.const 5 : i8
  %pre = sea.icmp ult, %x, %c10 : i8
  sea.assume %pre
  %a1 = sea.icmp ult, %x, %c11 : i8
  sea.assert %a1 loc("chk"(callsite("h.c":3:5 at "main.c":10:3)))
  %a2 = sea.icmp ne, %x, %c5 : i8
  sea.assert %a2 loc("chk"(callsite("h.c":3:5 at "main.c":11:3)))
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
