// sea-vc --reach-corpus checks the callee= of a saved run's nondet: lines
// against the program its runs are on, as sea-run --input-file does: a line
// whose callee is not the site's is warned interp.input-callee-mismatch
// (the value is still used by site number).
// RUN: rm -rf %t && mkdir %t
// RUN: printf 'nondet: site=0 callee=pick width=64 value=1\nnondet: site=1 callee=x width=64 value=7\n' > %t/other.txt
// RUN: sea-vc %s --lower --reach --reach-corpus=%t/other.txt 2>&1 | FileCheck %s --check-prefix=MISMATCH
// MISMATCH: other.txt:1: site=0 callee=pick, the program's site 0 is callee=x {{.*}}interp.input-callee-mismatch
// RUN: printf 'nondet: site=0 callee=x width=64 value=7\n' > %t/same.txt
// RUN: sea-vc %s --lower --reach --reach-corpus=%t/same.txt 2>&1 | FileCheck %s --check-prefix=SAME
// SAME-NOT: interp.input-callee-mismatch
// SAME: reach.summary:
sea.program @main {
  %x = sea.nondet "x" [0] : i64
  %c7 = sea.const 7 : i64
  %ok = sea.icmp ne, %x, %c7 : i64
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
