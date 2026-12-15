// RUN: sea-opt %s --sea-lower-box-all="expand-max=0 witness=true" | FileCheck %s
// RUN: sea-opt %s --sea-lower-box-all="expand-max=0 witness=true" --sea-merge-witnesses | not sea-opt --sea-split-asserts 2>&1 | FileCheck %s --check-prefix=SPLIT
// sea-lower-box-all{witness}: the bound goes into the claim, or(t outside
// the box, body(t)), no assume and no guard block; the index nondet is
// marked sea.witness (docs/design/WitnessMerge.md, "Witness form"). A
// merged program is no input of sea-split-asserts (its parts would assume
// asserts that read the merged witness).
// SPLIT: Error: {{.*}}[split-asserts.merged-witnesses]

// A box whose bound may be empty: also ub <=u lo in the claim.
// CHECK-LABEL: sea.program @sym
// CHECK-SAME: guarded = 0 : i64
// CHECK-SAME: witness = 2 : i64
// CHECK-NOT: sea.assume
// CHECK-NOT: sea.cond_br
// CHECK: %[[T:.*]] = sea.nondet "box.all.eq.0" [{{[0-9]+}}] {sea.witness} : i64
// CHECK: sea.icmp ule, %{{.*}}, %{{.*}} : i64
// CHECK: sea.icmp uge, %[[T]], %{{.*}} : i64
// CHECK: sea.ptr.add %{{.*}}, %[[T]]
// CHECK: %[[V:.*]] = sea.or
// CHECK: sea.assert %[[V]]
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @sym {
  %c8 = sea.const 8 : i64
  %z = sea.const 0 : i8
  %n = sea.nondet "n" [0] : i64
  %m = sea.mem.nondet "m" [1] : !m
  %a = sea.alloca %c8 align 8 [2] : i64 -> !sea.ptr<64>
  %all = sea.box.all (%i) = (0) to (%n) {
    %p = sea.ptr.add %a, %i : !sea.ptr<64>, i64
    %x = sea.load %m[%p] : !m -> i8
    %e = sea.icmp eq, %x, %z : i8
    sea.yield %e
  } loc("eq")
  sea.assert %all
  %all2 = sea.box.all (%i) = (0) to (%c8) {
    %p = sea.ptr.add %a, %i : !sea.ptr<64>, i64
    %x = sea.load %m[%p] : !m -> i8
    %e = sea.icmp ne, %x, %z : i8
    sea.yield %e
  }
  sea.assert %all2
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
