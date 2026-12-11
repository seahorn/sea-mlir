// RUN: sea-opt --mlir-print-debuginfo --sea-summarize-loops='strip-markers=true manifest=%t.sum.json' %s -o %t.sum.mlir
// RUN: sea-opt --mlir-print-debuginfo --sea-instantiate-assumes='manifest=%t.json' %t.sum.mlir -o %t.mlir
// RUN: FileCheck %s --check-prefix=MAN < %t.json
// RUN: sea-vc %t.mlir --program=loop --lower | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %t.mlir --program=loop_claim --lower | FileCheck %s --check-prefix=SAT
// Without the instances the claim in the body is not proved.
// RUN: sea-opt --mlir-print-debuginfo --sea-summarize-loops='strip-markers=true manifest=%t.sum2.json' %s -o %t.sum2.mlir
// RUN: not sea-vc %t.sum2.mlir --program=loop --lower 2>&1 | FileCheck %s --check-prefix=REFUSED

// A precondition on the `ins` memory of a summarized loop (use 7 of
// docs/design/LoopWriteRules.md, section 1.2): sea-summarize-loops{strip-
// markers} moves the summarized iteration into the program's region, where
// its loads run once, and sea-instantiate-assumes gives them terms.

// UNSAT: result: unsat
// SAT: validate: {{.*}} mismatches=0
// SAT: result: sat
// REFUSED: [box-all.use-assume]
// MAN: "form": "byte-entries",
// MAN: "pinned": "load",

!k = !sea.mem<!sea.addr<64>, i64, keyed>
!m = !sea.mem<!sea.ptr<64>, i8>

// The loop of use 7: table[i] read in the body of a summarized loop; the
// claim in the body is proved under the precondition, and loop_claim (a
// claim the contract does not give) is a replayed sat.
sea.program @loop {
  %T = sea.mem.nondet "T" [0] : !m
  %c4 = sea.const 4 : i64
  %n = sea.const 4 : i32
  %c16 = sea.const 16 : i64
  %c = sea.alloca %c16 align 4 [1] : i64 -> !sea.ptr<64>
  %all = sea.box.all (%t) = (0) to (%c4) {
    %o = sea.mul %t, %c4 : i64
    %p = sea.ptr.add %c, %o : !sea.ptr<64>, i64
    %v = sea.load %T[%p] : !m -> i32
    %b = sea.const 64 : i32
    %lt = sea.icmp ult, %v, %b : i32
    sea.yield %lt
  }
  sea.assume %all
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) ins(%n, %c, %T : i32, !sea.ptr<64>, !m) exits [^done] {
  ^head(%i: i32 loc("i"), %n_: i32, %c_: !sea.ptr<64>, %T_: !m):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out {sea.block_ids = ["1"]}
  ^body:
    %i64 = sea.sext %i : i32 to i64
    %k4 = sea.const 4 : i64
    %o = sea.mul %i64, %k4 : i64
    %p = sea.ptr.add %c_, %o : !sea.ptr<64>, i64
    %x = sea.load %T_[%p] : !m -> i32
    %b = sea.const 64 : i32
    %ok = sea.icmp ult, %x, %b : i32
    sea.assert %ok
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1 : i32
  ^out:
    sea.loop.exit 0
  } inv {
  ^bb0(%i: i32, %n_: i32, %c_: !sea.ptr<64>, %T_: !m):
    %ok = sea.icmp ule, %i, %n_ : i32
    sea.yield %ok
  }
^done:
  sea.halt
}

sea.program @loop_claim {
  %T = sea.mem.nondet "T" [0] : !m
  %c4 = sea.const 4 : i64
  %n = sea.const 4 : i32
  %c16 = sea.const 16 : i64
  %c = sea.alloca %c16 align 4 [1] : i64 -> !sea.ptr<64>
  %all = sea.box.all (%t) = (0) to (%c4) {
    %o = sea.mul %t, %c4 : i64
    %p = sea.ptr.add %c, %o : !sea.ptr<64>, i64
    %v = sea.load %T[%p] : !m -> i32
    %b = sea.const 64 : i32
    %lt = sea.icmp ult, %v, %b : i32
    sea.yield %lt
  }
  sea.assume %all
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) ins(%n, %c, %T : i32, !sea.ptr<64>, !m) exits [^done] {
  ^head(%i: i32 loc("i"), %n_: i32, %c_: !sea.ptr<64>, %T_: !m):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out {sea.block_ids = ["1"]}
  ^body:
    %i64 = sea.sext %i : i32 to i64
    %k4 = sea.const 4 : i64
    %o = sea.mul %i64, %k4 : i64
    %p = sea.ptr.add %c_, %o : !sea.ptr<64>, i64
    %x = sea.load %T_[%p] : !m -> i32
    %b = sea.const 32 : i32
    %ok = sea.icmp ult, %x, %b : i32
    sea.assert %ok
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1 : i32
  ^out:
    sea.loop.exit 0
  } inv {
  ^bb0(%i: i32, %n_: i32, %c_: !sea.ptr<64>, %T_: !m):
    %ok = sea.icmp ule, %i, %n_ : i32
    sea.yield %ok
  }
^done:
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
