// RUN: rm -rf %t && mkdir %t
// RUN: printf '7=5\n7=6\n' > %t/dup.txt
// RUN: printf '7@[]=5\n7@[]=6\n' > %t/dupctx.txt
// RUN: printf '9@[]@5=1\n9@[]@5=2\n' > %t/dupcell.txt
// RUN: printf '7=5\n' > %t/one.txt
// RUN: printf '7@[]=5\n7=6\n' > %t/diffkey.txt
// RUN: printf '7=9\nnondet: site=7 value=3\n' > %t/handrec.txt
// RUN: printf 'nondet: site=7 value=5\nnondet: site=7 value=6\n' > %t/rec.txt
// RUN: not sea-run %s --program=plain --input-file=%t/dup.txt 2>&1 | FileCheck %s --check-prefix=DUP
// RUN: not sea-run %s --program=plain --input-file=%t/dupctx.txt 2>&1 | FileCheck %s --check-prefix=DUP
// RUN: not sea-run %s --program=cell --input-file=%t/dupcell.txt 2>&1 | FileCheck %s --check-prefix=DUP
// RUN: not sea-run %s --program=plain --input-file=%t/one.txt --input=7=6 2>&1 | FileCheck %s --check-prefix=CROSS
// RUN: not sea-run %s --program=plain --input-file=%t/rec.txt --input=7=1 2>&1 | FileCheck %s --check-prefix=CROSS
// RUN: not sea-run %s --program=plain --input-file=%t/handrec.txt 2>&1 | FileCheck %s --check-prefix=DUP
// RUN: not sea-run %s --program=plain --input-file=%t/dupctx.txt 2>&1 | FileCheck %s --check-prefix=KEY
// RUN: sea-run %s --program=plain --input-file=%t/one.txt --input=8=6 | FileCheck %s --check-prefix=OK
// RUN: sea-run %s --program=plain --input-file=%t/diffkey.txt | FileCheck %s --check-prefix=OK
// RUN: sea-run %s --program=plain --input-file=%t/rec.txt | FileCheck %s --check-prefix=REC

// A site (same context, same cell) given twice in one --input-file, or in
// --input-file and --input, is an error; a saved run's records are exempt.
// DUP: interp.input-duplicate
// CROSS: '7' is given in --input-file and in --input{{.*}}interp.input-duplicate
// KEY: '7@[]' twice
// OK: status: halted
// REC: value=6
sea.program @plain {
  %x = sea.nondet "nd" [7] : i8
  sea.halt
}

!m8 = !sea.mem<!sea.addr<8>, i8>
sea.program @cell {
  %m0 = sea.mem.nondet "m" [9] : !m8
  %c5 = sea.const 5 : i8
  %a = sea.addr.from_int %c5 : i8 to !sea.addr<8>
  %x = sea.load %m0[%a] : !m8 -> i8
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
