// RUN: sea-opt --mlir-print-debuginfo --sea-instantiate-assumes='manifest=%t.json' %s -o /dev/null
// RUN: FileCheck %s < %t.json

// The entries a load of L bytes touches are covered by the pass's offsets J
// only where the straddle fact is checked: entries of w <= 8 bytes, loads
// of L <= 16 bytes (utils/check-straddle-lemmas.py; docs/design/
// LoopWriteRules.md, 5.6). Outside that table the load keeps its terms
// and the assumption is labelled incomplete, straddle-unchecked: a load of
// 32 bytes from i32 entries, and a load from i128 entries (w = 16). The
// table's corner (w = 8, L = 16) is in it.

// The table's corner, i64 entries (w = 8) and a load of 16 bytes:
// complete, J = {0, 8, 15}.
// CHECK-LABEL: "edge_in_table": {
// CHECK: "reasons": [],
// CHECK: "status": "complete",
// CHECK: "part": 0,
// CHECK: "part": 8,
// CHECK: "part": 15,
// CHECK-NOT: "part":
// CHECK-LABEL: "in_table": {
// CHECK: "reasons": [],
// CHECK-NEXT: "rests_on": [
// CHECK: "status": "complete",
// The 8-byte load's offsets J = {0, 4, 7}, as utils/gen-straddle-lemmas.py
// states them for w = 4, L = 8 (test/VC/straddle-lemmas.test).
// CHECK: "part": 0,
// CHECK: "part": 4,
// CHECK: "part": 7,
// CHECK-NOT: "part":
// CHECK-LABEL: "wide_entry": {
// CHECK: "reasons": [
// CHECK-NEXT: "straddle-unchecked"
// CHECK-NEXT: ],
// CHECK: "status": "incomplete",
// CHECK-LABEL: "wide_load": {
// CHECK: "reasons": [
// CHECK-NEXT: "straddle-unchecked"
// CHECK-NEXT: ],
// CHECK: "status": "incomplete",

!m = !sea.mem<!sea.ptr<64>, i8>

// i32 entries, a load of 8 bytes: in the table, complete.
sea.program @in_table {
  %T = sea.mem.nondet "T" [0] : !m
  %c4 = sea.const 4 : i64
  %c64 = sea.const 64 : i64
  %c = sea.alloca %c64 align 4 [1] : i64 -> !sea.ptr<64>
  %N = sea.const 16 : i64
  %all = sea.box.all (%t) = (0) to (%N) {
    %o = sea.mul %t, %c4 : i64
    %p = sea.ptr.add %c, %o : !sea.ptr<64>, i64
    %v = sea.load %T[%p] : !m -> i32
    %b = sea.const 64 : i32
    %lt = sea.icmp ult, %v, %b : i32
    sea.yield %lt
  } loc("table")
  sea.assume %all
  %j = sea.nondet "j" [2] : i64
  %pj = sea.ptr.add %c, %j : !sea.ptr<64>, i64
  %x = sea.load %T[%pj] : !m -> i64
  %z = sea.const 0 : i64
  %ok = sea.icmp uge, %x, %z : i64
  sea.assert %ok
  sea.halt
}
sea.func @in_table.pre.table.witness(%t: i64) -> i32 {
  %z = sea.const 0 : i32
  sea.return %z : i32
}

// i64 entries, a load of 16 bytes: the table's corner, complete.
sea.program @edge_in_table {
  %T = sea.mem.nondet "T" [0] : !m
  %c8 = sea.const 8 : i64
  %c256 = sea.const 256 : i64
  %c = sea.alloca %c256 align 8 [1] : i64 -> !sea.ptr<64>
  %N = sea.const 32 : i64
  %all = sea.box.all (%t) = (0) to (%N) {
    %o = sea.mul %t, %c8 : i64
    %p = sea.ptr.add %c, %o : !sea.ptr<64>, i64
    %v = sea.load %T[%p] : !m -> i64
    %b = sea.const 64 : i64
    %lt = sea.icmp ult, %v, %b : i64
    sea.yield %lt
  } loc("table")
  sea.assume %all
  %j = sea.nondet "j" [2] : i64
  %pj = sea.ptr.add %c, %j : !sea.ptr<64>, i64
  %x = sea.load %T[%pj] : !m -> i128
  %z = sea.const 0 : i128
  %ok = sea.icmp uge, %x, %z : i128
  sea.assert %ok
  sea.halt
}
sea.func @edge_in_table.pre.table.witness(%t: i64) -> i64 {
  %z = sea.const 0 : i64
  sea.return %z : i64
}

// i32 entries, a load of 32 bytes: outside the table.
sea.program @wide_load {
  %T = sea.mem.nondet "T" [0] : !m
  %c4 = sea.const 4 : i64
  %c64 = sea.const 64 : i64
  %c = sea.alloca %c64 align 4 [1] : i64 -> !sea.ptr<64>
  %N = sea.const 16 : i64
  %all = sea.box.all (%t) = (0) to (%N) {
    %o = sea.mul %t, %c4 : i64
    %p = sea.ptr.add %c, %o : !sea.ptr<64>, i64
    %v = sea.load %T[%p] : !m -> i32
    %b = sea.const 64 : i32
    %lt = sea.icmp ult, %v, %b : i32
    sea.yield %lt
  } loc("table")
  sea.assume %all
  %j = sea.nondet "j" [2] : i64
  %pj = sea.ptr.add %c, %j : !sea.ptr<64>, i64
  %x = sea.load %T[%pj] : !m -> i256
  %z = sea.const 0 : i256
  %ok = sea.icmp uge, %x, %z : i256
  sea.assert %ok
  sea.halt
}
sea.func @wide_load.pre.table.witness(%t: i64) -> i32 {
  %z = sea.const 0 : i32
  sea.return %z : i32
}

// i128 entries (w = 16), a load of 1 byte: outside the table.
sea.program @wide_entry {
  %T = sea.mem.nondet "T" [0] : !m
  %c16 = sea.const 16 : i64
  %c256 = sea.const 256 : i64
  %c = sea.alloca %c256 align 16 [1] : i64 -> !sea.ptr<64>
  %N = sea.const 16 : i64
  %all = sea.box.all (%t) = (0) to (%N) {
    %o = sea.mul %t, %c16 : i64
    %p = sea.ptr.add %c, %o : !sea.ptr<64>, i64
    %v = sea.load %T[%p] : !m -> i128
    %b = sea.const 64 : i128
    %lt = sea.icmp ult, %v, %b : i128
    sea.yield %lt
  } loc("table")
  sea.assume %all
  %j = sea.nondet "j" [2] : i64
  %pj = sea.ptr.add %c, %j : !sea.ptr<64>, i64
  %x = sea.load %T[%pj] : !m -> i8
  %z = sea.const 0 : i8
  %ok = sea.icmp uge, %x, %z : i8
  sea.assert %ok
  sea.halt
}
sea.func @wide_entry.pre.table.witness(%t: i64) -> i128 {
  %z = sea.const 0 : i128
  sea.return %z : i128
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
