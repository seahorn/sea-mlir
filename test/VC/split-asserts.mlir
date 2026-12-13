// RUN: sea-vc %s --program=chain --lower | FileCheck %s --check-prefix=ONE
// RUN: sea-vc %s --program=chain --lower --recover-asserts | FileCheck %s --check-prefix=REC
// RUN: sea-vc %s --program=chain --lower --recover-asserts --split-asserts --split-asserts-log | FileCheck %s --check-prefix=CHAIN
// RUN: sea-vc %s --program=chain --lower --recover-asserts --split-asserts --format=jsonl | FileCheck %s --check-prefix=JSON
// RUN: rm -rf %t.dir
// RUN: sea-vc %s --program=chain --lower --recover-asserts --split-asserts --vcgen-only --split-asserts-dir=%t.dir | FileCheck %s --check-prefix=PREP
// RUN: %python -c "import json,sys; m=json.load(open(sys.argv[1])); p=m['parts'][2]; print(m['format'], sorted(m['counters'].items()), 'discharge' in m, 'check_id' in p, p['at'], p['assumed'], p['assumed_at'])" %t.dir/manifest.json | FileCheck %s --check-prefix=MAN
// RUN: sea-vc %s --program=bad --lower | FileCheck %s --check-prefix=BADONE
// RUN: sea-vc %s --program=bad --lower --recover-asserts --split-asserts | FileCheck %s --check-prefix=BAD
// RUN: not sea-vc %s --lower --recover-asserts --vcgen-only 2>/dev/null | FileCheck %s --check-prefix=NAMES
// RUN: sea-vc %s --program=trivial --lower --split-asserts | FileCheck %s --check-prefix=TRIV
// RUN: sea-vc %s --program=blocked --lower | FileCheck %s --check-prefix=BLOCKED
// RUN: sea-vc %s --program=blocked --lower --split-asserts | FileCheck %s --check-prefixes=BLOCKED,BLOCKEDSPLIT
// RUN: sea-vc %s --program=blocked --lower --split-asserts --format=jsonl | FileCheck %s --check-prefix=BLOCKEDJ
// RUN: sea-vc %s --program=noassert --lower | FileCheck %s --check-prefix=NOASSERT
// RUN: sea-vc %s --program=noassert --lower --split-asserts | FileCheck %s --check-prefix=NOASSERT
// RUN: sea-vc %s --program=lemma --lower --recover-asserts --split-asserts | FileCheck %s --check-prefix=LEMMA
// RUN: sea-vc %s --program=chain --lower --recover-asserts --recover-asserts-markers | FileCheck %s --check-prefix=MARK

// A lemma chain as SeaHorn exports it (one error block): under x < 10,
// lemma 0 bounds y = x*x, lemma 1 bounds y + 27 (signed), lemma 2 bounds it
// again (its pass side cut: an assume site). --recover-asserts gives one
// assert per lemma at its location; --split-asserts checks lemma k with
// lemmas 0..k-1 assumed, one part each, and agrees with the one query.
// ONE: result: unsat
// REC: vc.recover-asserts: edge=2 assume=1 residual=0 conjuncts=0 trivial=0 markers=0 matched=0
// REC: result: unsat
// CHAIN: vc.recover-asserts: edge=2 assume=1
// CHAIN: split-asserts.split: folded=0 parts=3 trivial=0 to-solve=3
// CHAIN: split-asserts.part: 0 at=c.c:1:3 assumed=0 result=unsat status=0
// CHAIN: split-asserts.assumed: 0 none
// CHAIN: split-asserts.part: 1 at=c.c:2:3 assumed=1 result=unsat status=0
// CHAIN: split-asserts.assumed: 1 c.c:1:3 part=0{{$}}
// CHAIN: split-asserts.part: 2 at=c.c:3:3 assumed=2 result=unsat status=0
// CHAIN: split-asserts.assumed: 2 c.c:1:3 part=0 c.c:2:3 part=1{{$}}
// CHAIN: split-asserts.parts: total=3 unsat=3 sat=0 unknown=0 other=0 skipped=0
// CHAIN: result: unsat
// JSON: {"kind":"split-asserts.part","part":2,"at":"c.c:3:3","assumed":2,"result":"unsat","status":0,
// JSON: {"kind":"result","value":"unsat"
// The manifest states what the split did: no discharge, no check ids, the
// asserts each part assumes.
// PREP: split-asserts.manifest: {{.*}}manifest.json parts=3
// PREP: result: none
// MAN: sea-vc-split-asserts [('asserts', 3), ('folded', 0), ('parts', 3), ('trivial', 0)] False False c.c:3:3 2 ['c.c:1:3', 'c.c:2:3']
// MARK: vc.recover-asserts: edge=2 assume=1 residual=0 conjuncts=0 trivial=0 markers=0 matched=0
// MARK: result: unsat
sea.program @chain {
  %x = sea.nondet "x" [0] : i8
  %c10 = sea.const 10 : i8
  %pre = sea.icmp ult, %x, %c10 : i8
  sea.assume %pre
  %y = sea.mul %x, %x : i8
  %c100 = sea.const 100 : i8
  %l0 = sea.icmp ult, %y, %c100 : i8
  sea.cond_br %l0, ^b1, ^err loc("c.c":1:3)
^b1:
  %c27 = sea.const 27 : i8
  %z = sea.add %y, %c27 : i8
  %c127 = sea.const 127 : i8
  %l1 = sea.icmp slt, %z, %c127 : i8
  sea.cond_br %l1, ^b2, ^err loc("c.c":2:3)
^b2:
  %c0 = sea.const 0 : i8
  %l2 = sea.icmp sge, %z, %c0 : i8
  %one = sea.const 1 : i1
  %n2 = sea.xor %l2, %one : i1
  sea.assume %n2 loc("c.c":3:3)
  sea.br ^err loc("c.c":3:3)
^err:
  %f = sea.const 0 : i1
  sea.assert %f
  sea.halt
}

// Lemma 1 is wrong (y + 27 reaches 108): the one query is sat, and so is
// part 1, at the lemma's location; parts 0 and 2 hold (2 assumes 1).
// BADONE: result: sat
// BAD: split-asserts.part: 0 at=d.c:1:3 assumed=0 result=unsat status=0
// BAD: split-asserts.part: 1 at=d.c:2:3 assumed=1 result=sat status=0
// BAD-SAME: fail-at=d.c:2:3
// BAD: split-asserts.part: 2 at=d.c:3:3 assumed=2 result=unsat status=0
// BAD: split-asserts.parts: total=3 unsat=2 sat=1
// BAD: result: sat
sea.program @bad {
  %x = sea.nondet "x" [0] : i8
  %c10 = sea.const 10 : i8
  %pre = sea.icmp ult, %x, %c10 : i8
  sea.assume %pre
  %y = sea.mul %x, %x : i8
  %c100 = sea.const 100 : i8
  %l0 = sea.icmp ult, %y, %c100 : i8
  sea.cond_br %l0, ^b1, ^err loc("d.c":1:3)
^b1:
  %c27 = sea.const 27 : i8
  %z = sea.add %y, %c27 : i8
  %l1 = sea.icmp slt, %z, %c100 : i8
  sea.cond_br %l1, ^b2, ^err loc("d.c":2:3)
^b2:
  %c0 = sea.const 0 : i8
  %l2 = sea.icmp sge, %z, %c0 : i8
  %one = sea.const 1 : i1
  %n2 = sea.xor %l2, %one : i1
  sea.assume %n2 loc("d.c":3:3)
  sea.br ^err loc("d.c":3:3)
^err:
  %f = sea.const 0 : i1
  sea.assert %f
  sea.halt
}

// The chain is what decides: lemma 1 (y = x*x < 100) holds only under
// lemma 0 (x < 10); alone it fails (x = 11). Part 0 is sat (lemma 0 has no
// precondition), part 1 assumes it and is unsat; the program is sat.
// LEMMA: split-asserts.part: 0 at=e.c:1:3 assumed=0 result=sat status=0
// LEMMA: split-asserts.part: 1 at=e.c:2:3 assumed=1 result=unsat status=0
// LEMMA: result: sat
sea.program @lemma {
  %x = sea.nondet "x" [0] : i8
  %c10 = sea.const 10 : i8
  %l0 = sea.icmp ult, %x, %c10 : i8
  sea.cond_br %l0, ^b1, ^err loc("e.c":1:3)
^b1:
  %y = sea.mul %x, %x : i8
  %c100 = sea.const 100 : i8
  %l1 = sea.icmp ult, %y, %c100 : i8
  sea.cond_br %l1, ^ok, ^err loc("e.c":2:3)
^ok:
  %w = sea.nondet "w" [3] : i1
  sea.assume %w
  sea.unreachable
^err:
  %f = sea.const 0 : i1
  sea.assert %f
  sea.halt
}

// Several programs recovered (each line names its program), then the run
// stops: several programs need --program.
// NAMES: vc.recover-asserts: edge=2 {{.*}} program=chain
// NAMES: vc.recover-asserts: edge=2 {{.*}} program=bad

// Every assert folds before the split: no part, and the lines the one query
// prints for a goal decided before the solver.
// TRIV: split-asserts.split: folded=1 parts=0
// TRIV-NEXT: vc.goal-constant: true cause=folded
// TRIV: result: unsat
sea.program @trivial {
  %x = sea.nondet "x" [0] : i8
  %c = sea.const 10 : i8
  %a = sea.icmp ult, %x, %c : i8
  sea.assume %a
  %b = sea.icmp ult, %x, %c : i8
  sea.assert %b
  sea.halt
}

// No path reaches the halt: the one query and the split print the same
// lines (no guarantee is left: cause no-assert).
// BLOCKEDSPLIT: split-asserts.split: folded=1 parts=0
// BLOCKED: vc.statically-safe: no reachable sea.halt (every path is blocked; the assertion cannot fail)
// BLOCKED: vc.goal-constant: true cause=no-assert
// BLOCKED: result: unsat
// BLOCKEDJ: {"kind":"stat","key":"vc.statically-safe","value":"no reachable sea.halt (every path is blocked; the assertion cannot fail)",
sea.program @blocked {
  %x = sea.nondet "x" [0] : i8
  %f = sea.const 0 : i1
  sea.assume %f
  %c = sea.const 10 : i8
  %a = sea.icmp ult, %x, %c : i8
  sea.assert %a
  sea.halt
}

// No assert, the halt reachable: the one query merges `assert true`
// (cause folded), and so does the split's line.
// NOASSERT-NOT: vc.statically-safe
// NOASSERT: vc.goal-constant: true cause=folded
// NOASSERT: result: unsat
sea.program @noassert {
  %x = sea.nondet "x" [0] : i8
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
