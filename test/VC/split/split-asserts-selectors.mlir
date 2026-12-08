// --split with --split-asserts (docs/design/Split.md, "Finding targets").
//
// Each part numbers its values and blocks itself, so a value or block name
// is refused before anything is lowered (vc.split-job-name).
// RUN: not sea-vc %s --program=p --lower --split-asserts --split=%%v4 > %t.name.out 2> %t.name.err
// RUN: FileCheck %s --check-prefix=NAME --input-file=%t.name.err
// RUN: FileCheck %s --check-prefix=NOPART --input-file=%t.name.out
// RUN: not sea-vc %s --program=p --lower --split-asserts --split=^left 2>&1 | FileCheck %s --check-prefix=BLOCK
// RUN: not sea-vc %s --program=p --lower --split-asserts --split-leaves=%%v0 2>&1 | FileCheck %s --check-prefix=LNAME
// NAME: split selector '%v4': under --split-asserts each part numbers its values and blocks itself, so a name may select different values in two parts; select by @<file>:<line>[:<col>] or nd.<site>{{.*}}[vc.split-job-name]
// BLOCK: split selector '^left': under --split-asserts {{.*}}[vc.split-job-name]
// LNAME: split selector '%v0': under --split-asserts {{.*}}[vc.split-job-name]
// NOPART-NOT: split-asserts.split:
// NOPART-NOT: split-asserts.part:
// NOPART-NOT: result:
//
// The job resolves the other selectors on every part before it writes or
// runs one: one that finds nothing or is ambiguous is the run's
// vc.split-target error, with the one query's whole message, the part
// named. No part runs. An ambiguous @file:line, its matches listed:
// RUN: not sea-vc %s --program=p --lower --split-asserts --split=@t.c:5 > %t.amb.out 2> %t.amb.err
// RUN: FileCheck %s --check-prefix=AMB --input-file=%t.amb.err
// RUN: FileCheck %s --check-prefix=NOPART --input-file=%t.amb.out
// The job refuses names, so the message suggests none (nor
// --print-lowered, which the job refuses too).
// AMB: --split-asserts part 0 (at=t.c:10:3, no part run): split selector '@t.c:5' is ambiguous (3 matches; pick one by @<file>:<line>:<col>; matches that share a column are not selectable under a split job: run the part with a name):{{$}}
// AMB-NEXT: {{%[0-9]+}} sea.icmp i1 col=10 in=^bb0 users=sea.and{{$}}
// AMB-NEXT: {{%[0-9]+}} sea.icmp i1 col=10 in=^bb0 users=sea.and{{$}}
// AMB-NEXT: {{%[0-9]+}} sea.and i1 col=3 in=^bb0 users=sea.cond_br
// AMB-NEXT: under --split-asserts, select by @<file>:<line>[:<col>] or nd.<site>: value and block names are numbered per part [vc.split-target]
// Matches that share the column given:
// RUN: not sea-vc %s --program=p --lower --split-asserts --split=@t.c:5:10 2>&1 | FileCheck %s --check-prefix=AMBCOL
// AMBCOL: split selector '@t.c:5:10' is ambiguous (2 matches; they share the column: not selectable under a split job; run the part with a name):{{$}}
// A line without a value of the kind: the nearest lines.
// RUN: not sea-vc %s --program=p --lower --split-asserts --split=@t.c:99 2>&1 | FileCheck %s --check-prefix=LINE
// LINE: split selector '@t.c:99' finds no i1 value or block
// LINE-NEXT: nearest lines with i1 values (line:count): 5:3 8:1
// A site the program does not have (--split-leaves).
// RUN: not sea-vc %s --program=p --lower --split-asserts --split-leaves=nd.9 2>&1 | FileCheck %s --check-prefix=SITE
// SITE: --split-asserts part 0 (at=t.c:10:3, no part run): split selector 'nd.9' finds no address or integer (iN, N > 1) value
// The status is the one query's, 1 (a guard: also 1 when each part failed
// on its own).
// RUN: %python -c "import subprocess, sys; sys.exit(subprocess.call(sys.argv[1:], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) != 1)" %sea_vc %s --program=p --lower --split-asserts --split=@t.c:5
//
// A selector that resolves: the part splits on it and answers (a guard:
// passes on the base too).
// RUN: sea-vc %s --program=p --lower --split-asserts --split=@t.c:5:3 | FileCheck %s --check-prefix=VALID
// VALID: split-asserts.part: 0 at=t.c:10:3 assumed=0 result=sat status=0
// VALID: result: sat
//
// Guards of the copy the job resolves on: the steps a part runs before it
// resolves. --sink-assumes makes the conjunction of the assumes, a
// sea.and at the second assume's position (s.c:4:1), which only the
// sunk program has.
// RUN: not sea-vc %s --program=s --lower --split-asserts --split=@s.c:4:1 2>&1 | FileCheck %s --check-prefix=UNSUNK
// RUN: sea-vc %s --program=s --lower --split-asserts --sink-assumes --split=@s.c:4:1 | FileCheck %s --check-prefix=ANSWER
// UNSUNK: split selector '@s.c:4:1' finds no i1 value or block
// ANSWER: split-asserts.part: 0 at=s.c:7:1 assumed=0 result=unsat status=0
// ANSWER: result: unsat
// --print-refs=weak turns a print's operand into a name: the job's
// listing of an ambiguous selector shows the print as a user only
// without it.
// RUN: not sea-vc %s --program=w --lower --split-asserts --split=@w.c:2 2>&1 | FileCheck %s --check-prefix=ASIS
// RUN: not sea-vc %s --program=w --lower --split-asserts --print-refs=weak --split=@w.c:2 2>&1 | FileCheck %s --check-prefix=WEAK
// ASIS: --split-asserts part 0 (at=w.c:5:1, no part run): split selector '@w.c:2' is ambiguous
// ASIS-NEXT: {{%[0-9]+}} sea.icmp i1 col=3 in=^bb0 users={{.*}}sea.print
// WEAK: --split-asserts part 0 (at=w.c:5:1, no part run): split selector '@w.c:2' is ambiguous (2 matches; they share the column: not selectable under a split job; run the part with a name):{{$}}
// ASIS-NEXT: {{%[0-9]+}} sea.icmp i1 col=3 in=^bb0 users=sea.and{{$}}
// WEAK-NEXT: {{%[a-z0-9.]+}} sea.icmp i1 col=3 in=^bb0 users=sea.and{{$}}
// WEAK-NEXT: {{%[a-z0-9.]+}} sea.icmp i1 col=3 in=^bb0 users=sea.and{{$}}

sea.program @p {
  %v0 = sea.nondet "x" [1] : i8 loc("t.c":4:7)
  %v1 = sea.const 7 : i8
  %v2 = sea.icmp ult, %v0, %v1 : i8 loc("t.c":5:10)
  %v3 = sea.icmp ne, %v0, %v1 : i8 loc("t.c":5:10)
  %v4 = sea.and %v2, %v3 : i1 loc("t.c":5:3)
  %t = sea.const 1 : i1
  %v5 = sea.and %v4, %t : i1 loc("t.c":6:3)
  sea.cond_br %v4, ^left, ^right loc("t.c":7:3)
^left:
  %v6 = sea.icmp eq, %v0, %v1 : i8 loc("t.c":8:3)
  sea.br ^join(%v6 : i1) loc("t.c":8:9)
^right:
  sea.br ^join(%v5 : i1) loc("t.c":9:3)
^join(%v7 : i1):
  sea.assert %v7 loc("t.c":10:3)
  sea.halt
}

sea.program @s {
  %a = sea.nondet "a" [1] : i8 loc("s.c":1:1)
  %b = sea.nondet "b" [2] : i8 loc("s.c":2:1)
  %c9 = sea.const 9 : i8
  %c1 = sea.icmp ult, %a, %c9 : i8 loc("s.c":3:5)
  sea.assume %c1 loc("s.c":3:1)
  %c2 = sea.icmp ult, %b, %c9 : i8 loc("s.c":4:5)
  sea.assume %c2 loc("s.c":4:1)
  %s = sea.add %a, %b : i8 loc("s.c":5:5)
  %c20 = sea.const 20 : i8
  %ok = sea.icmp ult, %s, %c20 : i8 loc("s.c":5:3)
  sea.print "ok" %ok : i1 loc("s.c":6:1)
  sea.assert %ok loc("s.c":7:1)
  sea.halt
}

sea.program @w {
  %a = sea.nondet "a" [1] : i8 loc("w.c":1:1)
  %c9 = sea.const 9 : i8
  %x = sea.icmp ult, %a, %c9 : i8 loc("w.c":2:3)
  %y = sea.icmp ne, %a, %c9 : i8 loc("w.c":2:3)
  sea.print "x" %x : i1 loc("w.c":3:1)
  %z = sea.and %x, %y : i1 loc("w.c":4:1)
  sea.assert %z loc("w.c":5:1)
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
