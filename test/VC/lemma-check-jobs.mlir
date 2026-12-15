// The jobs that drop the program's asserts (--check-inb, --check-align,
// --check-ptr-index) on a module with lemmas (docs/design/Lemmas.md, "Jobs
// that drop the program's asserts"): each application is assumed as
// `requires => ensures`, no obligation is checked, and the answer rests on
// the obligations (assume.lemma-obligations; under= of --check-inb and the
// manifest's discharge.under name lemma-obligations). The program's own run
// (--lower) checks them.
//
// @use: a false lemma (every x < 16) applied to the store's index: the
// bounds job is unsat only through the assumed ensures (@noapply, the same
// program without the application, is sat), and says it rests on the
// obligations; the program's own run (here per part, --split-asserts)
// fails the false lemmas' ensures and proves the valid ones.
// @guarded: a valid lemma whose requires (x == 0) the program does not
// establish: the implication assumes nothing about x, so the out-of-bounds
// store is found (an `assume ensures` alone would hide it).
// @valid: a valid lemma applied under its requires: unsat.
// @align / @gep: the same false lemma shape for --check-align and
// --check-ptr-index (@gep: the false lemma @lt4 is the only bound on the
// index). @align_guarded / @gep_guarded: the @guarded shape for these two
// jobs, a valid lemma (x == 0 implies x < 1) whose requires the program
// does not establish: sat. Refused still (lemma.job): a program whose lemmas
// were lowered before (sea.lemmas), in either mode.
// RUN: sea-vc %s --program=use --check-inb --check-inb-range-fold=off --lower --seam --ackermannize=off | FileCheck %s --check-prefix=USE
// RUN: sea-vc %s --program=use --check-inb --lower --seam --ackermannize=off --format=jsonl | FileCheck %s --check-prefix=USEJ
// RUN: rm -rf %t.dir && sea-vc %s --program=use --check-inb --lower --seam --ackermannize=off --vcgen-only --check-inb-dir=%t.dir | FileCheck %s --check-prefix=PREP
// RUN: FileCheck %s --check-prefix=MANIFEST < %t.dir/manifest.json
// RUN: sea-vc %s --program=use --lower --split-asserts | FileCheck %s --check-prefix=MAIN
// RUN: sea-vc %s --program=noapply --check-inb --lower --seam --ackermannize=off | FileCheck %s --check-prefix=NOAPPLY
// RUN: sea-vc %s --program=guarded --check-inb --lower --seam --ackermannize=off | FileCheck %s --check-prefix=GUARDED
// RUN: sea-vc %s --program=valid --check-inb --lower --seam --ackermannize=off | FileCheck %s --check-prefix=VALID
// RUN: sea-vc %s --program=align --lower --check-align | FileCheck %s --check-prefix=CHECKED
// RUN: sea-vc %s --program=align_noapply --lower --check-align | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --program=gep --lower --check-ptr-index | FileCheck %s --check-prefix=CHECKED
// RUN: sea-vc %s --program=gep_noapply --lower --check-ptr-index | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --program=align_guarded --lower --check-align | FileCheck %s --check-prefix=GSAT
// RUN: sea-vc %s --program=gep_guarded --lower --check-ptr-index | FileCheck %s --check-prefix=GSAT
// RUN: sea-opt %s --sea-lower-lemmas -o %t.low.mlir
// RUN: not sea-vc %t.low.mlir --program=use --check-inb --lower --seam --ackermannize=off 2>&1 | FileCheck %s --check-prefix=LOWERED
// RUN: not sea-vc %t.low.mlir --program=align --lower --check-align 2>&1 | FileCheck %s --check-prefix=LOWERED
// RUN: sea-opt %s --sea-lower-lemmas=mode=assume-implication -o %t.imp.mlir
// RUN: not sea-vc %t.imp.mlir --program=gep --lower --check-ptr-index 2>&1 | FileCheck %s --check-prefix=LOWERED

// USE-NOT: lemma.job
// USE: lemmas: count=6
// USE: check-inb.part: 0 {{.*}} result=unsat
// USE: assume.lemma-obligations: lemmas=6
// USE: check-inb.discharges: a-inb a-sep a-null a-nowrap under={{.*}}lemma-obligations
// USE: result: unsat
// USEJ: "key":"assume.lemma-obligations"{{.*}}"lemmas":6
// PREP: result: none
// MANIFEST: "under": [
// MANIFEST: "lemma-obligations"
// MAIN-DAG: name=lemma.lt16.ensures {{.*}}result=sat
// MAIN-DAG: name=lemma.mult4.ensures {{.*}}result=sat
// MAIN-DAG: name=lemma.lt4.ensures {{.*}}result=sat
// MAIN-DAG: name=lemma.lt1.ensures {{.*}}result=unsat
// MAIN-DAG: name=lemma.dbl.ensures {{.*}}result=unsat
// MAIN-DAG: name=lemma.zero.ensures {{.*}}result=unsat
// MAIN: result: sat
// NOAPPLY: check-inb.part: 0 {{.*}} result=sat
// NOAPPLY: result: sat
// GUARDED: assume.lemma-obligations: lemmas=6
// GUARDED: result: sat
// VALID: assume.lemma-obligations: lemmas=6
// VALID: under={{.*}}lemma-obligations
// VALID: result: unsat
// CHECKED-NOT: lemma.job
// CHECKED: assume.lemma-obligations: lemmas=6
// CHECKED: result: unsat
// SAT: result: sat
// GSAT: assume.lemma-obligations: lemmas=6
// GSAT: result: sat
// LOWERED: with lemmas: a program whose lemmas were lowered before (sea.lemmas){{.*}}[lemma.job]

!m = !sea.mem<!sea.ptr<64>, i8>

// false: not every x is below 16
sea.lemma @lt16 requires {
^bb0(%x: i64):
  %t = sea.const 1 : i1
  sea.yield %t
} body {
^bb0(%x: i64):
  sea.lemma.end
} ensures {
^bb0(%x: i64):
  %c16 = sea.const 16 : i64
  %ok = sea.icmp ult, %x, %c16 : i64
  sea.yield %ok
}

// valid: x == 0 implies x < 16
sea.lemma @zero requires {
^bb0(%x: i64):
  %c0 = sea.const 0 : i64
  %ok = sea.icmp eq, %x, %c0 : i64
  sea.yield %ok
} body {
^bb0(%x: i64):
  sea.lemma.end
} ensures {
^bb0(%x: i64):
  %c16 = sea.const 16 : i64
  %ok = sea.icmp ult, %x, %c16 : i64
  sea.yield %ok
}

// valid: x < 8 implies 2x < 16
sea.lemma @dbl requires {
^bb0(%x: i64):
  %c8 = sea.const 8 : i64
  %ok = sea.icmp ult, %x, %c8 : i64
  sea.yield %ok
} body {
^bb0(%x: i64):
  sea.lemma.end
} ensures {
^bb0(%x: i64):
  %c2 = sea.const 2 : i64
  %d = sea.mul %x, %c2 : i64
  %c16 = sea.const 16 : i64
  %ok = sea.icmp ult, %d, %c16 : i64
  sea.yield %ok
}

// false: not every x is a multiple of 4
sea.lemma @mult4 requires {
^bb0(%x: i64):
  %t = sea.const 1 : i1
  sea.yield %t
} body {
^bb0(%x: i64):
  sea.lemma.end
} ensures {
^bb0(%x: i64):
  %c3 = sea.const 3 : i64
  %lo = sea.and %x, %c3 : i64
  %c0 = sea.const 0 : i64
  %ok = sea.icmp eq, %lo, %c0 : i64
  sea.yield %ok
}

// false: not every x is below 4
sea.lemma @lt4 requires {
^bb0(%x: i64):
  %t = sea.const 1 : i1
  sea.yield %t
} body {
^bb0(%x: i64):
  sea.lemma.end
} ensures {
^bb0(%x: i64):
  %c4 = sea.const 4 : i64
  %ok = sea.icmp ult, %x, %c4 : i64
  sea.yield %ok
}

// valid: x == 0 implies x < 1
sea.lemma @lt1 requires {
^bb0(%x: i64):
  %c0 = sea.const 0 : i64
  %ok = sea.icmp eq, %x, %c0 : i64
  sea.yield %ok
} body {
^bb0(%x: i64):
  sea.lemma.end
} ensures {
^bb0(%x: i64):
  %c1 = sea.const 1 : i64
  %ok = sea.icmp ult, %x, %c1 : i64
  sea.yield %ok
}

sea.program @use {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c16 = sea.const 16 : i64
  %a = sea.malloc %c16 align 8 [1] : i64 -> !sea.ptr<64>
  %i = sea.nondet "i" [2] : i64
  sea.apply @lt16(%i : i64)
  %p = sea.ptr.add %a, %i : !sea.ptr<64>, i64
  %v = sea.const 7 : i8
  %m1 = sea.store %m0[%p], %v inplace : !m, i8
  sea.halt
}

sea.program @noapply {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c16 = sea.const 16 : i64
  %a = sea.malloc %c16 align 8 [1] : i64 -> !sea.ptr<64>
  %i = sea.nondet "i" [2] : i64
  %p = sea.ptr.add %a, %i : !sea.ptr<64>, i64
  %v = sea.const 7 : i8
  %m1 = sea.store %m0[%p], %v inplace : !m, i8
  sea.halt
}

sea.program @guarded {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c16 = sea.const 16 : i64
  %a = sea.malloc %c16 align 8 [1] : i64 -> !sea.ptr<64>
  %i = sea.nondet "i" [2] : i64
  sea.apply @zero(%i : i64)
  %p = sea.ptr.add %a, %i : !sea.ptr<64>, i64
  %v = sea.const 7 : i8
  %m1 = sea.store %m0[%p], %v inplace : !m, i8
  sea.halt
}

sea.program @valid {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c16 = sea.const 16 : i64
  %a = sea.malloc %c16 align 8 [1] : i64 -> !sea.ptr<64>
  %i = sea.nondet "i" [2] : i64
  %c8 = sea.const 8 : i64
  %lt = sea.icmp ult, %i, %c8 : i64
  sea.assume %lt
  sea.apply @dbl(%i : i64)
  %c2 = sea.const 2 : i64
  %j = sea.mul %i, %c2 : i64
  %p = sea.ptr.add %a, %j : !sea.ptr<64>, i64
  %v = sea.const 7 : i8
  %m1 = sea.store %m0[%p], %v inplace : !m, i8
  sea.halt
}

// an i32 load promising align 4 at a + i, i < 12
sea.program @align {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c16 = sea.const 16 : i64
  %a = sea.malloc %c16 align 8 [1] : i64 -> !sea.ptr<64>
  %i = sea.nondet "i" [2] : i64
  %c12 = sea.const 12 : i64
  %lt = sea.icmp ult, %i, %c12 : i64
  sea.assume %lt
  sea.apply @mult4(%i : i64)
  %p = sea.ptr.add %a, %i : !sea.ptr<64>, i64
  %x = sea.load %m0[%p] align 4 : !m -> i32
  %z = sea.const 0 : i32
  %ok = sea.icmp eq, %x, %z : i32
  sea.assert %ok
  sea.halt
}

sea.program @align_noapply {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c16 = sea.const 16 : i64
  %a = sea.malloc %c16 align 8 [1] : i64 -> !sea.ptr<64>
  %i = sea.nondet "i" [2] : i64
  %c12 = sea.const 12 : i64
  %lt = sea.icmp ult, %i, %c12 : i64
  sea.assume %lt
  %p = sea.ptr.add %a, %i : !sea.ptr<64>, i64
  %x = sea.load %m0[%p] align 4 : !m -> i32
  %z = sea.const 0 : i32
  %ok = sea.icmp eq, %x, %z : i32
  sea.assert %ok
  sea.halt
}

// an inbounds nuw GEP of stride 4 into 16 bytes
sea.program @gep {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c16 = sea.const 16 : i64
  %a = sea.malloc %c16 align 8 [1] : i64 -> !sea.ptr<64>
  %i = sea.nondet "i" [2] : i64
  sea.apply @lt4(%i : i64)
  %p = sea.ptr.index %a [%i] strides [4] offset 0 inbounds nuw : !sea.ptr<64>, i64
  %x = sea.load %m0[%p] : !m -> i8
  %z = sea.const 0 : i8
  %ok = sea.icmp eq, %x, %z : i8
  sea.assert %ok
  sea.halt
}

sea.program @gep_noapply {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c16 = sea.const 16 : i64
  %a = sea.malloc %c16 align 8 [1] : i64 -> !sea.ptr<64>
  %i = sea.nondet "i" [2] : i64
  %p = sea.ptr.index %a [%i] strides [4] offset 0 inbounds nuw : !sea.ptr<64>, i64
  %x = sea.load %m0[%p] : !m -> i8
  %z = sea.const 0 : i8
  %ok = sea.icmp eq, %x, %z : i8
  sea.assert %ok
  sea.halt
}

sea.program @align_guarded {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c16 = sea.const 16 : i64
  %a = sea.malloc %c16 align 8 [1] : i64 -> !sea.ptr<64>
  %i = sea.nondet "i" [2] : i64
  %c12 = sea.const 12 : i64
  %lt = sea.icmp ult, %i, %c12 : i64
  sea.assume %lt
  sea.apply @lt1(%i : i64)
  %p = sea.ptr.add %a, %i : !sea.ptr<64>, i64
  %x = sea.load %m0[%p] align 4 : !m -> i32
  %z = sea.const 0 : i32
  %ok = sea.icmp eq, %x, %z : i32
  sea.assert %ok
  sea.halt
}

sea.program @gep_guarded {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c16 = sea.const 16 : i64
  %a = sea.malloc %c16 align 8 [1] : i64 -> !sea.ptr<64>
  %i = sea.nondet "i" [2] : i64
  sea.apply @lt1(%i : i64)
  %p = sea.ptr.index %a [%i] strides [4] offset 0 inbounds nuw : !sea.ptr<64>, i64
  %x = sea.load %m0[%p] : !m -> i8
  %z = sea.const 0 : i8
  %ok = sea.icmp eq, %x, %z : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
