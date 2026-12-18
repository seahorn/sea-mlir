// Writes with name-only locations (loc("w0")) in a loop with the rule
// footprint (docs/design/LoopWriteRules.md, section 6): sea-opt reads a
// name-only location with its op's position in the file, as sea-vc does
// (docs/reference/output-formats.md, "Locations"), so each rule assert
// gets its write's position: the manifest's `at` tells the asserts of
// differently named writes apart (no warning summarize.manifest-ambiguous)
// and names them as sea-vc does; a write with a file position keeps it.
// The position `<name>:0:0` is left for a name without a position.
// RUN: rm -rf %t && split-file --leading-lines %s %t
// RUN: sea-opt --mlir-print-debuginfo --sea-stamp-block-ids --sea-summarize-loops='generate=inv footprint=1 strip-markers=true manifest=%t/m.json' %t/fill.mlir -o %t/obl.mlir 2>%t/err
// RUN: FileCheck %s --check-prefix=MAN < %t/m.json
// RUN: FileCheck %s --check-prefix=ERR --allow-empty < %t/err
// RUN: sea-vc %t/obl.mlir --link=%t/defs.mlir --lower --seam --split-asserts | FileCheck %s --check-prefix=VC
//
// The fallback `<name>:0:0`, for a name without a position: bytecode that
// sea-opt wrote without filling (an empty pipeline under
// --mlir-very-unsafe-disable-verifier-on-parsing).
// RUN: sea-opt --mlir-very-unsafe-disable-verifier-on-parsing --mlir-print-debuginfo --emit-bytecode %t/fill.mlir -o %t/fill.mlirbc
// RUN: sea-opt --mlir-print-debuginfo --sea-stamp-block-ids --sea-summarize-loops='generate=inv footprint=1 strip-markers=true manifest=%t/mbc.json' %t/fill.mlirbc -o %t/oblbc.mlir 2>%t/errbc
// RUN: FileCheck %s --check-prefix=MANBC < %t/mbc.json
// RUN: FileCheck %s --check-prefix=ERR --allow-empty < %t/errbc
// RUN: sea-vc %t/oblbc.mlir --link=%t/defs.mlir --lower --seam --split-asserts | FileCheck %s --check-prefix=VCBC

// MAN:      "at": "{{.*}}fill.mlir:72:11",
// MAN-NEXT: "at_name": "sea.loop.within",
// MAN-NEXT: "role": "within"
// MAN:      "at": "{{.*}}fill.mlir:75:11",
// MAN-NEXT: "at_name": "sea.loop.within",
// MAN-NEXT: "role": "within"
// MAN:      "at": "gen.c:11:1",
// MAN-NEXT: "at_name": "sea.loop.within",
// MAN-NEXT: "role": "within"

// MANBC:      "at": "w0:0:0",
// MANBC-NEXT: "at_name": "sea.loop.within",
// MANBC:      "at": "w1:0:0",
// MANBC-NEXT: "at_name": "sea.loop.within",

// ERR-NOT: manifest-ambiguous

// VCBC-DAG: split-asserts.part: {{[0-9]+}} at=w0:0:0 name=sea.loop.within {{.*}}result=unsat
// VCBC-DAG: split-asserts.part: {{[0-9]+}} at=w1:0:0 name=sea.loop.within {{.*}}result=unsat
// VCBC: result: unsat

// VC-DAG: split-asserts.part: {{[0-9]+}} at={{.*}}fill.mlir:72:11 name=sea.loop.within {{.*}}result=unsat
// VC-DAG: split-asserts.part: {{[0-9]+}} at={{.*}}fill.mlir:75:11 name=sea.loop.within {{.*}}result=unsat
// VC: result: unsat

//--- fill.mlir
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @fill {
  %n = sea.nondet "n" [0] : i64
  %c4 = sea.const 4 : i64
  %le = sea.icmp ule, %n, %c4 : i64
  sea.assume %le
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [1] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [2] : !m
  %c0 = sea.const 0 : i64
  sea.loop iter(%c0, %m0 : i64, !m) ins(%n, %a : i64, !sea.ptr<64>) exits [^done] {
  ^head(%i: i64, %m: !m, %n_: i64, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i64
    sea.cond_br %lt, ^body, ^out
  ^body:
    %k16 = sea.const 16 : i64
    %k8 = sea.const 8 : i64
    %k12 = sea.const 12 : i64
    %k4 = sea.const 4 : i64
    %one = sea.const 1 : i8
    %off = sea.mul %i, %k16 : i64
    %p = sea.ptr.add %a_, %off : !sea.ptr<64>, i64
    %m1 = sea.memset %m[%p], %one, %k8 inplace : !m loc("w0")
    %off2 = sea.add %off, %k8 : i64
    %q = sea.ptr.add %a_, %off2 : !sea.ptr<64>, i64
    %m2 = sea.memset %m1[%q], %one, %k4 inplace : !m loc("w1")
    %off3 = sea.add %off, %k12 : i64
    %r = sea.ptr.add %a_, %off3 : !sea.ptr<64>, i64
    %m3 = sea.memset %m2[%r], %one, %k4 inplace : !m loc("w2"("gen.c":11:1))
    %c1 = sea.const 1 : i64
    %i1 = sea.add %i, %c1 : i64
    sea.loop.next %i1, %m3 : i64, !m
  ^out:
    sea.loop.exit 0 (%i, %m : i64, !m)
  }
^done(%if: i64, %mf: !m):
  sea.halt
}

//--- defs.mlir
sea.func private @fill.loop.1.inv(%i: i64, %n: i64) -> i1 {
  %t = sea.icmp ule, %i, %n : i64
  sea.return %t : i1
}
sea.func private @fill.loop.1.fp.lo(%i: i64, %n: i64) -> i64 {
  %k = sea.const 16 : i64
  %o = sea.mul %i, %k : i64
  sea.return %o : i64
}
sea.func private @fill.loop.1.fp.len(%i: i64, %n: i64) -> i64 {
  %k = sea.const 16 : i64
  sea.return %k : i64
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
