// sea-vc --fp-math=uf (docs/design/UninterpretedFunctions.md): sea.fp.exp
// is an uninterpreted function of its argument bits, lowered eagerly
// whatever --ackermannize says and for every solver (vc.ackermann-uf).
//
// congr: x reached two ways (x = y assumed); exp(x) = exp(y) needs the
// functional-consistency pair, unsat with every solver, every encoding,
// --ackermannize=off and a --z3-logic without UF or FP.
// RUN: sea-vc --fp-math=uf --program=congr %s | FileCheck %s --check-prefixes=UNSAT,PAIR
// RUN: sea-vc --fp-math=uf --program=congr --seam %s | FileCheck %s --check-prefixes=UNSAT,PAIR
// RUN: sea-vc --fp-math=uf --program=congr --simplify %s | FileCheck %s --check-prefixes=UNSAT,PAIR
// RUN: sea-vc --fp-math=uf --program=congr --lower %s | FileCheck %s --check-prefixes=UNSAT,PAIR
// RUN: sea-vc --fp-math=uf --program=congr --ackermannize=off %s | FileCheck %s --check-prefixes=UNSAT,PAIR
// RUN: sea-vc --fp-math=uf --program=congr --z3-logic=QF_BV %s | FileCheck %s --check-prefixes=UNSAT,PAIR
// RUN: %if yices %{ sea-vc --fp-math=uf --program=congr --solver=yices %s | FileCheck %s --check-prefixes=UNSAT,PAIR %}
// RUN: %if bitwuzla %{ sea-vc --fp-math=uf --program=congr --solver=bitwuzla %s | FileCheck %s --check-prefixes=UNSAT,PAIR %}
// PAIR: vc.ackermann-uf: fn.sea.fp.exp.f32 apps=2 pairs=1 {{.*}}constraints=1
//
// No application reaches a solver: the query has the fresh constants and
// the named arguments, no function.
// RUN: sea-vc --fp-math=uf --program=congr --smt2 %s 2>/dev/null | FileCheck %s --check-prefix=SMT2
// SMT2-NOT: declare-fun fn.
// SMT2: (declare-fun ack.fn.sea.fp.exp.f32.0 () (_ BitVec 32))
// SMT2: (declare-fun ack.fn.sea.fp.exp.f32.0.arg () (_ BitVec 32))
// SMT2-NOT: fn.sea.fp.exp.f32 (
//
// shared: x and (x + 1) - 1 have one linear form: one application, no pair
// RUN: sea-vc --fp-math=uf --program=shared %s | FileCheck %s --check-prefixes=UNSAT,SHARED
// SHARED: vc.ackermann-uf: fn.sea.fp.exp.f32 apps=1 pairs=0 {{.*}}constraints=0
//
// differ: an application is never taken for a constant: exp(x) = exp(y)
// on two free arguments is not proved, under every rule set
// RUN: sea-vc --fp-math=uf --program=differ %s | FileCheck %s --check-prefix=DIFFER
// RUN: sea-vc --fp-math=uf --program=differ --simplify %s | FileCheck %s --check-prefix=DIFFER
// RUN: sea-vc --fp-math=uf --program=differ --seam %s | FileCheck %s --check-prefix=DIFFER
// RUN: sea-vc --fp-math=uf --program=differ --lower %s | FileCheck %s --check-prefix=DIFFER
// DIFFER: vc.ackermann-uf: fn.sea.fp.exp.f32 apps=2 pairs=1 {{.*}}constraints=1
// DIFFER: solver-answer: sat
//
// confirmed: x = 5, exp(x) < 2 fails for the real exp too (run B): a
// counterexample of the program, status 0
// RUN: sea-vc --fp-math=uf --program=confirmed %s | FileCheck %s --check-prefix=CONF
// RUN: %if yices %{ sea-vc --fp-math=uf --program=confirmed --solver=yices %s | FileCheck %s --check-prefix=CONF %}
// RUN: %if bitwuzla %{ sea-vc --fp-math=uf --program=confirmed --solver=bitwuzla %s | FileCheck %s --check-prefix=CONF %}
// CONF: vc.uf-model: defaulted=0 inconsistent=0
// CONF: replay: assert-failed
// CONF: validate: {{.*}}mismatches=0
// CONF: uf-cex: confirmed path=same
// CONF: result: sat
//
// unconfirmed: exp(x) >= 0 (or NaN) holds for the real exp; the model's
// table breaks it (run A fails the assert, validated), run B does not:
// status 10, the table value that differs from the real one
// RUN: bash -c 'sea-vc --fp-math=uf --program=unconfirmed %s > %t.unc; test $? -eq 10'
// RUN: FileCheck %s --check-prefix=UNC < %t.unc
// RUN: bash -c 'sea-vc --fp-math=uf --program=unconfirmed %s 2>&1 >/dev/null | FileCheck %s --check-prefix=UNCW'
// RUN: %if bitwuzla %{ bash -c 'sea-vc --fp-math=uf --program=unconfirmed --solver=bitwuzla %s > %t.uncb; test $? -eq 10' %}
// RUN: %if bitwuzla %{ FileCheck %s --check-prefix=UNC < %t.uncb %}
// UNC: replay: assert-failed
// UNC: validate: {{.*}}mismatches=0
// UNC: uf.value: exp([[X:[0-9]+]]) = {{[0-9]+}} real={{[0-9]+}} type=f32 floats=exp({{[^)]+}})={{[^ ]+}} real_floats={{[^ ]+}}
// UNC: uf-cex: unconfirmed diffs=1 status=halted
// UNCW: [uf.cex-unconfirmed]
// UNC: result: unknown
// RUN: not sea-vc --fp-math=uf --program=unconfirmed --format=jsonl %s > %t.unc.jsonl
// RUN: %python %sea_src_root/utils/jsonl-check.py --text %t.unc --jsonl %t.unc.jsonl
// RUN: FileCheck %s --check-prefix=UNCJ < %t.unc.jsonl
// UNCJ: "kind":"uf-value"{{.*}}"fn":"exp"{{.*}}"floats":"exp({{[^"]+}})={{[^"]+}}","real_floats":"
// UNCJ: "kind":"uf-cex"{{.*}}"value":"unconfirmed"
//
// fparg: the argument an FP term (sea.fp.add): the model's table reads its
// value back (with completion a numeral, no FP subterm; Bitwuzla: the
// argument's constant keeps its bits' constraint in the check), so the
// table is consistent and the replay validates
// RUN: bash -c 'sea-vc --fp-math=uf --program=fparg %s > %t.fparg; test $? -eq 10'
// RUN: FileCheck %s --check-prefix=FPARG < %t.fparg
// RUN: %if bitwuzla %{ bash -c 'sea-vc --fp-math=uf --program=fparg --solver=bitwuzla %s > %t.fpargb; test $? -eq 10' %}
// RUN: %if bitwuzla %{ FileCheck %s --check-prefix=FPARG < %t.fpargb %}
// FPARG: vc.uf-model: defaulted=0 inconsistent=0
// FPARG: validate: {{.*}}mismatches=0 dontcare=0
// FPARG: uf-cex:
//
// gone: --simplify removes the only application (xor(b, b) = 0), the
// replay still computes exp: the table's default, counted, and the
// vc.uf-model line printed all the same
// RUN: sea-vc --fp-math=uf --program=gone --simplify %s | FileCheck %s --check-prefix=GONE
// GONE-NOT: vc.ackermann-uf:
// GONE: vc.uf-model: defaulted={{[1-9][0-9]*}} inconsistent=0
// GONE: validate: {{.*}}mismatches=0
// GONE: uf-cex: confirmed path=same
// GONE: result: sat
//
// stored: exp's value through memory, a store in the query (the arrays
// are not lowered, the applications are), and its argument loaded back
// RUN: sea-vc --fp-math=uf --program=stored --lower %s | FileCheck %s --check-prefixes=STORED,UNSAT
// RUN: %if yices %{ sea-vc --fp-math=uf --program=stored --lower --solver=yices %s | FileCheck %s --check-prefixes=STORED,UNSAT %}
// RUN: %if bitwuzla %{ sea-vc --fp-math=uf --program=stored --lower --solver=bitwuzla %s | FileCheck %s --check-prefixes=STORED,UNSAT %}
// STORED: vc.ackermann: off
// STORED: vc.ackermann-uf: fn.sea.fp.exp.f32 apps=2 pairs=1 {{.*}}constraints=1
//
// loop: unrolled, two calls per iteration on equal arguments and one
// loop-invariant call: 3 * 2 + 1 applications (the invariant call is one
// term in every copy), 21 pairs
// RUN: sea-vc --fp-math=uf --program=loop --lower --unroll=4 %s | FileCheck %s --check-prefixes=LOOP,UNSAT
// RUN: %if yices %{ sea-vc --fp-math=uf --program=loop --lower --unroll=4 --solver=yices %s | FileCheck %s --check-prefixes=LOOP,UNSAT %}
// RUN: %if bitwuzla %{ sea-vc --fp-math=uf --program=loop --lower --unroll=4 --solver=bitwuzla %s | FileCheck %s --check-prefixes=LOOP,UNSAT %}
// LOOP: vc.ackermann-uf: fn.sea.fp.exp.f32 apps=7 pairs=21 {{.*}}constraints=21
//
// the tripwire (an untuned threshold, here lowered)
// RUN: sea-vc --fp-math=uf --program=loop --lower --unroll=4 --uf-pairs-warn=20 %s 2>&1 | FileCheck %s --check-prefix=WARN
// WARN: Warning: 21 functional-consistency constraints {{.*}}[vc.uf-pairs-large]
//
// f64 and f16: one function per type
// RUN: sea-vc --fp-math=uf --program=types %s | FileCheck %s --check-prefixes=TYPES,UNSAT
// TYPES-DAG: vc.ackermann-uf: fn.sea.fp.exp.f64 apps=2
// TYPES-DAG: vc.ackermann-uf: fn.sea.fp.exp.f16 apps=2
//
// (the verdict of the unsat runs, after their counters)
// UNSAT: result: unsat

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
sea.program @congr {
  %xi = sea.nondet "x" [0] : i32
  %yi = sea.nondet "y" [1] : i32
  %eq = sea.icmp eq, %xi, %yi : i32
  sea.assume %eq
  %x = sea.bitcast %xi : i32 to f32
  %y = sea.bitcast %yi : i32 to f32
  %e1 = sea.fp.exp to_nearest_even %x : f32
  %e2 = sea.fp.exp to_nearest_even %y : f32
  %b1 = sea.bitcast %e1 : f32 to i32
  %b2 = sea.bitcast %e2 : f32 to i32
  %ok = sea.icmp eq, %b1, %b2 : i32
  sea.assert %ok
  sea.halt
}
sea.program @shared {
  %xi = sea.nondet "x" [0] : i32
  %one = sea.const 1 : i32
  %a = sea.add %xi, %one : i32
  %yi = sea.sub %a, %one : i32
  %x = sea.bitcast %xi : i32 to f32
  %y = sea.bitcast %yi : i32 to f32
  %e1 = sea.fp.exp to_nearest_even %x : f32
  %e2 = sea.fp.exp to_nearest_even %y : f32
  %b1 = sea.bitcast %e1 : f32 to i32
  %b2 = sea.bitcast %e2 : f32 to i32
  %ok = sea.icmp eq, %b1, %b2 : i32
  sea.assert %ok
  sea.halt
}
sea.program @differ {
  %x = sea.nondet "x" [0] : f32
  %y = sea.nondet "y" [1] : f32
  %e1 = sea.fp.exp to_nearest_even %x : f32
  %e2 = sea.fp.exp to_nearest_even %y : f32
  %b1 = sea.bitcast %e1 : f32 to i32
  %b2 = sea.bitcast %e2 : f32 to i32
  %ok = sea.icmp eq, %b1, %b2 : i32
  sea.assert %ok
  sea.halt
}
sea.program @confirmed {
  %x = sea.nondet "x" [0] : f32
  %five = sea.const 5.0 : f32
  %xb = sea.bitcast %x : f32 to i32
  %fb = sea.bitcast %five : f32 to i32
  %is5 = sea.icmp eq, %xb, %fb : i32
  sea.assume %is5
  %e = sea.fp.exp to_nearest_even %x : f32
  %two = sea.const 2.0 : f32
  %lt = sea.fp.cmp olt, %e, %two : f32
  sea.assert %lt
  sea.halt
}
sea.program @unconfirmed {
  %x = sea.nondet "x" [0] : f32
  %e = sea.fp.exp to_nearest_even %x : f32
  %z = sea.const 0.0 : f32
  %ge = sea.fp.cmp uge, %e, %z : f32
  sea.assert %ge
  sea.halt
}
sea.program @fparg {
  %x = sea.nondet "x" [0] : f32
  %c = sea.const 1.5 : f32
  %s = sea.fp.add to_nearest_even %x, %c : f32
  %e = sea.fp.exp to_nearest_even %s : f32
  %two = sea.const 2.0 : f32
  %lt = sea.fp.cmp olt, %e, %two : f32
  sea.assert %lt
  sea.halt
}
sea.program @gone {
  %x = sea.nondet "x" [0] : f32
  %e = sea.fp.exp to_nearest_even %x : f32
  %b = sea.bitcast %e : f32 to i32
  %d = sea.xor %b, %b : i32
  %xb = sea.bitcast %x : f32 to i32
  %s = sea.add %xb, %d : i32
  %z = sea.const 7 : i32
  %ok = sea.icmp ne, %s, %z : i32
  sea.assert %ok
  sea.halt
}
sea.program @stored {
  %m0 = sea.mem.nondet "m" [0] : !sea.mem<!sea.ptr<64>, i8>
  %n = sea.const 8 : i64
  %q = sea.alloca %n align 4 [1] : i64 -> !sea.ptr<64>
  %x = sea.nondet "x" [2] : f32
  %ex = sea.fp.exp to_nearest_even %x : f32
  %b = sea.bitcast %ex : f32 to i32
  %m1 = sea.store %m0[%q], %b inplace : !sea.mem<!sea.ptr<64>, i8>, i32
  %xb = sea.bitcast %x : f32 to i32
  %four = sea.const 4 : i64
  %q4 = sea.ptr.add %q, %four : !sea.ptr<64>, i64
  %m2 = sea.store %m1[%q4], %xb inplace : !sea.mem<!sea.ptr<64>, i8>, i32
  %w = sea.load %m2[%q] : !sea.mem<!sea.ptr<64>, i8> -> i32
  %v = sea.load %m2[%q4] : !sea.mem<!sea.ptr<64>, i8> -> i32
  %vf = sea.bitcast %v : i32 to f32
  %ev = sea.fp.exp to_nearest_even %vf : f32
  %evb = sea.bitcast %ev : f32 to i32
  %ok = sea.icmp eq, %w, %evb : i32
  sea.assert %ok
  sea.halt
}
sea.program @loop {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %n = sea.const 3 : i32
  %inv = sea.nondet "inv" [0] : f32
  sea.br ^h(%z, %z : i32, i32)
^h(%i: i32, %acc: i32):
  %c = sea.icmp ult, %i, %n : i32
  sea.cond_br %c, ^b, ^end(%acc : i32)
^b:
  %xi = sea.nondet "x" [1] : i32
  %yi = sea.nondet "y" [2] : i32
  %eq = sea.icmp eq, %xi, %yi : i32
  sea.assume %eq
  %x = sea.bitcast %xi : i32 to f32
  %y = sea.bitcast %yi : i32 to f32
  %ex = sea.fp.exp to_nearest_even %x : f32
  %ey = sea.fp.exp to_nearest_even %y : f32
  %ei = sea.fp.exp to_nearest_even %inv : f32
  %bx = sea.bitcast %ex : f32 to i32
  %by = sea.bitcast %ey : f32 to i32
  %bi = sea.bitcast %ei : f32 to i32
  %d = sea.xor %bx, %by : i32
  %d2 = sea.and %d, %bi : i32
  %acc1 = sea.or %acc, %d2 : i32
  %i1 = sea.add %i, %one : i32
  sea.br ^h(%i1, %acc1 : i32, i32)
^end(%r: i32):
  %ok = sea.icmp eq, %r, %z : i32
  sea.assert %ok
  sea.halt
}
sea.program @types {
  %xi = sea.nondet "x" [0] : i64
  %yi = sea.nondet "y" [1] : i64
  %hi = sea.nondet "h" [2] : i16
  %ki = sea.nondet "k" [3] : i16
  %eq = sea.icmp eq, %xi, %yi : i64
  %eqh = sea.icmp eq, %hi, %ki : i16
  %both = sea.and %eq, %eqh : i1
  sea.assume %both
  %x = sea.bitcast %xi : i64 to f64
  %y = sea.bitcast %yi : i64 to f64
  %h = sea.bitcast %hi : i16 to f16
  %k = sea.bitcast %ki : i16 to f16
  %e1 = sea.fp.exp to_nearest_even %x : f64
  %e2 = sea.fp.exp to_nearest_even %y : f64
  %e3 = sea.fp.exp to_nearest_even %h : f16
  %e4 = sea.fp.exp to_nearest_even %k : f16
  %b1 = sea.bitcast %e1 : f64 to i64
  %b2 = sea.bitcast %e2 : f64 to i64
  %b3 = sea.bitcast %e3 : f16 to i16
  %b4 = sea.bitcast %e4 : f16 to i16
  %ok1 = sea.icmp eq, %b1, %b2 : i64
  %ok2 = sea.icmp eq, %b3, %b4 : i16
  %ok = sea.and %ok1, %ok2 : i1
  sea.assert %ok
  sea.halt
}
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
