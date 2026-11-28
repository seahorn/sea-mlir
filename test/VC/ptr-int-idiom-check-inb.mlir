// RUN: sea-vc %s --lower --seam --ackermannize=off --check-inb 2>&1 | FileCheck %s --check-prefix=OFF
// RUN: sea-vc %s --lower --seam --ackermannize=off --check-inb --ptr-int-idiom 2>&1 | FileCheck %s --check-prefix=ON
// RUN: rm -rf %t.d
// RUN: sea-vc %s --lower --seam --ackermannize=off --check-inb --ptr-int-idiom --check-inb-dir=%t.d > /dev/null
// RUN: FileCheck %s --check-prefix=PART --input-file=%t.d/part-0.jsonl

// The memory-safety job through a pointer select written through integers
// (the mask form of aws byte_buf.c): the load runs only when q is p.
// Without --ptr-int-idiom q has an object of size 0 and its bounds check
// fails. With it q is select(b, p, null): the check holds, and the
// discharge names the assumption it rests on.
// OFF: check-inb.size0-object
// OFF: result: sat
// ON: check-inb.discharges: {{.*}}under={{.*}}ptrint-provenance
// ON: result: unsat
// A part is lowered already and does not rerun the pass: it reports the count
// it inherits (not select=0 mask=0).
// PART: "assume.ptrint-provenance","select":0,"mask":1
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @main {
  %m0 = sea.mem.nondet "m" [0] : !m
  %n = sea.const 8 : i64
  %p = sea.alloca %n align 8 [1] : i64 -> !sea.ptr<64>
  %b = sea.nondet "b" [2] : i1
  %mk = sea.sext %b : i1 to i64
  %a = sea.ptr.to_int %p : !sea.ptr<64> to i64
  %x = sea.and %mk, %a : i64
  %q = sea.ptr.from_int %x : i64 to !sea.ptr<64>
  sea.cond_br %b, ^ld, ^out
^ld:
  %v = sea.load %m0[%q] : !m -> i8
  sea.br ^out
^out:
  %t = sea.const 1 : i1
  sea.assert %t
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
