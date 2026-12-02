// RUN: sea-seam-export %s | %python %S/Inputs/show.py | FileCheck %s

// A source is named by its site and its context (an unrolled copy): the
// two copies of site 2 are two sources with two terms.
// CHECK-DAG: source site=1: nd.1{{(_[0-9]+)?$}}
// CHECK-DAG: source site=2 ctx=[0]: nd.2.0{{(_[0-9]+)?$}}
// CHECK-DAG: source site=2 ctx=[1]: nd.2.1{{(_[0-9]+)?$}}
sea.program @main {
  %a = sea.nondet "nd" [1] : i8
  %x = sea.nondet "nd" [2] ctx [0] : i8
  %y = sea.nondet "nd" [2] ctx [1] : i8
  %s = sea.add %x, %y : i8
  %t = sea.add %s, %a : i8
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
