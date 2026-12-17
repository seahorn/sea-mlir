// A precondition box located by a name only (loc("tbl")): sea-opt reads
// it with the box's position in the file, as sea-vc does
// (docs/reference/output-formats.md, "Locations"), so its
// sea.instances.witness assert has that position in the manifest and in
// sea-vc's records alike, as the loop rules' asserts do
// (docs/design/LoopWriteRules.md, 5.6; summarize's obligationLoc).
// RUN: sea-opt --mlir-print-debuginfo --sea-instantiate-assumes='manifest=%t.json' %s -o %t.mlir
// RUN: FileCheck %s --check-prefix=MAN < %t.json
// RUN: sea-vc %t.mlir --lower --split-asserts | FileCheck %s --check-prefix=VC

// MAN:      "at": "{{.*}}instantiate-assumes-name-locs.mlir:[[#@LINE+14]]:10",
// MAN-NEXT: "at_name": "sea.instances.witness",
// MAN-NEXT: "role": "witness"
// VC: split-asserts.part: {{[0-9]+}} at={{.*}}instantiate-assumes-name-locs.mlir:[[#@LINE+11]]:10 name=sea.instances.witness {{.*}}result=unsat

!k32 = !sea.mem<!sea.addr<64>, i32, keyed>

sea.program @p {
  %T = sea.mem.nondet "T" [0] : !k32
  %N = sea.nondet "N" [1] : i64
  %lim = sea.nondet "lim" [2] : i32
  %z = sea.const 0 : i32
  %pos = sea.icmp ugt, %lim, %z : i32
  sea.assume %pos
  %all = sea.box.all (%t) = (0) to (%N) {
    %a = sea.addr.from_int %t : i64 to !sea.addr<64>
    %v = sea.load %T[%a] : !k32 -> i32
    %lt = sea.icmp ult, %v, %lim : i32
    sea.yield %lt
  } loc("tbl")
  sea.assume %all
  %j = sea.nondet "j" [3] : i64
  %in = sea.icmp ult, %j, %N : i64
  sea.assume %in
  %aj = sea.addr.from_int %j : i64 to !sea.addr<64>
  %vj = sea.load %T[%aj] : !k32 -> i32
  %ok = sea.icmp ult, %vj, %lim : i32
  sea.assert %ok
  sea.halt
}
sea.func @p.pre.tbl.witness(%lim: i32, %t: i64) -> i32 {
  %z = sea.const 0 : i32
  sea.return %z : i32
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
