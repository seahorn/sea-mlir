// RUN: sea-opt %s --pass-pipeline='builtin.module(sea-summarize-loops)' | FileCheck %s --check-prefix=SUM
// RUN: sea-vc --lower --summarize-loops --program=grow %s | FileCheck %s --check-prefix=PROVE
// RUN: %if bitwuzla %{ sea-vc --lower --summarize-loops --solver=bitwuzla --program=grow %s | FileCheck %s --check-prefix=PROVE %}
// RUN: sea-vc --lower --summarize-loops --program=grow64 %s | FileCheck %s --check-prefix=PROVE
// RUN: %if bitwuzla %{ sea-vc --lower --summarize-loops --solver=bitwuzla --program=grow64 %s | FileCheck %s --check-prefix=PROVE %}
// RUN: bash -c 'sea-vc --lower --summarize-loops --program=shrink %s > %t.step 2>&1; test $? -eq 10'
// RUN: FileCheck %s --check-prefix=STEP < %t.step
// RUN: bash -c 'sea-vc --lower --summarize-loops --program=body %s > %t.body 2>&1; test $? -eq 10'
// RUN: FileCheck %s --check-prefix=BODY < %t.body
// RUN: %if bitwuzla %{ bash -c 'sea-vc --lower --summarize-loops --solver=bitwuzla --program=body %s > %t.bzbody 2>&1; test $? -eq 10' %}
// RUN: %if bitwuzla %{ FileCheck %s --check-prefix=BODY < %t.bzbody %}
// RUN: bash -c 'sea-vc --lower --summarize-loops --program=post %s > %t.post 2>&1; test $? -eq 10'
// RUN: FileCheck %s --check-prefix=POST < %t.post
// RUN: sea-opt %s --pass-pipeline='builtin.module(sea-summarize-loops)' | FileCheck %s --check-prefix=SQRTSUM
// RUN: bash -c 'sea-vc --lower --summarize-loops --fp-math=uf --program=sqrt %s > %t.sqrt 2>&1; test $? -eq 10'
// RUN: FileCheck %s --check-prefix=SQRT < %t.sqrt
// RUN: bash -c 'sea-vc --lower --summarize-loops --program=sqrt %s > %t.sqrtno 2>&1; test $? -ne 0'
// RUN: FileCheck %s --check-prefix=NOUF < %t.sqrtno

// Float loop state under sea-summarize-loops (docs/design/FloatingPoint.md,
// 7.1 item 8): the summary regions read float state and inputs with sea.fp
// ops, the fresh state and the fresh exit values of a Post exit are float
// sea.nondet at [*], and the replay prints show float values. @grow keeps
// acc >= 0 (acc + 0.5 of an ordered acc >= 0 is >= 0, +inf included):
// proved. @shrink breaks the invariant in a step, @body fails a body
// assert from a fresh float state, @post fails the Post of the exit.

// A bounded fp op in the loop body (sea.fp.sqrt with ulp 2): the summary
// keeps it in the cloned body. With --fp-math=uf the body assume pins the
// result of the UF table, so the cex is confirmed against that table and the
// summary-cex is not; without it the op is refused.

// SUM-LABEL: sea.program @grow
// SUM: sea.print.scope "loop.#0.init"
// SUM: sea.print "acc" %{{.*}} : f32
// SUM: sea.nondet "sea.summary.state" [{{[0-9]+}}] ctx [*] : i32
// SUM: sea.nondet "sea.summary.state" [{{[0-9]+}}] ctx [*] : f32
// SUM: sea.fp.cmp oge, %{{.*}}, %{{.*}} : f32
// SUM: sea.assume
// SUM: sea.print.scope "loop.#0.state"
// SUM: sea.print "acc" %{{.*}} : f32
// SUM-LABEL: sea.program @post
// SUM: sea.nondet "sea.summary.exit" [{{[0-9]+}}] ctx [*] : f64

// PROVE: summarize: loops=1 refused=0
// PROVE: result: unsat
// STEP: name=sea.summary.step
// STEP: summary-cex: unconfirmed loops=1
// STEP: result: unknown
// BODY: nondet: site={{[0-9]+}} ctx=[*] callee=sea.summary.state width=32
// BODY: replay: assert-failed
// BODY-NOT: name=sea.summary
// BODY: print: loop.#0.state.acc = {{.*}} : f32 (0x{{[0-9a-f]+}})
// BODY: summary-cex: unconfirmed loops=1
// POST: name=sea.summary.exit
// POST: summary-cex: unconfirmed loops=1
// SQRTSUM-LABEL: sea.program @sqrt
// SQRTSUM: sea.fp.sqrt to_nearest_even %{{.*}} ulp 2 : f32
// SQRT: uf-cex: confirmed path=same table=sea.fp.sqrt.f32.rne.ulp2
// SQRT: summary-cex: unconfirmed loops=1
// SQRT: result: unknown
// NOUF: vc.fp-op-unsupported

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
sea.program @grow {
  %z = sea.const 0 : i32
  %f0 = sea.const 0.0 : f32
  %n = sea.nondet "n" [1] : i32
  sea.loop iter(%z, %f0 : i32, f32) ins(%n : i32) exits [^done] {
  ^h(%i: i32, %acc: f32 loc("acc"), %m: i32):
    %lt = sea.icmp ult, %i, %m : i32
    sea.cond_br %lt, ^b, ^o
  ^b:
    %one = sea.const 1 : i32
    %i1 = sea.add %i, %one : i32
    %h = sea.const 0.5 : f32
    %a1 = sea.fp.add to_nearest_even %acc, %h : f32
    sea.loop.next %i1, %a1 : i32, f32
  ^o:
    sea.loop.exit 0 (%acc : f32)
  } inv {
  ^bb0(%si: i32, %sa: f32, %sm: i32):
    %zero = sea.const 0.0 : f32
    %ok = sea.fp.cmp oge, %sa, %zero : f32
    sea.yield %ok
  }
^done(%r: f32):
  %zero = sea.const 0.0 : f32
  %ok = sea.fp.cmp oge, %r, %zero : f32
  sea.assert %ok
  sea.halt
}

// the same in f64, with a float input as the addend (assumed >= 0)
sea.program @grow64 {
  %z = sea.const 0 : i32
  %f0 = sea.const 0.0 : f64
  %n = sea.nondet "n" [1] : i32
  %y = sea.nondet "y" [2] : f64
  %zero = sea.const 0.0 : f64
  %yok = sea.fp.cmp oge, %y, %zero : f64
  sea.assume %yok
  sea.loop iter(%z, %f0 : i32, f64) ins(%n, %y : i32, f64) exits [^done] {
  ^h(%i: i32, %acc: f64, %m: i32, %yy: f64):
    %lt = sea.icmp ult, %i, %m : i32
    sea.cond_br %lt, ^b, ^o
  ^b:
    %one = sea.const 1 : i32
    %i1 = sea.add %i, %one : i32
    %a1 = sea.fp.add to_nearest_even %acc, %yy : f64
    sea.loop.next %i1, %a1 : i32, f64
  ^o:
    sea.loop.exit 0 (%acc : f64)
  } inv {
  ^bb0(%si: i32, %sa: f64, %sm: i32, %sy: f64):
    %z0 = sea.const 0.0 : f64
    %ok = sea.fp.cmp oge, %sa, %z0 : f64
    %yo = sea.fp.cmp oge, %sy, %z0 : f64
    %both = sea.and %ok, %yo : i1
    sea.yield %both
  }
^done(%r: f64):
  %z1 = sea.const 0.0 : f64
  %ok = sea.fp.cmp oge, %r, %z1 : f64
  sea.assert %ok
  sea.halt
}

// subtracting 0.5 breaks acc >= 0 in the first step from acc = 0
sea.program @shrink {
  %z = sea.const 0 : i32
  %f0 = sea.const 0.0 : f32
  %n = sea.nondet "n" [1] : i32
  sea.loop iter(%z, %f0 : i32, f32) ins(%n : i32) exits [^done] {
  ^h(%i: i32, %acc: f32, %m: i32):
    %lt = sea.icmp ult, %i, %m : i32
    sea.cond_br %lt, ^b, ^o
  ^b:
    %one = sea.const 1 : i32
    %i1 = sea.add %i, %one : i32
    %h = sea.const 0.5 : f32
    %a1 = sea.fp.sub to_nearest_even %acc, %h : f32
    sea.loop.next %i1, %a1 : i32, f32
  ^o:
    sea.loop.exit 0 (%acc : f32)
  } inv {
  ^bb0(%si: i32, %sa: f32, %sm: i32):
    %zero = sea.const 0.0 : f32
    %ok = sea.fp.cmp oge, %sa, %zero : f32
    sea.yield %ok
  }
^done(%r: f32):
  sea.halt
}

// the invariant acc >= 0 does not exclude acc = 100.0, where the body's
// assert acc < 100.0 fails (no run of the original reaches it)
sea.program @body {
  %z = sea.const 0 : i32
  %f0 = sea.const 0.0 : f32
  %n = sea.nondet "n" [1] : i32
  sea.loop iter(%z, %f0 : i32, f32) ins(%n : i32) exits [^done] {
  ^h(%i: i32, %acc: f32 loc("acc"), %m: i32):
    %lt = sea.icmp ult, %i, %m : i32
    sea.cond_br %lt, ^b, ^o
  ^b:
    %big = sea.const 100.0 : f32
    %small = sea.fp.cmp olt, %acc, %big : f32
    sea.assert %small
    %one = sea.const 1 : i32
    %i1 = sea.add %i, %one : i32
    %h = sea.const 0.5 : f32
    %a1 = sea.fp.add to_nearest_even %acc, %h : f32
    sea.loop.next %i1, %a1 : i32, f32
  ^o:
    sea.loop.exit 0 (%acc : f32)
  } inv {
  ^bb0(%si: i32, %sa: f32, %sm: i32):
    %zero = sea.const 0.0 : f32
    %ok = sea.fp.cmp oge, %sa, %zero : f32
    %c = sea.icmp ule, %si, %sm : i32
    %both = sea.and %ok, %c : i1
    sea.yield %both
  }
^done(%r: f32):
  sea.halt
}

// a float exit value under a Post that does not hold: the Post claims
// the result is 1.0, the loop leaves with acc = 0.0 when n = 0
sea.program @post {
  %z = sea.const 0 : i32
  %f0 = sea.const 0.0 : f64
  %n = sea.nondet "n" [1] : i32
  sea.loop iter(%z, %f0 : i32, f64) ins(%n : i32) exits [^done] {
  ^h(%i: i32, %acc: f64, %m: i32):
    %lt = sea.icmp ult, %i, %m : i32
    sea.cond_br %lt, ^b, ^o
  ^b:
    %one = sea.const 1 : i32
    %i1 = sea.add %i, %one : i32
    %h = sea.const 1.0 : f64
    %a1 = sea.fp.add to_nearest_even %acc, %h : f64
    sea.loop.next %i1, %a1 : i32, f64
  ^o:
    sea.loop.exit 0 (%acc : f64)
  } inv {
  ^bb0(%si: i32, %sa: f64, %sm: i32):
    %ok = sea.const 1 : i1
    sea.yield %ok
  } post 0 {
  ^bb0(%pm: i32, %pi0: i32, %pa0: f64, %v: f64):
    %want = sea.const 1.0 : f64
    %ok = sea.fp.cmp oeq, %v, %want : f64
    sea.yield %ok
  }
^done(%r: f64):
  %want = sea.const 1.0 : f64
  %eq = sea.fp.cmp oeq, %r, %want : f64
  sea.assert %eq
  sea.halt
}

sea.program @sqrt {
  %z = sea.const 0 : i32
  %f0 = sea.const 4.0 : f32
  %n = sea.nondet "n" [1] : i32
  sea.loop iter(%z, %f0 : i32, f32) ins(%n : i32) exits [^done] {
  ^h(%i: i32, %acc: f32 loc("acc"), %m: i32):
    %lt = sea.icmp ult, %i, %m : i32
    sea.cond_br %lt, ^b, ^o
  ^b:
    %one = sea.const 1 : i32
    %i1 = sea.add %i, %one : i32
    %a1 = sea.fp.sqrt to_nearest_even %acc ulp 2 : f32
    %two = sea.const 2.0 : f32
    %lo = sea.const 2.0 : f32
    %hi = sea.const 2.0000004 : f32
    %g1 = sea.fp.cmp oge, %a1, %lo : f32
    %g2 = sea.fp.cmp olt, %a1, %hi : f32
    %g = sea.and %g1, %g2 : i1
    sea.assume %g
    %c = sea.fp.cmp oeq, %a1, %two : f32
    %four = sea.const 4.0 : f32
    %c4 = sea.fp.cmp oeq, %acc, %four : f32
    %t = sea.const true
    %nc4 = sea.xor %c4, %t : i1
    %ok = sea.or %nc4, %c : i1
    sea.assert %ok
    sea.loop.next %i1, %acc : i32, f32
  ^o:
    sea.loop.exit 0 (%acc : f32)
  } inv {
  ^bb0(%si: i32, %sa: f32, %sm: i32):
    %t = sea.const true
    sea.yield %t
  }
^done(%r: f32):
  sea.halt
}
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
