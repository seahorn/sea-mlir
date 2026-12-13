// RUN: rm -rf %t && split-file %s %t
// RUN: not sea-opt --sea-erase-mem-ssa %t/erase.mlir 2>&1 | FileCheck %s --check-prefix=ERASE
// RUN: sea-opt --mlir-print-debuginfo --sea-instantiate-assumes='manifest=%t/m.json' %t/inst.mlir -o %t/inst.out.mlir 2>&1 | FileCheck %s --check-prefix=INST
// RUN: FileCheck %s --check-prefix=INSTMAN < %t/m.json
// RUN: not sea-seam-export %t/erase.mlir 2>&1 | FileCheck %s --check-prefix=EXPORT
// The consumers that do not take an arbitrary shadow memory
// (`sea.mem.nondet ... shadow`, docs/design/ShadowMemories.md, section
// 11) refuse it, each with its kind.
// ERASE: a sea.mem.nondet ... shadow root{{.*}}[erase-mem-ssa.unsupported]
// INST: [instances.memory-form]
// INSTMAN: "refusal": "instances.memory-form",
// EXPORT: sea.mem.nondet ... shadow (an arbitrary shadow memory) has no export schema node yet

//--- erase.mlir
!m = !sea.mem<!sea.addr<64>, i8>
sea.program @erase {
  %S0 = sea.mem.nondet "tags" [1] shadow : !m
  %z = sea.const 0 : i64
  %p = sea.addr.from_int %z : i64 to !sea.addr<64>
  %x = sea.load %S0[%p] : !m -> i8
  %c = sea.const 0 : i8
  %ok = sea.icmp eq, %x, %c : i8
  sea.assert %ok
  sea.halt
}

//--- inst.mlir
!k = !sea.mem<!sea.addr<64>, i64, keyed>
sea.program @keyed {
  %T = sea.mem.nondet "T" [0] shadow : !k
  %N = sea.nondet "N" [1] : i64
  %c4 = sea.const 4 : i64
  %all = sea.box.all (%e) = (0) to (%N) {
    %a = sea.addr.from_int %e : i64 to !sea.addr<64>
    %v = sea.load %T[%a] : !k -> i64
    %f = sea.udiv %e, %c4 : i64
    %eq = sea.icmp eq, %v, %f : i64
    sea.yield %eq
  }
  sea.assume %all
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
