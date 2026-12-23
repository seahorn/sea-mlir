// sea-vc --z3-aig-max-memory sets z3's tactic.qfbv.aig.max_memory: the QF_BV
// tactic runs simplify, solve-eqs and aig after bit-blasting only while the
// process has allocated less than that many MB. A limit of 1 MB is below
// any process: the aig step is skipped (no `(aig` line in z3's verbose
// log) and the warning fires; a large limit keeps the step and does not
// warn. z3's peak allocation is a stat line; its value is not checked.
// RUN: sea-vc --program=main %s --lower --z3-aig-max-memory=1 --z3-param=verbose=10 > %t.low.out 2> %t.low.err
// RUN: FileCheck %s --check-prefix=LOW-OUT < %t.low.out
// RUN: FileCheck %s --check-prefix=LOW-ERR < %t.low.err
// RUN: sea-vc --program=main %s --lower --z3-aig-max-memory=1000000 --z3-param=verbose=10 > %t.high.out 2> %t.high.err
// RUN: FileCheck %s --check-prefix=HIGH-OUT < %t.high.out
// RUN: FileCheck %s --check-prefix=HIGH-ERR < %t.high.err
// Without the option: z3's default limit.
// RUN: sea-vc --program=main %s --lower 2>/dev/null | FileCheck %s --check-prefix=DEF
// The option and --z3-param of the same parameter: refused.
// RUN: not sea-vc --program=main %s --lower --z3-aig-max-memory=1 --z3-param=tactic.qfbv.aig.max_memory=5 2>&1 | FileCheck %s --check-prefix=BOTH
// RUN: not sea-vc --program=main %s --lower --z3-aig-max-memory=1 --z3-param=TACTIC.qfbv.aig.max-memory=5 2>&1 | FileCheck %s --check-prefix=BOTH
// z3 takes `-` for `_`, any case and a leading `:` in a name.
// RUN: not sea-vc --program=main %s --lower --z3-aig-max-memory=1 --z3-param=:tactic.qfbv.aig.max_memory=5 2>&1 | FileCheck %s --check-prefix=BOTH
// RUN: sea-vc --program=main %s --lower --z3-param=:TACTIC.qfbv.aig.max-memory=5 2>/dev/null | FileCheck %s --check-prefix=NAMED
// NAMED: smt.z3-max-memory-mb: {{[0-9]+}} aig-max-memory=5{{$}}
// A check of the SAT engine without conflicts (z3 lists no `sat
// conflicts` then) warns too.
// RUN: sea-vc --program=noconflict %s --lower --z3-aig-max-memory=1 --z3-param=verbose=10 > %t.nc.out 2> %t.nc.err
// RUN: FileCheck %s --check-prefix=NC-OUT < %t.nc.out
// RUN: FileCheck %s --check-prefix=NC-ERR < %t.nc.err
// jsonl: the stat record.
// RUN: sea-vc --program=main %s --lower --z3-aig-max-memory=1 > %t.txt 2>/dev/null
// RUN: sea-vc --program=main %s --lower --z3-aig-max-memory=1 --format=jsonl > %t.jsonl 2>/dev/null
// RUN: %python %sea_src_root/utils/jsonl-check.py --text %t.txt --jsonl %t.jsonl --require stat:aig-max-memory
// RUN: FileCheck %s --check-prefix=JSONL < %t.jsonl

// LOW-OUT: smt.z3-max-memory-mb: {{[0-9]+}} aig-max-memory=1{{$}}
// LOW-OUT: result: unsat
// LOW-ERR: (bit-blast
// LOW-ERR-NOT: {{^}}(aig
// LOW-ERR: [smt.aig-limit-exceeded]
// HIGH-OUT: smt.z3-max-memory-mb: {{[0-9]+}} aig-max-memory=1000000{{$}}
// HIGH-OUT: result: unsat
// HIGH-ERR-NOT: smt.aig-limit-exceeded
// HIGH-ERR: (bit-blast
// HIGH-ERR-NEXT: (simplifier
// HIGH-ERR-NEXT: (solve-eqs
// HIGH-ERR-NEXT: {{^}}(aig
// HIGH-ERR-NOT: smt.aig-limit-exceeded
// DEF: smt.z3-max-memory-mb: {{[0-9]+}} aig-max-memory=300{{$}}
// BOTH: --z3-aig-max-memory and --z3-param=tactic.qfbv.aig.max_memory set one parameter: give one [smt.z3-param]
// NC-OUT: result: sat
// NC-ERR: (bit-blast
// NC-ERR-NOT: {{^}}(aig
// NC-ERR: [smt.aig-limit-exceeded]
// JSONL: {"kind":"stat","key":"smt.z3-max-memory-mb","value":{{[0-9]+}},"aig-max-memory":1,

// A bit-vector fact z3 proves by bit-blasting and its SAT engine
sea.program @main {
  %x = sea.nondet "nondet_i8" [0] : i8
  %z = sea.const 0 : i8
  %m = sea.const -128 : i8
  %a = sea.abs %x : i8
  %n = sea.sub %z, %x : i8
  %e0 = sea.icmp eq, %a, %x : i8
  %e1 = sea.icmp eq, %a, %n : i8
  %c0 = sea.or %e0, %e1 : i1
  %c1 = sea.icmp ule, %a, %m : i8
  %neg = sea.icmp slt, %a, %z : i8
  %xm = sea.icmp eq, %x, %m : i8
  %c2 = sea.icmp eq, %neg, %xm : i1
  %a01 = sea.and %c0, %c1 : i1
  %all = sea.and %a01, %c2 : i1
  sea.assert %all
  sea.halt
}

// sat at once: the SAT engine runs with no conflict
sea.program @noconflict {
  %x = sea.nondet "nondet_i8" [0] : i8
  %y = sea.nondet "nondet_i8" [1] : i8
  %p = sea.udiv %x, %y : i8
  %c = sea.icmp ule, %p, %y : i8
  sea.assert %c
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
