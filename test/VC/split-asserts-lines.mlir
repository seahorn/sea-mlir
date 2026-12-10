// sea-vc --split-asserts gives every assert a `split-asserts.part` line:
// - a named assert (a NameLoc, loc("<name>"(<pos>))) carries its name,
//   ` name=` after its position (jsonl `at_name`, also in the manifest);
// - an assert settled without a solver is unsat with folded=: `part`
//   (its part's own optimize folded it, the split line's trivial=; here
//   --range-fold, which runs on the parts only), `split` (the optimize
//   stage before the split removed it, the split line's folded=; numbered
//   after the parts, no assumed=), no time;
// - a sat part's model follows its line: the part's nondet and print
//   records, each with ` part=<i>` (jsonl `part`).
// RUN: sea-vc %s --lower --range-fold=on --split-asserts | FileCheck %s
// RUN: sea-vc %s --lower --range-fold=on --split-asserts --format=jsonl | FileCheck %s --check-prefix=JSON
// RUN: sea-vc %s --lower --range-fold=on --split-asserts > %t.txt
// RUN: sea-vc %s --lower --range-fold=on --split-asserts --format=jsonl > %t.jsonl
// RUN: %python %sea_src_root/utils/jsonl-check.py --text %t.txt --jsonl %t.jsonl \
// RUN:   --require split-asserts.part:at_name,folded=part --require split-asserts.part:folded=split \
// RUN:   --require nondet:part --require print:part
// RUN: rm -rf %t.dir
// RUN: sea-vc %s --lower --range-fold=on --split-asserts --vcgen-only --split-asserts-dir=%t.dir > /dev/null
// RUN: %python -c "import json,sys; [print('part', p['index'], p['at'], p.get('at_name')) for p in json.load(open(sys.argv[1]))['parts']]" %t.dir/manifest.json | FileCheck %s --check-prefix=MAN

// CHECK: split-asserts.split: folded=1 parts=3 trivial=1 to-solve=2
// CHECK-NEXT: split-asserts.part: 0 at=main.c:10:3 name=claim.range assumed=0 result=unsat status=0 folded=part{{$}}
// CHECK-NEXT: split-asserts.part: 1 at=main.c:12:3 name=claim.ne assumed=1 result=sat status=0 time={{.*}} fail-at=main.c:12:3
// CHECK-NEXT: nondet: site=0 callee=x width=8 value=5 part=1{{$}}
// CHECK-NEXT: print: x = 5 {{.*}} part=1{{$}}
// CHECK-NEXT: split-asserts.part: 2 at=main.c:13:3 assumed=2 result=unsat status=0 time=
// CHECK-NEXT: split-asserts.part: 3 at=main.c:9:3 name=claim.lt result=unsat status=0 folded=split{{$}}
// CHECK-NEXT: split-asserts.parts: total=2 unsat=1 sat=1
// CHECK: result: sat

// JSON: {"kind":"split-asserts.part","part":0,"at":"main.c:10:3","at_name":"claim.range","assumed":0,"result":"unsat","status":0,"folded":"part","text"
// JSON: {"kind":"split-asserts.part","part":1,"at":"main.c:12:3","at_name":"claim.ne","assumed":1,"result":"sat"
// JSON: {"kind":"nondet","site":0,"callee":"x","width":8,"value":5,"part":1,"text"
// JSON: {"kind":"print",{{.*}}"part":1,"text"
// JSON: {"kind":"split-asserts.part","part":3,"at":"main.c:9:3","at_name":"claim.lt","result":"unsat","status":0,"folded":"split","text"

// MAN: part 1 main.c:12:3 claim.ne
// MAN: part 2 main.c:13:3 None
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

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
