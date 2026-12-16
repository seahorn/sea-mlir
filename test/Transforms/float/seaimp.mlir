// RUN: sea-opt %s --pass-pipeline='builtin.module(sea.program(sea-lower-seaimp))' | FileCheck %s --check-prefix=LOWER
// RUN: sea-vc %s --lower --program=uninit | FileCheck %s --check-prefix=SAT
// RUN: sea-vc %s --lower --program=join | FileCheck %s --check-prefix=UNSAT

// A seaimp variable of float type (docs/design/FloatingPoint.md, 5.1): a
// read before any set is a float nondet named by the variable's name and
// site; set / get move the bits (a join of versions is a float block
// argument).
// LOWER-LABEL: sea.program @uninit
// LOWER: sea.nondet "x" [1] : f32
// LOWER-LABEL: sea.program @join
// LOWER: sea.nondet "h" [1] : bf16
// LOWER: ^bb{{[0-9]+}}(%{{.*}}: bf16)
// LOWER-NOT: seaimp.

// The initial value is any f32: the NaN with payload 1 falsifies it.
// SAT: replay: assert-failed
// SAT: print: x = nan : f32 (0x7fc00001)
// SAT: validate: checked={{[0-9]+}} mismatches=0
// SAT: result: sat
sea.program @uninit {
  %x = seaimp.var "x" [1] : !seaimp.var<f32>
  %v = seaimp.get %x : !seaimp.var<f32>
  %vi = sea.bitcast %v : f32 to i32
  %p = sea.const 0x7FC00001 : i32
  %ne = sea.icmp ne, %vi, %p : i32
  sea.print "x" %v : f32
  sea.assert %ne
  sea.halt
}

// h = a; if (c) h = b; assert(bits(h) == bits(a) or bits(h) == bits(b))
// UNSAT: result: unsat
sea.program @join {
  %h = seaimp.var "h" [1] : !seaimp.var<bf16>
  %a = seaimp.get %h : !seaimp.var<bf16>
  %b = sea.nondet "b" [2] : bf16
  %c = sea.nondet "c" [3] : i1
  sea.cond_br %c, ^set, ^done
^set:
  seaimp.set %h, %b : !seaimp.var<bf16>
  sea.br ^done
^done:
  %r = seaimp.get %h : !seaimp.var<bf16>
  %ri = sea.bitcast %r : bf16 to i16
  %ai = sea.bitcast %a : bf16 to i16
  %bi = sea.bitcast %b : bf16 to i16
  %ea = sea.icmp eq, %ri, %ai : i16
  %eb = sea.icmp eq, %ri, %bi : i16
  %ok = sea.or %ea, %eb : i1
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
