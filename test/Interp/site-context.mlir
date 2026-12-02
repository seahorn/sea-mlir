// RUN: sea-run %s --program=main --input=7=1 | FileCheck %s --check-prefix=ALL
// RUN: sea-run %s --program=main --input=7=1 '--input=7@[1]=2' | FileCheck %s --check-prefix=ONE
// RUN: not sea-run %s --program=both --missing=zero 2>&1 | FileCheck %s --check-prefix=BOTH

// A site with a context (an unrolled copy) reads the value of its (site,
// context): `7=1` gives every context 1, `7@[1]=2` overrides context [1]
// (docs/design/Unroll.md, step 4). A site that has a context and is also
// in a loop of the program has no well-defined context: refused.
// ALL: status: halted
// ONE: nondet: site=7 ctx=[1] {{.*}}value=2
// ONE: status: assert-failed
// BOTH: interp.site-context
sea.program @main {
  %x = sea.nondet "nd" [7] ctx [0] : i32
  %y = sea.nondet "nd" [7] ctx [1] : i32
  %e = sea.icmp eq, %x, %y : i32
  sea.assert %e
  sea.halt
}

sea.program @both {
  sea.br ^h
^h:
  %x = sea.nondet "nd" [7] ctx [0] : i32
  sea.br ^h
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
