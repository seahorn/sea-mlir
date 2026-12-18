// RUN: sea-vc %s --lower --split-asserts | FileCheck %s
// RUN: sea-vc %s --lower --split-asserts | grep -o 'at=[^ ]* name=[^ ]*' | sort > %t.unsplit
// RUN: sea-opt %s --mlir-print-debuginfo --sea-split-lemmas=which=main -o %t.main.mlir
// RUN: sea-opt %s --mlir-print-debuginfo --sea-split-lemmas=which=lemma.step -o %t.step.mlir
// RUN: sea-vc %t.main.mlir --lower --split-asserts > %t.parts.txt
// RUN: sea-vc %t.step.mlir --lower --split-asserts >> %t.parts.txt
// RUN: grep -o 'at=[^ ]* name=[^ ]*' %t.parts.txt | sort | diff %t.unsplit -
//
// The same through bytecode parts.
// RUN: sea-opt %s --emit-bytecode --sea-split-lemmas=which=main -o %t.main.mlirbc
// RUN: sea-opt %s --emit-bytecode --sea-split-lemmas=which=lemma.step -o %t.step.mlirbc
// RUN: sea-vc %t.main.mlirbc --lower --split-asserts > %t.bc.txt
// RUN: sea-vc %t.step.mlirbc --lower --split-asserts >> %t.bc.txt
// RUN: grep -o 'at=[^ ]* name=[^ ]*' %t.bc.txt | sort | diff %t.unsplit -

// The parts of sea-split-lemmas name each assert as sea-vc names it on the
// module: the at= of a part's assert is its position in this file, also
// for a name-only location (loc("floor"), loc("claim")), which sea-opt
// gives the op's position when it reads the module, as sea-vc does
// (include/sea/Interp/ParseInput.h). Asserts: a guide named only, a guide
// with a file position, the ensures, the requires of two applications (one
// named only), a program assert named only and one with a file position.

// CHECK-DAG: at={{.*}}lemma-split-locations.mlir:[[#@LINE+18]]:3 name=lemma.step.floor{{ }}
// CHECK-DAG: at=g.c:4:2 name=lemma.step.cap{{ }}
// CHECK-DAG: at={{.*}}lemma-split-locations.mlir:[[#@LINE+20]]:3 name=lemma.step.ensures{{ }}
// CHECK-DAG: at={{.*}}lemma-split-locations.mlir:[[#@LINE+33]]:3 name=apply.step.0.requires{{ }}
// CHECK-DAG: at={{.*}}lemma-split-locations.mlir:[[#@LINE+35]]:3 name=apply.step.1.requires{{ }}
// CHECK-DAG: at={{.*}}lemma-split-locations.mlir:[[#@LINE+38]]:3 name=claim{{ }}
// CHECK-DAG: at=m.c:9:5 name=claim.file{{ }}

sea.lemma @step requires {
^bb0(%x: i8):
  %c100 = sea.const 100 : i8
  %ok = sea.icmp ult, %x, %c100 : i8
  sea.yield %ok
} body {
^bb0(%x: i8):
  %c1 = sea.const 1 : i8
  %y = sea.add %x, %c1 : i8
  %g = sea.icmp ugt, %y, %x : i8
  sea.assert %g loc("floor")
  %c101 = sea.const 101 : i8
  %h = sea.icmp ult, %y, %c101 : i8
  sea.assert %h loc("cap"("g.c":4:2))
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %c1 = sea.const 1 : i8
  %y = sea.add %x, %c1 : i8
  %ok = sea.icmp ugt, %y, %x : i8
  sea.yield %ok
}

sea.program @main {
  %a = sea.nondet "a" [0] : i8
  %c50 = sea.const 50 : i8
  %small = sea.icmp ult, %a, %c50 : i8
  sea.assume %small
  sea.apply @step(%a : i8)
  %c1 = sea.const 1 : i8
  %b = sea.add %a, %c1 : i8
  sea.apply @step(%b : i8) loc("again")
  %c2 = sea.const 2 : i8
  %d = sea.add %a, %c2 : i8
  %ok = sea.icmp ugt, %d, %a : i8
  sea.assert %ok loc("claim")
  %ok2 = sea.icmp ugt, %b, %a : i8
  sea.assert %ok2 loc("claim.file"("m.c":9:5))
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
