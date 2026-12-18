// RUN: sea-vc %s --program=p --lower --split-asserts > %t.out 2>&1
// RUN: FileCheck %s --check-prefix=SPLIT < %t.out
// RUN: sea-vc %s --program=q --lower --seam --ackermannize=off --check-inb > %t.inb 2>&1
// RUN: FileCheck %s --check-prefix=INB < %t.inb
// RUN: %if yices %{ sea-vc %s --program=r --lower --seam --ackermannize=off --check-inb > %t.inb-fp 2>&1 %}
// RUN: %if yices %{ FileCheck %s --check-prefix=INB-FP < %t.inb-fp %}
// RUN: sea-vc %s --program=r --lower --seam --ackermannize=off --check-inb --solver=z3 > %t.inb-z3 2>&1
// RUN: FileCheck %s --check-prefix=INB-Z3 < %t.inb-z3
// RUN: %if yices %{ sea-vc %s --program=s --lower --seam --ackermannize=off --check-inb > %t.inb-s 2>&1 %}
// RUN: %if yices %{ FileCheck %s --check-prefix=INB-S < %t.inb-s %}
// RUN: rm -rf %t.dir
// RUN: %if yices %{ sea-vc %s --program=s --lower --seam --ackermannize=off --check-inb --vcgen-only --check-inb-dir=%t.dir > %t.inb-d 2>&1 %}
// RUN: %if yices %{ FileCheck %s --check-prefix=INB-D < %t.dir/manifest.json %}
// RUN: %if yices %{ sea-vc %s --program=r --lower --seam --ackermannize=off --check-inb --vcgen-only --yices-param=random-seed=1 --yices-logic=QF_BV > %t.inb-w 2>&1 %}
// RUN: %if yices %{ FileCheck %s --check-prefix=INB-W < %t.inb-w %}
// RUN: %if yices %{ not sea-vc %s --program=r --lower --seam --ackermannize=off --check-inb --solver=yices > %t.inb-y 2>&1 %}
// RUN: %if yices %{ FileCheck %s --check-prefix=INB-Y < %t.inb-y %}

// The jobs that run each part in a module of its own (--split-asserts
// here; --check-inb and the cut queries of --unroll alike) give the part
// the module's sea.fp_env: the part's FP ops verify (no fp.env-missing) and
// are encoded. Each assert of @p fails on some word read from memory.
// SPLIT-NOT: fp.env-missing
// SPLIT: split-asserts.part: 0 {{.*}} result=sat
// SPLIT: split-asserts.part: 1 {{.*}} result=sat
// SPLIT: split-asserts.parts: total=2 unsat=0 sat=2
// SPLIT: result: sat
//
// The same for the --check-inb part of a load whose offset is symbolic and
// comes after a sea.fp op, in @q: the FP op is not in the part's slice, so
// the part needs no FP term; the offset k leaves the object.
// INB-NOT: fp.env-missing
// INB: check-inb.part: 0 {{.*}} result=sat
// INB: check-inb.parts: total=1 unsat=0 sat=1
// INB: result: sat
//
// In @r the offset is an FP conversion: the part has an FP term. --seam
// keeps it opaque; the parts' default solver, Yices, takes no FP term, so
// that part runs with z3, said on the solver line and the part's line
// (docs/design/CheckInb.md, "The parts' solver"). A solver the command
// line names is kept: Yices refuses the part.
// INB-FP: check-inb.solver: yices (default) {{.*}} fp-parts=1 fp-solver=z3 fp-ro-arrays=uf
// INB-FP: check-inb.part: 0 {{.*}} result=sat {{.*}} solver=z3
// INB-FP: result: sat
// The Yices options do not reach a part that runs z3: one warning.
// INB-W: Warning: the parts with floating-point terms run z3, which ignores --yices-param, --yices-logic [check-inb.yices-option-ignored]
// INB-W-NOT: check-inb.yices-option-ignored
// INB-Z3: check-inb.solver: z3 (--solver)
// INB-Z3-NOT: fp-parts
// INB-Z3: check-inb.part: 0 {{.*}} result=sat
// INB-Z3-NOT: solver=
// INB-Z3: result: sat
// INB-Y: check-inb.solver: yices (--solver)
// INB-Y-NOT: fp-parts
// INB-Y: check-inb.part: 0 {{.*}} result=error {{.*}} error=vc.fp-solver
// INB-Y: result: unknown
// In @s the offset is in bounds only by FP reasoning (x in [0, 8], so
// to_ui(x) <= 8 and the word at it is in the 16 bytes): the z3 part
// proves it.
// INB-S: check-inb.solver: yices (default) {{.*}} fp-parts=1 fp-solver=z3 fp-ro-arrays=uf
// INB-S: check-inb.part: 0 {{.*}} result=unsat {{.*}} solver=z3
// INB-S: result: unsat
// The part's command line in the manifest (--vcgen-only: not run).
// INB-D: "--solver=z3"
// INB-D: "--ro-arrays=uf"

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.program @p {
    %m0 = sea.mem.nondet "m" [0] : !sea.mem<!sea.ptr<64>, i8>
    %n = sea.const 4 : i64
    %q = sea.alloca %n align 4 [1] : i64 -> !sea.ptr<64>
    %w = sea.load %m0[%q] : !sea.mem<!sea.ptr<64>, i8> -> i32
    %a = sea.bitcast %w : i32 to f32
    %one = sea.const 1.0 : f32
    %c = sea.fp.cmp oge, %a, %one : f32
    sea.assert %c
    %d = sea.fp.cmp olt, %a, %one : f32
    sea.assert %d
    sea.halt
  }
  sea.program @q {
    %m0 = sea.mem.nondet "m" [0] : !sea.mem<!sea.ptr<64>, i8>
    %n = sea.const 16 : i64
    %q = sea.alloca %n align 4 [1] : i64 -> !sea.ptr<64>
    %x = sea.nondet "x" [2] : f32
    %one = sea.const 1.0 : f32
    %y = sea.fp.add to_nearest_even %x, %one : f32
    %k = sea.nondet "k" [3] : i64
    %p = sea.ptr.add %q, %k : !sea.ptr<64>, i64
    %w = sea.load %m0[%p] : !sea.mem<!sea.ptr<64>, i8> -> i32
    sea.halt
  }
  sea.program @r {
    %m0 = sea.mem.nondet "m" [0] : !sea.mem<!sea.ptr<64>, i8>
    %n = sea.const 16 : i64
    %q = sea.alloca %n align 4 [1] : i64 -> !sea.ptr<64>
    %x = sea.nondet "x" [2] : f32
    %k = sea.fp.to_ui toward_zero %x saturating : f32 to i64
    %p = sea.ptr.add %q, %k : !sea.ptr<64>, i64
    %w = sea.load %m0[%p] : !sea.mem<!sea.ptr<64>, i8> -> i32
    sea.halt
  }
  sea.program @s {
    %m0 = sea.mem.nondet "m" [0] : !sea.mem<!sea.ptr<64>, i8>
    %n = sea.const 16 : i64
    %q = sea.alloca %n align 4 [1] : i64 -> !sea.ptr<64>
    %x = sea.nondet "x" [2] : f32
    %lo = sea.const 0.0 : f32
    %hi = sea.const 8.0 : f32
    %ge = sea.fp.cmp oge, %x, %lo : f32
    %le = sea.fp.cmp ole, %x, %hi : f32
    %in = sea.and %ge, %le : i1
    sea.assume %in
    %k = sea.fp.to_ui toward_zero %x saturating : f32 to i64
    %p = sea.ptr.add %q, %k : !sea.ptr<64>, i64
    %w = sea.load %m0[%p] : !sea.mem<!sea.ptr<64>, i8> -> i32
    sea.halt
  }
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
