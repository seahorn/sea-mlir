// sea-vc --fp-math=uf (docs/design/FpMath.md, 7.2 and 7.3): every math op
// without an exact encoding is an uninterpreted function per (op, type,
// mode, n); run B takes a model value where the op's declared bound
// allows it, else the reference.
//
// refuse (default): log is sea-run only
// RUN: not sea-vc --program=same_fn %s 2>&1 | FileCheck %s --check-prefix=REFUSE
// REFUSE: add --fp-math=uf to verify sea.fp.log as an uninterpreted function; without it only sea-run computes this op{{.*}}[vc.fp-op-unsupported]
// RUN: not sea-vc --program=in_bound %s 2>&1 | FileCheck %s --check-prefix=REFUSEB
// REFUSEB: add --fp-math=uf to verify sea.fp.sqrt (with a declared bound, ulp) as an uninterpreted function; without it only sea-run computes this op{{.*}}[vc.fp-op-unsupported]
//
// one function: two log ops at one argument agree (unsat); rsqrt too
// RUN: sea-vc --fp-math=uf --program=same_fn %s | FileCheck %s --check-prefix=SAME
// SAME-DAG: vc.ackermann-uf: fn.sea.fp.log.f32 apps=
// SAME-DAG: vc.ackermann-uf: fn.sea.fp.rsqrt.f16 apps=
// SAME: solver-answer: unsat
//
// two bounds are two functions: exp ulp 1 and exp ulp 2 at one argument
// may differ (sat); the model values are within each bound or not, so
// only the names are pinned here
// RUN: bash -c 'sea-vc --fp-math=uf --program=two_fns %s > %t.two; test $? -ne 2'
// RUN: FileCheck %s --check-prefix=TWO < %t.two
// TWO-DAG: vc.ackermann-uf: fn.sea.fp.exp.f32.rne.ulp1 apps=1
// TWO-DAG: vc.ackermann-uf: fn.sea.fp.exp.f32.rne.ulp2 apps=1
// TWO: solver-answer: sat
//
// sqrt without ulp stays exact under uf (no function)
// RUN: sea-vc --fp-math=uf --program=exact_sqrt %s | FileCheck %s --check-prefix=EXACT
// EXACT-NOT: vc.ackermann-uf
// EXACT: solver-answer: unsat
//
// in_bound: sqrt(4) within 1 step of 2.0 but not 2.0 fails the assert;
// run B keeps the model's value (the bound allows it): confirmed
// RUN: sea-vc --fp-math=uf --program=in_bound %s | FileCheck %s --check-prefix=INB
// RUN: %if bitwuzla %{ sea-vc --fp-math=uf --program=in_bound --solver=bitwuzla %s | FileCheck %s --check-prefix=INB %}
// a bounded sqrt is a UF, no FP term: yices (no FP theory) runs it
// RUN: %if yices %{ sea-vc --fp-math=uf --program=in_bound --solver=yices %s | FileCheck %s --check-prefix=INB %}
// INB: vc.ackermann-uf: fn.sea.fp.sqrt.f32.rtp.ulp1 apps=1
// INB: replay: assert-failed
// INB: fnval: fn=sea.fp.sqrt.f32.rtp.ulp1 arg=1082130432 value={{1073741823|1073741825}} origin=model
// INB: uf-cex: confirmed path=same table=sea.fp.sqrt.f32.rtp.ulp1
// INB: result: sat
// the answer depends on that table (no side taken): the fnval: row of run
// B's value replays the counterexample in sea-run
// RUN: sea-vc --fp-math=uf --program=in_bound %s > %t.inb
// RUN: sea-run --program=in_bound --input-file=%t.inb %s | FileCheck %s --check-prefix=INBREPLAY
// INBREPLAY: fnval: fn=sea.fp.sqrt.f32.rtp.ulp1 arg=1082130432 value={{1073741823|1073741825}} origin=input
// INBREPLAY: status: assert-failed
// RUN: sea-vc --fp-math=uf --program=in_bound --format=jsonl %s > %t.inb.jsonl
// RUN: %python %sea_src_root/utils/jsonl-check.py --text %t.inb --jsonl %t.inb.jsonl
// RUN: FileCheck %s --check-prefix=INBJ < %t.inb.jsonl
// INBJ: "kind":"uf-cex"{{.*}}"table":"sea.fp.sqrt.f32.rtp.ulp1"
//
// out_bound: the model's sqrt(4) is more than 1 step above 2.0, outside
// ulp 1: run B takes the reference 2.0, which passes: unconfirmed, the
// value with its bound and steps
// RUN: bash -c 'sea-vc --fp-math=uf --program=out_bound %s > %t.out; test $? -eq 10'
// RUN: FileCheck %s --check-prefix=OUT < %t.out
// OUT: replay: assert-failed
// OUT: uf.value: sqrt(1082130432) = {{[0-9]+}} real=1073741824 type=f32 ulp=1 steps={{[2-9]|[1-9][0-9]+}}
// OUT: uf-cex: unconfirmed diffs=1 status=halted
// OUT: result: unknown
// RUN: not sea-vc --fp-math=uf --program=out_bound --format=jsonl %s > %t.out.jsonl
// RUN: %python %sea_src_root/utils/jsonl-check.py --text %t.out --jsonl %t.out.jsonl
// RUN: FileCheck %s --check-prefix=OUTJ < %t.out.jsonl
// OUTJ: "kind":"uf-value"{{.*}}"fn":"sqrt"{{.*}}"ulp":1,"steps":

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
sea.program @same_fn {
  %x = sea.nondet "x" [0] : f32
  %h = sea.nondet "h" [1] : f16
  %a = sea.fp.log to_nearest_even %x : f32
  %b = sea.fp.log to_nearest_even %x : f32
  %ab = sea.bitcast %a : f32 to i32
  %bb = sea.bitcast %b : f32 to i32
  %c1 = sea.icmp eq, %ab, %bb : i32
  %r = sea.fp.rsqrt to_nearest_even %h : f16
  %s = sea.fp.rsqrt to_nearest_even %h : f16
  %rb = sea.bitcast %r : f16 to i16
  %sb = sea.bitcast %s : f16 to i16
  %c2 = sea.icmp eq, %rb, %sb : i16
  %c = sea.and %c1, %c2 : i1
  sea.assert %c
  sea.halt
}

sea.program @two_fns {
  %x = sea.nondet "x" [0] : f32
  %a = sea.fp.exp to_nearest_even %x ulp 1 : f32
  %b = sea.fp.exp to_nearest_even %x ulp 2 : f32
  %ab = sea.bitcast %a : f32 to i32
  %bb = sea.bitcast %b : f32 to i32
  %c = sea.icmp eq, %ab, %bb : i32
  sea.assert %c
  sea.halt
}

sea.program @exact_sqrt {
  %x = sea.nondet "x" [0] : f32
  %a = sea.fp.sqrt to_nearest_even %x : f32
  %b = sea.fp.sqrt to_nearest_even %x : f32
  %ab = sea.bitcast %a : f32 to i32
  %bb = sea.bitcast %b : f32 to i32
  %c = sea.icmp eq, %ab, %bb : i32
  sea.assert %c
  sea.halt
}

// x = 4.0, sqrt(x) in [2.0 - 1 step, 2.0 + 1 step] and not 2.0
sea.program @in_bound {
  %x = sea.nondet "x" [0] : f32
  %xb = sea.bitcast %x : f32 to i32
  %four = sea.const 1082130432 : i32
  %is4 = sea.icmp eq, %xb, %four : i32
  sea.assume %is4
  %s = sea.fp.sqrt upward %x ulp 1 : f32
  %sb = sea.bitcast %s : f32 to i32
  %lo = sea.const 1073741823 : i32
  %hi = sea.const 1073741825 : i32
  %ge = sea.icmp uge, %sb, %lo : i32
  %le = sea.icmp ule, %sb, %hi : i32
  %in = sea.and %ge, %le : i1
  sea.assume %in
  %two = sea.const 1073741824 : i32
  %eq = sea.icmp eq, %sb, %two : i32
  sea.assert %eq
  sea.halt
}

// x = 4.0, sqrt(x) a finite positive value at most 1 step above 2.0;
// the model breaks it only with a value outside the bound
sea.program @out_bound {
  %x = sea.nondet "x" [0] : f32
  %xb = sea.bitcast %x : f32 to i32
  %four = sea.const 1082130432 : i32
  %is4 = sea.icmp eq, %xb, %four : i32
  sea.assume %is4
  %s = sea.fp.sqrt to_nearest_even %x ulp 1 : f32
  %sb = sea.bitcast %s : f32 to i32
  %inf = sea.const 2139095040 : i32
  %fin = sea.icmp ult, %sb, %inf : i32
  sea.assume %fin
  %hi = sea.const 1073741825 : i32
  %le = sea.icmp ule, %sb, %hi : i32
  sea.assert %le
  sea.halt
}
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
