// requires left out of a sea.lemma is the constant true (docs/design/Lemmas.md):
// a module that leaves it out lowers as the one that writes it, for a
// theorem (the application asserts true and assumes ensures; the
// obligation assumes true) and an axiom (one assume of the implication,
// no assert), in both modes of sea-lower-lemmas, and checks the same.
// RUN: rm -rf %t && split-file %s %t
// RUN: sea-opt %t/absent.mlir --sea-lower-lemmas -o %t/absent.low.mlir
// RUN: sea-opt %t/written.mlir --sea-lower-lemmas -o %t/written.low.mlir
// RUN: diff %t/absent.low.mlir %t/written.low.mlir
// RUN: sea-opt %t/absent.mlir --sea-lower-lemmas=mode=assume-implication -o %t/absent.imp.mlir
// RUN: sea-opt %t/written.mlir --sea-lower-lemmas=mode=assume-implication -o %t/written.imp.mlir
// RUN: diff %t/absent.imp.mlir %t/written.imp.mlir
// RUN: FileCheck %s < %t/absent.low.mlir
// CHECK-NOT: sea.lemma @
// CHECK-LABEL: sea.program @main
// CHECK: sea.assume {{.*}} {sea.axiom = "g_pos"}
// RUN: sea-vc --lower %t/absent.mlir | FileCheck %s --check-prefix=VC
// RUN: sea-vc --lower %t/written.mlir | FileCheck %s --check-prefix=VC
// VC: lemmas: count=2 applies=2 axioms=1 instances=1
// VC: uf.axiom: g_pos instances=1 check=none
// VC: result: unsat

//--- absent.mlir
sea.func private @g(i8) -> i8 attributes {sea.uf}
sea.lemma @g_pos axiom ensures {
^bb0(%x: i8):
  %r = sea.call @g(%x) : (i8) -> i8
  %z = sea.const 0 : i8
  %ok = sea.icmp ne, %r, %z : i8
  sea.yield %ok
}
sea.lemma @mask body {
^bb0(%x: i8):
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %m = sea.const 15 : i8
  %a = sea.and %x, %m : i8
  %ok = sea.icmp ule, %a, %m : i8
  sea.yield %ok
}
sea.program @main {
  %x = sea.nondet "x" [0] : i8
  %r = sea.call @g(%x) : (i8) -> i8
  sea.apply @g_pos(%x : i8)
  sea.apply @mask(%r : i8)
  %z = sea.const 0 : i8
  %nz = sea.icmp ne, %r, %z : i8
  %m = sea.const 15 : i8
  %a = sea.and %r, %m : i8
  %le = sea.icmp ule, %a, %m : i8
  %ok = sea.and %nz, %le : i1
  sea.assert %ok
  sea.halt
}

//--- written.mlir
sea.func private @g(i8) -> i8 attributes {sea.uf}
sea.lemma @g_pos axiom requires {
^bb0(%x: i8):
  %t = sea.const 1 : i1
  sea.yield %t
} ensures {
^bb0(%x: i8):
  %r = sea.call @g(%x) : (i8) -> i8
  %z = sea.const 0 : i8
  %ok = sea.icmp ne, %r, %z : i8
  sea.yield %ok
}
sea.lemma @mask requires {
^bb0(%x: i8):
  %t = sea.const 1 : i1
  sea.yield %t
} body {
^bb0(%x: i8):
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %m = sea.const 15 : i8
  %a = sea.and %x, %m : i8
  %ok = sea.icmp ule, %a, %m : i8
  sea.yield %ok
}
sea.program @main {
  %x = sea.nondet "x" [0] : i8
  %r = sea.call @g(%x) : (i8) -> i8
  sea.apply @g_pos(%x : i8)
  sea.apply @mask(%r : i8)
  %z = sea.const 0 : i8
  %nz = sea.icmp ne, %r, %z : i8
  %m = sea.const 15 : i8
  %a = sea.and %r, %m : i8
  %le = sea.icmp ule, %a, %m : i8
  %ok = sea.and %nz, %le : i1
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
