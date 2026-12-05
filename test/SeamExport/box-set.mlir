// sea-seam-export refuses a sea.box.set: its SeaM term, mgen, has no
// schema node yet (docs/design/BoxSet.md, stage 4; docs/SeamExport.md).
// RUN: not sea-seam-export %s --lane=seam-inb0 2>&1 | FileCheck %s
// CHECK: sea.box.set (the SeaM term mgen) has no export schema node yet
sea.program @main {
  %zero = sea.const 0 : i8
  %m0 = sea.mem.const %zero : !sea.mem<!sea.addr<8>, i8>
  %s = sea.segment "s" base 8 : i8 size 8 : i8 align 1 kind "stack" : !sea.addr<8>
  %n = sea.const 4 : i64
  %m1 = sea.box.set %m0[%s] (%t) = 0 to %n {
    %v = sea.trunc %t : i64 to i8
    sea.yield %v : i8
  } inplace : !sea.mem<!sea.addr<8>, i8>
  %r = sea.load %m1[%s] : !sea.mem<!sea.addr<8>, i8> -> i8
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
