// RUN: sea-opt --mlir-print-debuginfo --sea-instantiate-assumes='manifest=%t.json' %s -o %t.mlir
// RUN: FileCheck %s --check-prefix=MAN < %t.json
// RUN: FileCheck %s --check-prefix=OUT < %t.mlir
// RUN: sea-vc %t.mlir --program=below --lower | FileCheck %s --check-prefix=UNSAT
// RUN: %if bitwuzla %{ sea-vc %t.mlir --program=below --lower --solver=bitwuzla | FileCheck %s --check-prefix=UNSAT %}
// RUN: sea-vc %t.mlir --program=above --lower | FileCheck %s --check-prefix=SAT

// Instances of a sea.box.all precondition whose body compares an entry,
// read as a float through sea.bitcast, with a float bound
// (docs/design/FloatingPoint.md, "As implemented (passes)";
// docs/design/LoopWriteRules.md, section 5): the witness takes the float
// the body uses (%lim) before the index, as an integer one.

// MAN-LABEL: "above": {
// MAN: "status": "complete",
// MAN-LABEL: "below": {
// MAN: "status": "complete",
// OUT: sea.call @below.pre.b0.witness(%{{.*}}, %{{.*}}) : (f32, i64) -> i32
// UNSAT: result: unsat
// SAT: replay: assert-op: {{.*}}instantiate-assumes.mlir:{{[0-9]+}}:3{{$}}
// SAT: validate: {{.*}} mismatches=0
// SAT: result: sat

!k32 = !sea.mem<!sea.addr<64>, i32, keyed>

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
// every entry below %lim (> 0): the entry read at k < N is below it
sea.program @below {
  %T = sea.mem.nondet "T" [0] : !k32
  %N = sea.nondet "N" [1] : i64
  %lim = sea.nondet "lim" [2] : f32
  %z = sea.const 0.0 : f32
  %pos = sea.fp.cmp ogt, %lim, %z : f32
  sea.assume %pos
  %all = sea.box.all (%t) = (0) to (%N) {
    %a = sea.addr.from_int %t : i64 to !sea.addr<64>
    %v = sea.load %T[%a] : !k32 -> i32
    %f = sea.bitcast %v : i32 to f32
    %lt = sea.fp.cmp olt, %f, %lim : f32
    sea.yield %lt
  }
  sea.assume %all
  %k = sea.nondet "k" [3] : i64
  %in = sea.icmp ult, %k, %N : i64
  sea.assume %in
  %ka = sea.addr.from_int %k : i64 to !sea.addr<64>
  %e = sea.load %T[%ka] : !k32 -> i32
  %ef = sea.bitcast %e : i32 to f32
  %ok = sea.fp.cmp olt, %ef, %lim : f32
  sea.assert %ok
  sea.halt
}
sea.func @below.pre.b0.witness(%lim: f32, %t: i64) -> i32 {
  %z = sea.const 0 : i32
  sea.return %z : i32
}

// the same claim with the bound halved: not implied
sea.program @above {
  %T = sea.mem.nondet "T" [0] : !k32
  %N = sea.nondet "N" [1] : i64
  %lim = sea.nondet "lim" [2] : f32
  %z = sea.const 0.0 : f32
  %pos = sea.fp.cmp ogt, %lim, %z : f32
  sea.assume %pos
  %all = sea.box.all (%t) = (0) to (%N) {
    %a = sea.addr.from_int %t : i64 to !sea.addr<64>
    %v = sea.load %T[%a] : !k32 -> i32
    %f = sea.bitcast %v : i32 to f32
    %lt = sea.fp.cmp olt, %f, %lim : f32
    sea.yield %lt
  }
  sea.assume %all
  %k = sea.nondet "k" [3] : i64
  %in = sea.icmp ult, %k, %N : i64
  sea.assume %in
  %ka = sea.addr.from_int %k : i64 to !sea.addr<64>
  %e = sea.load %T[%ka] : !k32 -> i32
  %ef = sea.bitcast %e : i32 to f32
  %h = sea.const 0.5 : f32
  %half = sea.fp.mul to_nearest_even %lim, %h : f32
  %ok = sea.fp.cmp olt, %ef, %half : f32
  sea.assert %ok
  sea.halt
}
sea.func @above.pre.b0.witness(%lim: f32, %t: i64) -> i32 {
  %z = sea.const 0 : i32
  sea.return %z : i32
}
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
