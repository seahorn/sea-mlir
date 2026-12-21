// The fuzz trace (FuzzTrace, include/sea/Interp/FuzzTrace.h;
// docs/design/FuzzGuidance.md, section 4): its bucket and flip-distance
// functions against the fuzzer's functions before the trace, and the
// interpreter's trace (RunOptions::fuzzTrace) against its hooks on random
// runs of the programs here and of fuzz-map.mlir: edges and passed
// assumes in first-hit order, bucket counts, the flip distance of the
// last evaluation of each assume's comparison, the path hash
// (unittests/FuzzTrace).
// RUN: sea-fuzz-trace-test %s %S/fuzz-map.mlir | FileCheck %s

// CHECK: functions: checked={{[1-9][0-9]*}}
// CHECK: shapes: checked
// CHECK: checked: @wide runs=64
// CHECK: checked: @cfg runs=64
// CHECK: failures: 0

sea.func @below(%x: i64, %y: i64) -> i1 {
  %c = sea.icmp slt, %x, %y : i64
  sea.return %c : i1
}

// An assume's 64-bit signed comparison evaluated in every iteration of a
// CFG loop (the last evaluation gives the flip distance), a 128-bit one,
// a comparison in a macro body (run as nested ops: no event), and runs
// that stop at the step limit inside the loop.
sea.program @wide {
  %n = sea.nondet "n" [1] : i64
  %w = sea.nondet "w" [2] : i128
  %z = sea.const 0 : i64
  sea.br ^h(%z : i64)
^h(%i: i64):
  %k = sea.const 40 : i64
  %m = sea.urem %n, %k : i64
  %lt = sea.icmp slt, %i, %m : i64
  sea.cond_br %lt, ^body, ^exit
^body:
  %one = sea.const 1 : i64
  %i1 = sea.add %i, %one : i64
  sea.br ^h(%i1 : i64)
^exit:
  %neg = sea.const -5 : i64
  %ge = sea.icmp sge, %i, %neg : i64
  sea.assume %ge
  %b = sea.call @below(%i, %n) : (i64, i64) -> i1
  %t = sea.const 1 : i1
  %nb = sea.xor %b, %t : i1
  %c = sea.const 12345678901234567890123 : i128
  %eq = sea.icmp eq, %w, %c : i128
  %ok = sea.xor %eq, %t : i1
  sea.assume %ok
  %sm = sea.icmp sle, %m, %i : i64
  sea.assume %sm
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
