// RUN: not sea-run %s --program=ctx --missing=error '--input=7@[]=5,8=3' 2>&1 | FileCheck %s --check-prefix=EMPTY
// RUN: sea-run %s --program=ctx --missing=error '--input=7@[]=5,7@[0]=5,7@[1]=5,8=3' | FileCheck %s --check-prefix=EXACT
// RUN: sea-run %s --program=ctx --missing=error '--input=7=5,8=3' | FileCheck %s --check-prefix=EVERY
// RUN: sea-run %s --program=plain --missing=error '--input=7@[]=5' | FileCheck %s --check-prefix=PLAIN
// RUN: not sea-run %s --program=plain '--input=7=5,7=6' 2>&1 | FileCheck %s --check-prefix=DUP
// RUN: not sea-run %s --program=plain '--input=7@[]=5,7@[]=6' 2>&1 | FileCheck %s --check-prefix=DUP
// RUN: sea-run %s --program=plain '--input=7@[]=6,7=5' | FileCheck %s --check-prefix=ORDER

// `<site>@[]=v` is the empty context only; `<site>=v` is every context
// (the empty one too). A site given twice (same context, same cell) is an
// error.
// EMPTY: no input for nondet site 7 ctx [0]
// EXACT: status: halted
// EVERY: status: halted
// PLAIN: status: halted
// RUN: sea-run %s --program=cell --missing=error '--input=9@[]@5=42,9@5=1' | FileCheck %s --check-prefix=CELL
// RUN: not sea-run %s --program=cell '--input=9@[]@5=1,9@[]@5=2' 2>&1 | FileCheck %s --check-prefix=DUP
// ORDER: nondet: site=7 {{.*}}value=6
// ORDER: status: halted
// CELL: memread: site=9 addr=5 width=8 value=42
// DUP: interp.input-duplicate
sea.program @ctx {
  %x = sea.nondet "nd" [7] ctx [0] : i8
  %y = sea.nondet "nd" [7] ctx [1] : i8
  %z = sea.nondet "nd" [8] : i8
  sea.halt
}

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
