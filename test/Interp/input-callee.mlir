// A saved run (nondet: lines with callee=) replayed by --input-file on
// another program: by site number (default), a line whose callee is not the
// site's is warned interp.input-callee-mismatch and its value still used;
// --input-match=callee takes the site its callee names instead.
// RUN: rm -rf %t && mkdir %t
// RUN: sea-run %s --program=a --input=0=1,1=2,2=3 > %t/run-a.txt
// RUN: sea-run %s --program=a --input-file=%t/run-a.txt 2>&1 | FileCheck %s --check-prefix=SAME
// SAME-NOT: interp.input-callee-mismatch
// SAME: status: halted
// RUN: sea-run %s --program=b --input-file=%t/run-a.txt --log=warn.interp.input-callee-mismatch:2 2>&1 | FileCheck %s --check-prefix=MISMATCH
// MISMATCH-DAG: run-a.txt:2: site=0 callee=pick, the program's site 0 is callee=f1.j {{.*}}interp.input-callee-mismatch
// MISMATCH-DAG: run-a.txt:3: site=1 callee=f0.i, the program's site 1 is callee=pick
// MISMATCH-DAG: run-a.txt:4: site=2 callee=f1.j, the program's site 2 is callee=f0.i
// MISMATCH-DAG: nondet: site=0 callee=f1.j width=64 value=1 origin=input
// A site the program does not have.
// RUN: printf 'nondet: site=9 callee=pick width=64 value=4 origin=input\n' > %t/nine.txt
// RUN: sea-run %s --program=b --input-file=%t/nine.txt --missing=zero 2>&1 | FileCheck %s --check-prefix=NOSITE
// NOSITE: nine.txt:1: site=9 callee=pick, the program has no value site 9
// RUN: sea-run %s --program=b --input-file=%t/run-a.txt --input-match=callee 2>&1 | FileCheck %s --check-prefix=CALLEE
// CALLEE-NOT: interp.input-callee-mismatch
// CALLEE-DAG: nondet: site=0 callee=f1.j width=64 value=3 origin=input
// CALLEE-DAG: nondet: site=1 callee=pick width=64 value=1 origin=input
// CALLEE-DAG: nondet: site=2 callee=f0.i width=64 value=2 origin=input
// By callee: an ambiguous callee, a line without callee=, a memread line,
// and two sites of the run's program onto one site here are errors.
// RUN: printf 'nondet: site=0 callee=nd width=64 value=4 origin=input\n' > %t/nd.txt
// RUN: not sea-run %s --program=c --input-file=%t/nd.txt --input-match=callee 2>&1 | FileCheck %s --check-prefix=AMBIG
// AMBIG: nd.txt:1: 'nondet: {{.*}}', 'nd' is the callee of 2 value sites: 0, 1; give the site number
// RUN: printf 'nondet: site=0 value=4\n' > %t/nocallee.txt
// RUN: not sea-run %s --program=b --input-file=%t/nocallee.txt --input-match=callee 2>&1 | FileCheck %s --check-prefix=NOCALLEE
// NOCALLEE: matching by callee needs callee=<f>
// RUN: printf 'memread: site=0 addr=5 width=8 value=4 origin=input\n' > %t/mem.txt
// RUN: not sea-run %s --program=b --input-file=%t/mem.txt --input-match=callee 2>&1 | FileCheck %s --check-prefix=MEM
// MEM: a memread line has no callee: matching by callee takes nondet lines only
// RUN: printf 'nondet: site=3 callee=pick width=64 value=4\nnondet: site=4 callee=pick width=64 value=5\n' > %t/two.txt
// RUN: not sea-run %s --program=b --input-file=%t/two.txt --input-match=callee 2>&1 | FileCheck %s --check-prefix=TWO
// TWO: callee 'pick' is at sites 3 and 4 of the run's program; one site here (1)
// RUN: not sea-run %s --program=b --input-match=callee 2>&1 | FileCheck %s --check-prefix=NOFILE
// NOFILE: --input-match applies to --input-file
// The seeds of --fuzz (--corpus) are checked too.
// RUN: sea-run %s --program=b --fuzz=1 --corpus=%t/run-a.txt 2>&1 | FileCheck %s --check-prefix=SEED
// SEED: interp.input-callee-mismatch
sea.program @a {
  %p = sea.nondet "pick" [0] : i64
  %i = sea.nondet "f0.i" [1] : i64
  %j = sea.nondet "f1.j" [2] : i64
  sea.halt
}

sea.program @b {
  %j = sea.nondet "f1.j" [0] : i64
  %p = sea.nondet "pick" [1] : i64
  %i = sea.nondet "f0.i" [2] : i64
  sea.halt
}

sea.program @c {
  %a = sea.nondet "nd" [0] : i64
  %b = sea.nondet "nd" [1] : i64
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
