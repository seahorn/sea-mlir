// An application whose result is unused (so the query lacks it) at a
// computed argument, and a live one whose argument --simplify rewrites in
// the query: Bitwuzla's model completes the fresh FP bits the check never
// constrained by the bits of their operand's value (FloatingPoint.md,
// "Model read-back"), so run A's validation compares every value
// (dontcare=0): the application at its argument's model value, a table row
// or the default. Every solver answers sat with a confirmed counterexample
// (docs/design/UninterpretedFunctions.md, 6).
//
// Controls (they passed also before Bitwuzla's model completed
// unconstrained FP bits): every z3 and Yices line, Bitwuzla on @calli and
// @sqrt_bits (no FP term) and on @live without --simplify. Before that
// completion the other Bitwuzla lines failed: vc.replay-mismatch (exit 2).
//
// math ops under --fp-math=uf: log, exp ulp 1, rsqrt, sqrt ulp 1 of x + 1.0
// RUN: sea-vc --fp-math=uf --program=log %s | FileCheck %s --check-prefix=MATH
// RUN: sea-vc --fp-math=uf --program=exp %s | FileCheck %s --check-prefix=MATH
// RUN: sea-vc --fp-math=uf --program=rsqrt %s | FileCheck %s --check-prefix=MATH
// RUN: sea-vc --fp-math=uf --program=sqrt %s | FileCheck %s --check-prefix=MATH
// RUN: %if bitwuzla %{ sea-vc --fp-math=uf --program=log --solver=bitwuzla %s | FileCheck %s --check-prefixes=MATH,BZ %}
// RUN: %if bitwuzla %{ sea-vc --fp-math=uf --program=exp --solver=bitwuzla %s | FileCheck %s --check-prefixes=MATH,BZ %}
// RUN: %if bitwuzla %{ sea-vc --fp-math=uf --program=rsqrt --solver=bitwuzla %s | FileCheck %s --check-prefixes=MATH,BZ %}
// RUN: %if bitwuzla %{ sea-vc --fp-math=uf --program=sqrt --solver=bitwuzla %s | FileCheck %s --check-prefixes=MATH,BZ %}
// MATH: vc.uf-model: defaulted={{[0-9]+}} inconsistent=0
// MATH: replay: assert-failed
// MATH: validate: {{.*}}mismatches=0
// BZ-SAME: dontcare=0
// MATH: uf-cex: confirmed path=same
// MATH: result: sat
//
// a sea.uf call at a float argument x + 1.0 (x a NaN: the argument NaN)
// RUN: sea-vc --program=call %s | FileCheck %s --check-prefix=CALL
// RUN: %if bitwuzla %{ sea-vc --program=call --solver=bitwuzla %s | FileCheck %s --check-prefixes=CALL,BZC %}
// CALL: vc.uf-model: defaulted={{[0-9]+}} inconsistent=0
// CALL: replay: assert-failed
// CALL: validate: {{.*}}mismatches=0
// BZC-SAME: dontcare=0
// CALL: fnval: fn=g arg={{[0-9]+}} value={{[0-9]+}} origin={{model|default}}
// CALL: uf-cex: model model-only=g
// CALL: result: sat
//
// controls with no FP term, for Yices too: a sea.uf call at w * w, and
// sqrt ulp 1 of a bitcast of x + 1 (a UF, no FP term)
// RUN: sea-vc --program=calli %s | FileCheck %s --check-prefix=CALLI
// RUN: %if bitwuzla %{ sea-vc --program=calli --solver=bitwuzla %s | FileCheck %s --check-prefix=CALLI %}
// RUN: %if yices %{ sea-vc --program=calli --solver=yices %s | FileCheck %s --check-prefix=CALLI %}
// CALLI: replay: assert-failed
// CALLI: validate: {{.*}}mismatches=0
// CALLI: fnval: fn=f arg={{[0-9]+}} value={{[0-9]+}} origin={{model|default}}
// CALLI: uf-cex: model model-only=f
// CALLI: result: sat
// RUN: sea-vc --fp-math=uf --program=sqrt_bits %s | FileCheck %s --check-prefix=MATH
// RUN: %if bitwuzla %{ sea-vc --fp-math=uf --program=sqrt_bits --solver=bitwuzla %s | FileCheck %s --check-prefix=MATH %}
// RUN: %if yices %{ sea-vc --fp-math=uf --program=sqrt_bits --solver=yices %s | FileCheck %s --check-prefix=MATH %}
//
// live: log's result decides the assert; its argument's term (w xor -1
// xor -1) is rewritten by --simplify, so the query's form of the argument
// is not the one the validation evaluates. The application is a table
// row; every value is compared, the assert condition included (with
// Bitwuzla and --simplify, exit 2 before Bitwuzla's model completed
// unconstrained FP bits)
// RUN: sea-vc --fp-math=uf --program=live --simplify %s | FileCheck %s --check-prefix=LIVE
// RUN: %if bitwuzla %{ sea-vc --fp-math=uf --program=live --simplify --solver=bitwuzla %s | FileCheck %s --check-prefixes=LIVE,LIVEBZ %}
// RUN: %if bitwuzla %{ sea-vc --fp-math=uf --program=live --solver=bitwuzla %s | FileCheck %s --check-prefixes=LIVE,LIVEBZ %}
// LIVE: vc.uf-model: defaulted=0 inconsistent=0
// LIVE: replay: assert-failed
// LIVE: validate: {{.*}}mismatches=0
// LIVEBZ-SAME: dontcare=0
// LIVE: uf-cex: confirmed path=same
// LIVE: result: sat
//
// pair: exp at x + 1.0 unused, exp at 1.0 + x live (one value, two
// terms): the unused one is evaluated at its argument's model value, the
// live row's, and compared with it (defaulted=0)
// RUN: sea-vc --fp-math=uf --program=pair %s | FileCheck %s --check-prefix=PAIR
// RUN: %if bitwuzla %{ sea-vc --fp-math=uf --program=pair --solver=bitwuzla %s | FileCheck %s --check-prefixes=PAIR,PAIRBZ %}
// PAIR: vc.uf-model: defaulted=0 inconsistent=0
// PAIR: replay: assert-failed
// PAIR: validate: {{.*}}mismatches=0
// PAIRBZ-SAME: dontcare=0
// PAIR: uf-cex: confirmed path=same
// PAIR: result: sat
//
// nan: x assumed a NaN (a payload other than the canonical one), so the
// unused log's argument x + 1.0 is a NaN: its completed bits are a NaN's,
// read under the canonical-NaN ite; every value compared
// RUN: sea-vc --fp-math=uf --program=nan %s | FileCheck %s --check-prefix=NAN
// RUN: %if bitwuzla %{ sea-vc --fp-math=uf --program=nan --solver=bitwuzla %s | FileCheck %s --check-prefixes=NAN,NANBZ %}
// NAN: replay: assert-failed
// NAN: validate: {{.*}}mismatches=0
// NANBZ-SAME: dontcare=0
// NAN: uf-cex: confirmed path=same
// NAN: result: sat
//
// a real mismatch still fires: --x-replay-perturb (test only) flips the
// model's value of an application before the comparison: exit 2. The live
// log (z3 and Bitwuzla, with --simplify), the unused log and the sea.uf
// call (Bitwuzla: compared, no longer a don't-care)
// RUN: bash -c 'sea-vc --fp-math=uf --program=live --simplify --x-replay-perturb=sea.fp.log %s > %t.p1 2>&1; test $? -eq 2'
// RUN: FileCheck %s --check-prefix=PERTURB < %t.p1
// RUN: %if bitwuzla %{ bash -c 'sea-vc --fp-math=uf --program=live --simplify --solver=bitwuzla --x-replay-perturb=sea.fp.log %s > %t.p2 2>&1; test $? -eq 2' %}
// RUN: %if bitwuzla %{ FileCheck %s --check-prefix=PERTURB < %t.p2 %}
// RUN: %if bitwuzla %{ bash -c 'sea-vc --fp-math=uf --program=log --solver=bitwuzla --x-replay-perturb=sea.fp.log %s > %t.p3 2>&1; test $? -eq 2' %}
// RUN: %if bitwuzla %{ FileCheck %s --check-prefix=PERTURB < %t.p3 %}
// RUN: %if bitwuzla %{ bash -c 'sea-vc --program=call --solver=bitwuzla --x-replay-perturb=sea.call %s > %t.p4 2>&1; test $? -eq 2' %}
// RUN: %if bitwuzla %{ FileCheck %s --check-prefix=PERTURBC < %t.p4 %}
// PERTURB: mismatch: sea.fp.log
// PERTURB: [vc.replay-mismatch]
// PERTURB: result: unknown
// PERTURBC: mismatch: sea.call
// PERTURBC: [vc.replay-mismatch]

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
sea.func private @g(f32) -> f32 attributes {sea.uf}
sea.func private @f(i32) -> i32 attributes {sea.uf}

// each program fails its assert unless x's bits are 0, whatever the
// application gives
sea.program @log {
  %x = sea.nondet "x" [0] : f32
  %one = sea.const 1.0 : f32
  %y = sea.fp.add to_nearest_even %x, %one : f32
  %r = sea.fp.log to_nearest_even %y : f32
  %xb = sea.bitcast %x : f32 to i32
  %z = sea.const 0 : i32
  %c = sea.icmp eq, %xb, %z : i32
  sea.assert %c
  sea.halt
}

sea.program @exp {
  %x = sea.nondet "x" [0] : f32
  %one = sea.const 1.0 : f32
  %y = sea.fp.add to_nearest_even %x, %one : f32
  %r = sea.fp.exp to_nearest_even %y ulp 1 : f32
  %xb = sea.bitcast %x : f32 to i32
  %z = sea.const 0 : i32
  %c = sea.icmp eq, %xb, %z : i32
  sea.assert %c
  sea.halt
}

sea.program @rsqrt {
  %x = sea.nondet "x" [0] : f32
  %one = sea.const 1.0 : f32
  %y = sea.fp.add to_nearest_even %x, %one : f32
  %r = sea.fp.rsqrt to_nearest_even %y : f32
  %xb = sea.bitcast %x : f32 to i32
  %z = sea.const 0 : i32
  %c = sea.icmp eq, %xb, %z : i32
  sea.assert %c
  sea.halt
}

sea.program @sqrt {
  %x = sea.nondet "x" [0] : f32
  %one = sea.const 1.0 : f32
  %y = sea.fp.add to_nearest_even %x, %one : f32
  %r = sea.fp.sqrt to_nearest_even %y ulp 1 : f32
  %xb = sea.bitcast %x : f32 to i32
  %z = sea.const 0 : i32
  %c = sea.icmp eq, %xb, %z : i32
  sea.assert %c
  sea.halt
}

sea.program @call {
  %x = sea.nondet "x" [0] : f32
  %one = sea.const 1.0 : f32
  %y = sea.fp.add to_nearest_even %x, %one : f32
  %r = sea.call @g(%y) : (f32) -> f32
  %xb = sea.bitcast %x : f32 to i32
  %z = sea.const 0 : i32
  %c = sea.icmp eq, %xb, %z : i32
  sea.assert %c
  sea.halt
}

sea.program @calli {
  %x = sea.nondet "x" [0] : i32
  %w = sea.nondet "w" [1] : i32
  %y = sea.mul %w, %w : i32
  %r = sea.call @f(%y) : (i32) -> i32
  %z = sea.const 0 : i32
  %c = sea.icmp eq, %x, %z : i32
  sea.assert %c
  sea.halt
}

sea.program @live {
  %x = sea.nondet "x" [0] : f32
  %w = sea.nondet "w" [1] : i32
  %m = sea.const -1 : i32
  %a = sea.xor %w, %m : i32
  %b = sea.xor %a, %m : i32
  %af = sea.bitcast %b : i32 to f32
  %y = sea.fp.add to_nearest_even %x, %af : f32
  %r = sea.fp.log to_nearest_even %y : f32
  %rb = sea.bitcast %r : f32 to i32
  %z = sea.const 7 : i32
  %c = sea.icmp eq, %rb, %z : i32
  sea.assert %c
  sea.halt
}

sea.program @pair {
  %x = sea.nondet "x" [0] : f32
  %one = sea.const 1.0 : f32
  %y = sea.fp.add to_nearest_even %x, %one : f32
  %y2 = sea.fp.add to_nearest_even %one, %x : f32
  %r1 = sea.fp.exp to_nearest_even %y ulp 1 : f32
  %r2 = sea.fp.exp to_nearest_even %y2 ulp 1 : f32
  %rb = sea.bitcast %r2 : f32 to i32
  %z = sea.const 7 : i32
  %c = sea.icmp eq, %rb, %z : i32
  sea.assert %c
  sea.halt
}

sea.program @nan {
  %x = sea.nondet "x" [0] : f32
  %xb = sea.bitcast %x : f32 to i32
  %qnan = sea.const 2143289345 : i32
  %isnan = sea.icmp eq, %xb, %qnan : i32
  sea.assume %isnan
  %one = sea.const 1.0 : f32
  %y = sea.fp.add to_nearest_even %x, %one : f32
  %r = sea.fp.log to_nearest_even %y : f32
  %w = sea.nondet "w" [1] : i32
  %z = sea.const 0 : i32
  %c = sea.icmp eq, %w, %z : i32
  sea.assert %c
  sea.halt
}

sea.program @sqrt_bits {
  %x = sea.nondet "x" [0] : i32
  %one = sea.const 1 : i32
  %y = sea.add %x, %one : i32
  %yf = sea.bitcast %y : i32 to f32
  %r = sea.fp.sqrt to_nearest_even %yf ulp 1 : f32
  %z = sea.const 0 : i32
  %c = sea.icmp eq, %x, %z : i32
  sea.assert %c
  sea.halt
}
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
