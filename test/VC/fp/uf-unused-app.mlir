// An application whose result is unused (so the query lacks it) at a
// computed argument: the model need not fix the argument (Bitwuzla does
// not evaluate an FP term whose bits no check constrained), so it does not
// fix the application either. The replay's validation takes that value as a
// don't-care, not a mismatch; the run gives the application the table's
// value or the default (origin=default). Every solver answers sat with a
// confirmed counterexample (docs/design/UninterpretedFunctions.md, 6).
//
// math ops under --fp-math=uf: log, exp ulp 1, rsqrt, sqrt ulp 1 of x + 1.0
// RUN: sea-vc --fp-math=uf --program=log %s | FileCheck %s --check-prefix=MATH
// RUN: sea-vc --fp-math=uf --program=exp %s | FileCheck %s --check-prefix=MATH
// RUN: sea-vc --fp-math=uf --program=rsqrt %s | FileCheck %s --check-prefix=MATH
// RUN: sea-vc --fp-math=uf --program=sqrt %s | FileCheck %s --check-prefix=MATH
// RUN: %if bitwuzla %{ sea-vc --fp-math=uf --program=log --solver=bitwuzla %s | FileCheck %s --check-prefix=MATH %}
// RUN: %if bitwuzla %{ sea-vc --fp-math=uf --program=exp --solver=bitwuzla %s | FileCheck %s --check-prefix=MATH %}
// RUN: %if bitwuzla %{ sea-vc --fp-math=uf --program=rsqrt --solver=bitwuzla %s | FileCheck %s --check-prefix=MATH %}
// RUN: %if bitwuzla %{ sea-vc --fp-math=uf --program=sqrt --solver=bitwuzla %s | FileCheck %s --check-prefix=MATH %}
// MATH: vc.uf-model: defaulted={{[0-9]+}} inconsistent=0
// MATH: replay: assert-failed
// MATH: validate: {{.*}}mismatches=0
// MATH: uf-cex: confirmed path=same
// MATH: result: sat
//
// a sea.uf call at a float argument x + 1.0 (x a NaN: the argument NaN)
// RUN: sea-vc --program=call %s | FileCheck %s --check-prefix=CALL
// RUN: %if bitwuzla %{ sea-vc --program=call --solver=bitwuzla %s | FileCheck %s --check-prefix=CALL %}
// CALL: vc.uf-model: defaulted={{[0-9]+}} inconsistent=0
// CALL: replay: assert-failed
// CALL: validate: {{.*}}mismatches=0
// CALL: fnval: fn=g arg={{[0-9]+}} value={{[0-9]+}} origin={{model|default}}
// CALL: uf-cex: model model-only=g
// CALL: result: sat
//
// no FP term, for Yices too: a sea.uf call at w * w, and sqrt ulp 1 of a
// bitcast of x + 1 (a UF, no FP term)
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
