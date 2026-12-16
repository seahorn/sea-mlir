// RUN: sea-vc %s --lower --split-asserts > %t.out 2>&1 || true
// RUN: FileCheck %s --check-prefix=SPLIT < %t.out

// The jobs that run each part in a module of its own (--split-asserts
// here; --check-inb and the cut queries of --unroll alike) give the part
// the module's sea.fp_env: the part's FP ops verify (no fp.env-missing) and
// reach the encoding (the exit status is the encoding's: not pinned).
// SPLIT-NOT: fp.env-missing
// SPLIT: split-asserts.parts: total=2

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
  sea.program @p {
    %m0 = sea.mem.nondet "m" [0] : !sea.mem<!sea.ptr<64>, i8>
    %n = sea.const 4 : i64
    %q = sea.alloca %n align 4 [1] : i64 -> !sea.ptr<64>
    %w = sea.load %m0[%q] : !sea.mem<!sea.ptr<64>, i8> -> i32
    %a = sea.bitcast %w : i32 to f32
    %one = sea.const 1.0 : f32
    %c = sea.fp.cmp oge, %a, %one : f32
    sea.assert %c
    %d = sea.fp.cmp olt, %a, %one : f32
    sea.assert %d
    sea.halt
  }
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
