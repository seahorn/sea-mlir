// A sea-vc --lower counterexample replayed by sea-run --input-file on the
// abstract input program: sea-vc ran the placed program, so its memread
// lines key a cell by address (addr=<n>) and name its object
// (obj=&<o>[<i>]). For a memory this program keeps abstract (cells
// <object>+<offset>) the record is keyed by obj=; a record that cannot be
// keyed so (no obj=, a cell width that differs) is an error naming the
// cause and the two ways out.

// RUN: rm -rf %t && mkdir %t
// RUN: sea-vc %s --program=main --lower --print-lowered=%t/low.mlir > %t/cex.txt
// RUN: sea-run %s --program=main --input-file=%t/cex.txt | FileCheck %s --check-prefix=ABS
// RUN: sea-run %t/low.mlir --program=main --input-file=%t/cex.txt | FileCheck %s --check-prefix=LOW
// The record as sea-vc prints it, and a status that holds only on 42.
// ABS: memread: site=0 addr=heap.1+0 width=8 value=42 origin=input
// ABS: status: assert-failed
// The placed program keys the same records by address, as before.
// LOW: memread: site=0 addr={{[0-9]+}} width=8 value=42 origin=input
// LOW: status: assert-failed

// RUN: printf 'memread: site=0 addr=134512640 width=8 value=42\n' > %t/noobj.txt
// RUN: not sea-run %s --program=main --input-file=%t/noobj.txt 2>&1 | FileCheck %s --check-prefix=NOOBJ
// NOOBJ: bad corpus line {{.*}}noobj.txt:1: {{.*}}, a read at a placed address (addr=) in no object (no obj=); memory site 0 of this program is abstract (cells <object>+<offset>): run the program sea-vc encoded (sea-vc --lower --print-lowered=<file>) or sea-vc --replay-original

// RUN: printf 'memread: site=0 addr=134512640 width=64 value=42 obj=&heap.1[0]\n' > %t/wide.txt
// RUN: not sea-run %s --program=main --input-file=%t/wide.txt 2>&1 | FileCheck %s --check-prefix=WIDE
// WIDE: wide.txt:1: {{.*}}, width=64 is not the memory's cell width 8 (sea-vc --widen-memory?); memory site 0 of this program is abstract

// RUN: printf 'memread: site=0 addr=134512640 width=8 value=42 obj=heap.1+0\n' > %t/badobj.txt
// RUN: not sea-run %s --program=main --input-file=%t/badobj.txt 2>&1 | FileCheck %s --check-prefix=BADOBJ
// BADOBJ: badobj.txt:1: {{.*}}, obj=heap.1+0 is not &<object>[<i>]; memory site 0

// The same refusal for a --corpus seed file (a directory of seeds).
// RUN: mkdir %t/seeds && cp %t/noobj.txt %t/seeds/s.txt
// RUN: not sea-run %s --program=main --fuzz=5 --corpus=%t/seeds 2>&1 | FileCheck %s --check-prefix=CORPUS
// CORPUS: bad corpus line {{.*}}s.txt:1: {{.*}}, a read at a placed address (addr=) in no object (no obj=)

// A cell the lowering reads at another site (a memhavoc of a fresh object
// is dropped: the read is of site 0, the abstract program's of site 2):
// the run stops, and the error names the placed records.
// RUN: sea-vc %s --program=havoc --lower > %t/havoc.txt
// RUN: not sea-run %s --program=havoc --input-file=%t/havoc.txt 2>&1 | FileCheck %s --check-prefix=HAVOC
// HAVOC: no input for cell heap.1+0 of memory site 2; --input-file keyed 1 memread records of a placed run (sea-vc --lower) by their obj={{.*}}--replay-original

!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @main {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c4 = sea.const 4 : i64
  %p = sea.malloc %c4 align 4 [1] : i64 -> !sea.ptr<64>
  %x = sea.load %m0[%p] : !m -> i8
  %k = sea.const 42 : i8
  %is = sea.icmp eq, %x, %k : i8
  sea.assume %is
  %ok = sea.icmp ne, %x, %k : i8
  sea.assert %ok
  sea.halt
}

sea.program @havoc {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c4 = sea.const 4 : i64
  %p = sea.malloc %c4 align 4 [1] : i64 -> !sea.ptr<64>
  %m1 = sea.memhavoc %m0[%p], %c4 [2] inplace : !m
  %x = sea.load %m1[%p] : !m -> i8
  %k = sea.const 9 : i8
  %ok = sea.icmp ne, %x, %k : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
