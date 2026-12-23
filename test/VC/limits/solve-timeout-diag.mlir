// A solve that stops at a limit is warning vc.solve-timeout: the backend, the
// limit, the query's size and the shape of its mul / div / rem (the census
// of --arith-stats), and where to look next. Deterministic: z3's resource
// limit (--z3-param=rlimit), far below what factoring a 122-bit number needs.
// RUN: not sea-vc %s --program=factor --z3-param=rlimit=100000 2>&1 | FileCheck %s --check-prefix=NL
// RUN: not sea-vc %s --program=factor --z3-param=rlimit=100000 --format=jsonl 2>/dev/null | FileCheck %s --check-prefix=JSONL
// RUN: not sea-vc %s --program=merged --z3-param=rlimit=100000 2>&1 | FileCheck %s --check-prefix=ITE
// RUN: not sea-vc %s --program=factor --z3-param=rlimit=100000 --z3-param=smt.bv.solver=2 2>&1 | FileCheck %s --check-prefix=IB
// RUN: not sea-vc %s --program=factor --z3-param=rlimit=100000 --z3-param=:smt.bv.solver=2 2>&1 | FileCheck %s --check-prefix=IB
// z3 int-blasting given in another spelling (upper case): still on.
// RUN: not sea-vc %s --program=factor --z3-param=rlimit=100000 --z3-param=SMT.BV.SOLVER=2 2>&1 | FileCheck %s --check-prefix=IB
// An unknown that is no limit (the sat tactic cannot run a query with arrays
// kept; deterministic): warning vc.unknown, not vc.solve-timeout.
// RUN: not sea-vc %S/../ackermann/uf-wide-sat.mlir --lower --seam --widen-memory=4 --ackermannize=off --ro-arrays=uf --z3-tactic=sat 2>&1 | FileCheck %s --check-prefix=NOLIM
// One warning per timed-out solve: a part of --split-asserts reports it, and
// the job counts it.
// RUN: not sea-vc %s --program=lemmas --lower --recover-asserts --split-asserts --z3-param=rlimit=100000 2>&1 | FileCheck %s --check-prefix=PARTS
// RUN: not sea-vc %s --program=lemmas --lower --recover-asserts --split-asserts --z3-param=rlimit=100000 --format=jsonl 2>/dev/null | FileCheck %s --check-prefix=PARTSJ

// NL: result: unknown
// NL-NEXT: Warning: the solve stopped at its limit: z3, the solver's resource limit (reason: max. resource limit exceeded); result unknown
// NL-NEXT: query: dag-size={{[0-9]+}}; mul/div/rem: ops=1 nonconst=1 ite-sym=0 ite-num=0 numeral=0 widths=128
// NL-NEXT: try: sea-vc --agent=slow
// NL-NEXT: try: --config=nla
// NL-NOT: --agent=split
// NL-NOT: [vc.unknown]

// JSONL: {"kind":"diag","level":"warning","tag":"vc.solve-timeout","message":"the solve stopped at its limit: z3, {{.*}}","notes":["  query: dag-size={{[0-9]+}}; mul/div/rem: ops=1 nonconst=1 {{.*}}","  try: sea-vc --agent=slow {{.*}}","  try: --config=nla {{.*}}"],

// A product by a path-merged value (an ite under bvmul): the split topic.
// ITE: query: dag-size={{[0-9]+}}; mul/div/rem: ops=1 nonconst=0 ite-sym=1 ite-num=0 numeral=0 widths=128
// ITE-NEXT: try: sea-vc --agent=slow
// ITE-NEXT: try: --agent=split
// ITE-NOT: --config=nla

// Int-blasting already on: no pointer to the nla profile.
// The notes come before the kind.
// IB: Warning: the solve stopped at its limit
// IB-NOT: --config=nla
// IB: [vc.solve-timeout]
// IB-NOT: --config=nla

// NOLIM: result: unknown
// NOLIM: [vc.unknown]
// NOLIM-NOT: vc.solve-timeout

// PARTS: split-asserts.part: 0 at=t.c:1:3 assumed=0 result=unknown status=3
// PARTS: split-asserts.part: 1 at=t.c:2:3 assumed=1 result=unsat status=0
// PARTS: split-asserts.part-diags: vc.solve-timeout=1{{$}}
// PARTS: result: unknown
// PARTSJ: {"kind":"split-asserts.part-diags","vc.solve-timeout":1,

sea.program @factor {
  %x = sea.nondet "nx" [0] : i128
  %y = sea.nondet "ny" [1] : i128
  %c1 = sea.const 1 : i128
  %lim = sea.const 4611686018427387904 : i128
  %a = sea.icmp ugt, %x, %c1 : i128
  %b = sea.icmp ugt, %y, %c1 : i128
  %c = sea.icmp ult, %x, %lim : i128
  %d = sea.icmp ult, %y, %lim : i128
  sea.assume %a
  sea.assume %b
  sea.assume %c
  sea.assume %d
  %p = sea.mul %x, %y : i128
  %n = sea.const 5316911983139663422034469018046464031 : i128
  %ok = sea.icmp ne, %p, %n : i128
  sea.assert %ok
  sea.halt
}

// the factor's product with a path-merged operand: y or z, both bounded
sea.program @merged {
  %x = sea.nondet "nx" [0] : i128
  %y = sea.nondet "ny" [1] : i128
  %z = sea.nondet "nz" [2] : i128
  %s = sea.nondet "ns" [3] : i1
  %c1 = sea.const 1 : i128
  %lim = sea.const 4611686018427387904 : i128
  %a = sea.icmp ugt, %x, %c1 : i128
  %b = sea.icmp ugt, %y, %c1 : i128
  %b2 = sea.icmp ugt, %z, %c1 : i128
  %c = sea.icmp ult, %x, %lim : i128
  %d = sea.icmp ult, %y, %lim : i128
  %d2 = sea.icmp ult, %z, %lim : i128
  sea.assume %a
  sea.assume %b
  sea.assume %b2
  sea.assume %c
  sea.assume %d
  sea.assume %d2
  %m = sea.select %s, %y, %z : i128
  %p = sea.mul %x, %m : i128
  %n = sea.const 5316911983139663422034469018046464031 : i128
  %ok = sea.icmp ne, %p, %n : i128
  sea.assert %ok
  sea.halt
}

// two lemmas in SeaHorn's export form: the first is the factor (unknown),
// the second (x != 0) holds
sea.program @lemmas {
  %x = sea.nondet "nx" [0] : i128
  %y = sea.nondet "ny" [1] : i128
  %c1 = sea.const 1 : i128
  %lim = sea.const 4611686018427387904 : i128
  %a = sea.icmp ugt, %x, %c1 : i128
  %b = sea.icmp ugt, %y, %c1 : i128
  %c = sea.icmp ult, %x, %lim : i128
  %d = sea.icmp ult, %y, %lim : i128
  sea.assume %a
  sea.assume %b
  sea.assume %c
  sea.assume %d
  %p = sea.mul %x, %y : i128
  %n = sea.const 5316911983139663422034469018046464031 : i128
  %ok = sea.icmp ne, %p, %n : i128
  sea.cond_br %ok, ^b1, ^err loc("t.c":1:3)
^b1:
  %c0 = sea.const 0 : i128
  %ok2 = sea.icmp ne, %x, %c0 : i128
  %one = sea.const 1 : i1
  %n2 = sea.xor %ok2, %one : i1
  sea.assume %n2 loc("t.c":2:3)
  sea.br ^err loc("t.c":2:3)
^err:
  %f = sea.const 0 : i1
  sea.assert %f
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
