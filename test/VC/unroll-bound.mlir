// RUN: sea-vc --lower --unroll=4 --program=cover %s | FileCheck %s --check-prefix=FULL
// RUN: sea-vc --lower --unroll=3 --program=cover %s | FileCheck %s --check-prefix=CUT
// RUN: not sea-vc --unroll=4 --program=cover %s 2>&1 | FileCheck %s --check-prefix=NOLOWER
// RUN: not sea-vc --lower --program=cover %s 2>&1 | FileCheck %s --check-prefix=LOOP
// RUN: not sea-vc --lower --unroll=4 --program=irreducible %s 2>&1 | FileCheck %s --check-prefix=IRRED

// sea-vc --unroll=k (sea-lcssa, sea-unroll, then the VC lowering, whose
// BMC form check the unrolled program passes). The bound counts head
// executions: the body runs up to 3 times, so the head runs up to 4 times.
// At bound 4 every execution is covered and the failure after the loop is
// found (and replays); at bound 3 the run that needs the fourth head
// execution reaches the cut, which is assumed unreachable, so it is
// missed: the answer holds within the bound only.
// FULL: unroll: bound=4 copies={{[0-9]+}} cuts=1 loops=1
// FULL: replay: assert-failed
// FULL: result: sat
// CUT: unroll: bound=3
// CUT: assume.unroll-bound: cuts=1 bound=3
// CUT: result: unsat
// NOLOWER: --unroll needs --lower
// LOOP: the program has a loop
// --program: only the selected program is unrolled (@irreducible, which
// sea-unroll refuses, is left alone when @cover is checked).
// IRRED: [unroll.irreducible]
sea.program @cover {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %n = sea.nondet "n" [0] : i32
  %max = sea.const 3 : i32
  %le = sea.icmp ule, %n, %max : i32
  sea.assume %le
  sea.br ^h(%z : i32)
^h(%i: i32):
  %c = sea.icmp ult, %i, %n : i32
  sea.cond_br %c, ^body, ^exit
^body:
  %j = sea.add %i, %one : i32
  sea.br ^h(%j : i32)
^exit:
  %ne = sea.icmp ne, %i, %max : i32
  sea.assert %ne
  sea.halt
}

sea.program @irreducible {
  %c = sea.nondet "c" [0] : i1
  sea.cond_br %c, ^a, ^b
^a:
  sea.br ^b
^b:
  sea.br ^a
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
