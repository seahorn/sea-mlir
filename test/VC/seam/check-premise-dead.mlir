// A premise false on every execution because the firing's store is on a
// path no execution takes. The store b[x | 16] (b has 8 bytes) is in a block
// entered only when x * x == 2, never; the read of c after the join is live.
// The skip of that store for the read (row.store-skip, cmp.diff-base) rests
// on b[x | 16] being in b, which no assignment satisfies. --seam-check fails
// closed: it does not tell a dead path from a live one (a sound dead-path
// filter would need reachability from terms the firing cannot rewrite), so
// both are premise-false, exit 5. A numeral offset out of b (b + 24) stays in
// the existing class, unexpressible ("statically out of bounds"), exit 0.
// RUN: bash -c 'sea-vc %s --lower --seam --seam-check > %t.dead 2>&1; test $? -eq 5'
// RUN: FileCheck %s --check-prefix=PF < %t.dead
// RUN: sed -e 's/%%xx, %%c2/%%x, %%c2/' %s > %t.live.mlir
// RUN: bash -c 'sea-vc %t.live.mlir --lower --seam --seam-check > %t.live 2>&1; test $? -eq 5'
// RUN: FileCheck %s --check-prefix=PF < %t.live
// RUN: sed -e 's/%%o = sea.or %%x, %%c16 : i64/%%o = sea.add %%c16, %%c8 : i64/' %s > %t.num.mlir
// RUN: bash -c 'sea-vc %t.num.mlir --lower --seam --seam-check > %t.num 2>&1; test $? -eq 0'
// RUN: FileCheck %s --check-prefix=NUM < %t.num
//
// PF: {{^}}result: unknown
// PF: seam-check-premise-false: id={{[0-9]+}} rules=row.store-skip,cmp.diff-base premises=A-SEP op=load
// PF: seam-check: {{.*}}unexpressible=0 {{.*}}premise-false=1{{$}}
// NUM: {{^}}result: unsat
// NUM: seam-check-unexpressible: id={{[0-9]+}} rules=row.store-skip,cmp.diff-base why=an access the firing relies on is statically out of bounds
// NUM: seam-check: {{.*}}unexpressible=1 {{.*}}premise-false=0{{$}}
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @dead {
  %z = sea.const 0 : i8
  %m0 = sea.mem.const %z : !m
  %c8 = sea.const 8 : i64
  %c2 = sea.const 2 : i64
  %c16 = sea.const 16 : i64
  %b = sea.malloc %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %c = sea.malloc %c8 align 8 [2] : i64 -> !sea.ptr<64>
  %x = sea.nondet "x" [3] : i64
  %xx = sea.mul %x, %x : i64
  %k = sea.icmp eq, %xx, %c2 : i64
  %o = sea.or %x, %c16 : i64
  %p = sea.ptr.add %b, %o : !sea.ptr<64>, i64
  %v9 = sea.const 9 : i8
  sea.cond_br %k, ^dead, ^live
^dead:
  %m1 = sea.store %m0[%p], %v9 inplace : !m, i8
  sea.br ^join(%m1 : !m)
^live:
  sea.br ^join(%m0 : !m)
^join(%mj : !m):
  %y = sea.load %mj[%c] : !m -> i8
  %ok = sea.icmp eq, %y, %z : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
