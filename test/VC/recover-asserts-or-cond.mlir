// RUN: sea-vc %s --program=main --lower --recover-asserts --split-asserts | FileCheck %s
// RUN: sea-vc %s --program=nopos --lower --recover-asserts --split-asserts | FileCheck %s --check-prefix=NOPOS
// RUN: sea-vc %s --program=nopos --lower --recover-asserts --split-asserts --format=jsonl | FileCheck %s --check-prefix=JSON
// RUN: sea-vc %s --program=nopos --lower --recover-asserts --split-asserts --split-asserts-only=conjunct=3/3 | FileCheck %s --check-prefix=ONLYCONJ
// RUN: rm -rf %t.dir
// RUN: sea-vc %s --program=main --lower --recover-asserts --split-asserts --vcgen-only --split-asserts-dir=%t.dir | FileCheck %s --check-prefix=PREP
// RUN: %python -c "import json,sys; m=json.load(open(sys.argv[1])); print([p.get('conjunct') for p in m['parts']])" %t.dir/manifest.json | FileCheck %s --check-prefix=MAN

// -O3 merged three sasserts into one branch into the error block,
// `select (select p, true, q), true, r` (the or.cond of the failing
// conditions; the exporter's location form). recover-asserts splits it
// into one assert per conjunct, each at its compare's line; the lowering
// that follows (sea-normalize-bool) accepts what the split leaves. Each
// part fails, under the asserts before it. Each part names its conjunct
// (`conjunct=i/n`).
// CHECK: vc.recover-asserts: edge=1 assume=0 residual=0 conjuncts=3
// CHECK-NOT: internal error
// CHECK: split-asserts.part: 0 at=r.c:33:5 name={{_[0-9]+}} conjunct=1/3 assumed=0 result=sat
// CHECK: split-asserts.part: 1 at=r.c:34:5 name={{_[0-9]+}} conjunct=2/3 assumed=1 result=sat
// CHECK: split-asserts.part: 2 at=r.c:35:5 name={{_[0-9]+}} conjunct=3/3 assumed=2 result=sat
// CHECK: result: sat
// ONLYCONJ: split-asserts.only: part=2 asserts=3 unchecked=2
// ONLYCONJ-NEXT: split-asserts.part: 2 at=r.c:33:5 conjunct=3/3 assumed=2 result=sat
// PREP: split-asserts.manifest: {{.*}}manifest.json parts=3
// MAN: ['1/3', '2/3', '3/3']
sea.program @main {
  %x = sea.nondet "x" [0] : i32 loc("_1"("r.c":30:3))
  %y = sea.nondet "y" [1] : i32 loc("_2"("r.c":31:3))
  %w = sea.nondet "w" [2] : i32 loc("_3"("r.c":32:3))
  %z = sea.const 0 : i32 loc("_4")
  %p = sea.icmp eq, %x, %z : i32 loc("_5"("r.c":33:5))
  %q = sea.icmp eq, %y, %z : i32 loc("_6"("r.c":34:5))
  %r = sea.icmp eq, %w, %z : i32 loc("_7"("r.c":35:5))
  %t = sea.const 1 : i1 loc("or.cond"("r.c":33:5))
  %s = sea.select %p, %t, %q : i1 loc("or.cond"("r.c":33:5))
  %s2 = sea.select %s, %t, %r : i1 loc("or.cond1"("r.c":33:5))
  sea.cond_br %s2, ^err, ^ok loc("r.c":33:5)
^ok:
  sea.unreachable
^err:
  %f = sea.const 0 : i1
  sea.assert %f
  sea.halt
}


// The same with the exporter's locations of clang -O3: SimplifyCFG hoisted
// the second and third compares and dropped their debug locations, and the
// selects and the branch carry the first sassert's position. All three
// parts are at it; `conjunct=` tells them apart.
// NOPOS: split-asserts.part: 0 at=r.c:33:5 name={{_[0-9]+}} conjunct=1/3 assumed=0 result=sat
// NOPOS: split-asserts.part: 1 at=r.c:33:5 conjunct=2/3 assumed=1 result=sat
// NOPOS: split-asserts.part: 2 at=r.c:33:5 conjunct=3/3 assumed=2 result=sat
// JSON: "kind":"split-asserts.part","part":1,"at":"r.c:33:5","conjunct":"2/3","assumed":1
sea.program @nopos {
  %x = sea.nondet "x" [0] : i32 loc("_1"("r.c":30:3))
  %y = sea.nondet "y" [1] : i32 loc("_2"("r.c":31:3))
  %w = sea.nondet "w" [2] : i32 loc("_3"("r.c":32:3))
  %z = sea.const 0 : i32 loc("_4")
  %p = sea.icmp eq, %x, %z : i32 loc("_5"("r.c":33:5))
  %q = sea.icmp eq, %y, %z : i32 loc("_6")
  %r = sea.icmp eq, %w, %z : i32 loc("_7")
  %t = sea.const 1 : i1 loc("or.cond"("r.c":33:5))
  %s = sea.select %p, %t, %q : i1 loc("or.cond"("r.c":33:5))
  %s2 = sea.select %s, %t, %r : i1 loc("or.cond1"("r.c":33:5))
  sea.cond_br %s2, ^err, ^ok loc("r.c":33:5)
^ok:
  sea.unreachable
^err:
  %f = sea.const 0 : i1
  sea.assert %f
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
