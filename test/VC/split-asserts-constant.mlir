// sea-vc --split-asserts gives a `split-asserts.part` line to every assert
// of the program as given, also one whose condition is constant before
// the split: a literal true, `x == x`, a macro call that returns true
// (inlined first), an unrolled copy whose condition the copy's constants
// settle. The job marks the asserts before the lowering's first fold
// (sccp); each settled one is unsat with folded=split, counted by the
// split line's folded= and the manifest's counters, and selectable.
// RUN: sea-vc %s --program=consts --lower --split-asserts | FileCheck %s --check-prefix=CONSTS
// RUN: sea-vc %s --program=consts --lower --split-asserts | grep -c '^split-asserts.part:' | FileCheck %s --check-prefix=FIVE
// RUN: sea-vc %s --program=consts --lower --split-asserts '--split-asserts-only=name=lit' | FileCheck %s --check-prefix=ONLY
// RUN: rm -rf %t.dir
// RUN: sea-vc %s --program=consts --lower --split-asserts --vcgen-only --split-asserts-dir=%t.dir > /dev/null
// RUN: %python -c "import json,sys; print('counters', json.load(open(sys.argv[1]))['counters'])" %t.dir/manifest.json | FileCheck %s --check-prefix=MAN
// RUN: sea-vc %s --program=loop --lower --unroll=3 --split-asserts | FileCheck %s --check-prefix=LOOP
// RUN: sea-vc %s --program=loop --lower --unroll=3 --split-asserts '--split-asserts-only=name=claim ctx=[2]' | FileCheck %s --check-prefix=LOOPONLY

// CONSTS: split-asserts.split: folded=4 parts=1 trivial=0 to-solve=1
// CONSTS-DAG: name=real assumed=0 result=sat
// CONSTS-DAG: name=macro result=unsat status=0 folded=split{{$}}
// CONSTS-DAG: name=lit result=unsat status=0 folded=split{{$}}
// CONSTS-DAG: name=self result=unsat status=0 folded=split{{$}}
// CONSTS-DAG: name=add0 result=unsat status=0 folded=split{{$}}
// CONSTS: result: sat
// FIVE: {{^5$}}

// ONLY: split-asserts.part: {{[0-9]+}} at={{.*}} name=lit result=unsat status=0 folded=split{{$}}
// ONLY: result: unsat

// MAN: counters {'asserts': 5, 'folded': 4, 'parts': 1, 'trivial': 0}

// The claim's copies at i = 0 and 2 are constant true; the one at i = 1
// fails for v = 7.
// LOOP: split-asserts.split: folded=2 parts=1
// LOOP-DAG: name=claim ctx=[1] assumed=0 result=sat
// LOOP-DAG: name=claim ctx=[0] result=unsat status=0 folded=split{{$}}
// LOOP-DAG: name=claim ctx=[2] result=unsat status=0 folded=split{{$}}
// LOOP: result: sat

// LOOPONLY: name=claim ctx=[2] result=unsat status=0 folded=split{{$}}
// LOOPONLY: result: unsat

// A constant-false assert (x != x) is no settled assert: it stays a part,
// which fails. The assert after it is dead (the fold ends the block after
// a constant-false assert): it holds under the one before, folded=split.
// RUN: sea-vc %s --program=false --lower --split-asserts | FileCheck %s --check-prefix=FALSE
// FALSE-DAG: name=never assumed=0 result=sat
// FALSE-DAG: name=after result=unsat status=0 folded=split{{$}}
// FALSE: result: sat

sea.func @yes(%x: i32) -> i1 {
  %t = sea.const 1 : i1
  sea.return %t : i1
}

sea.program @consts {
  %x = sea.nondet "x" [0] : i32
  %a = sea.call @yes(%x) : (i32) -> i1
  sea.assert %a loc("macro")
  %t = sea.const 1 : i1
  sea.assert %t loc("lit")
  %z = sea.const 0 : i32
  %c = sea.icmp sge, %x, %z : i32
  sea.assert %c loc("real")
  %d = sea.icmp eq, %x, %x : i32
  sea.assert %d loc("self")
  %y = sea.add %x, %z : i32
  %e = sea.icmp eq, %x, %y : i32
  sea.assert %e loc("add0")
  sea.halt
}

sea.program @false {
  %x = sea.nondet "x" [0] : i32
  %d = sea.icmp ne, %x, %x : i32
  sea.assert %d loc("never")
  %z = sea.const 0 : i32
  %c = sea.icmp sge, %x, %z : i32
  sea.assert %c loc("after")
  sea.halt
}

sea.program @loop {
  %z = sea.const 0 : i8
  %one = sea.const 1 : i8
  %three = sea.const 3 : i8
  %seven = sea.const 7 : i8
  sea.br ^h(%z : i8)
^h(%i: i8):
  %c = sea.icmp ult, %i, %three : i8
  sea.cond_br %c, ^b, ^x
^b:
  %v = sea.nondet "v" [1] : i8
  %is1 = sea.icmp eq, %i, %one : i8
  %is7 = sea.icmp eq, %v, %seven : i8
  %bad = sea.and %is1, %is7 : i1
  %t = sea.const true
  %ok = sea.xor %bad, %t : i1
  sea.assert %ok loc("claim")
  %j = sea.add %i, %one : i8
  sea.br ^h(%j : i8)
^x:
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
