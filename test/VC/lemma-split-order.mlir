// --split-asserts runs the parts of lemma obligations first, then the
// others, each group in part order (docs/design/Lemmas.md, "sea-vc"): the
// other parts' answers rest on the obligations, so a false lemma shows
// before them. Part numbers keep the order of the asserts in the lowered
// program (the obligation branches after the program's own code), so the
// lines, printed as the parts end, are out of part order: the lemma's
// part, sat, first. With --split-asserts-max-time the lemma's part runs
// before the time runs out on a hard part of the program (@hard: a
// factoring query stopped by --timeout=2, past the 1 s limit; under load
// it may be skipped too), so the parts skipped are the program's, and the
// result is the lemma's sat.
// RUN: sea-vc %s --program=many --lower --split-asserts --lower-opt=false | FileCheck %s --check-prefix=MANY
// RUN: sea-vc %s --program=many --lower --split-asserts --lower-opt=false --format=jsonl | FileCheck %s --check-prefix=JSON
// RUN: sea-vc %s --program=many --lower --split-asserts --lower-opt=false --split-asserts-dir=%t.dir --vcgen-only > /dev/null
// RUN: %python -c "import json,sys; print(*[p['index'] for p in json.load(open(sys.argv[1]))['parts']])" %t.dir/manifest.json | FileCheck %s --check-prefix=MANIFEST
// RUN: sea-vc %s --program=hard --lower --split-asserts --lower-opt=false --split-asserts-max-time=1 --timeout=2 2>/dev/null | FileCheck %s --check-prefix=HARD

// MANY: split-asserts.split: folded=0 parts=6 trivial=1 to-solve=5
// MANY-NEXT: split-asserts.part: 5 at={{.*}} name=lemma.small.ensures assumed=0 result=sat
// MANY-NOT: split-asserts.part:
// MANY: split-asserts.part: 0 at={{.*}} name=apply.small.0.requires {{.*}}result=unsat status=0 folded=part
// MANY-NEXT: split-asserts.part: 1 at={{.*}} name=a1 {{.*}}result=unsat
// MANY-NEXT: split-asserts.part: 2 at={{.*}} name=a2 {{.*}}result=unsat
// MANY-NEXT: split-asserts.part: 3 at={{.*}} name=a3 {{.*}}result=unsat
// MANY-NEXT: split-asserts.part: 4 at={{.*}} name=a4 {{.*}}result=unsat
// MANY-NEXT: split-asserts.parts: total=5 unsat=4 sat=1
// MANY: result: sat

// JSON: "kind":"split-asserts.split"
// JSON-NEXT: {"kind":"split-asserts.part","part":5,{{.*}}"at_name":"lemma.small.ensures"{{.*}}"result":"sat"

// the manifest lists the parts to solve in part order (part 0 is trivial)
// MANIFEST: {{^}}1 2 3 4 5{{$}}

// HARD: split-asserts.split:
// HARD-NEXT: split-asserts.part: 2 at={{.*}} name=lemma.small.ensures assumed=0 result=sat
// HARD-NOT: name=lemma.small.ensures {{.*}}result=skipped
// HARD: split-asserts.part: 0 at={{.*}} name=factor assumed=0 result={{unknown status=3|skipped}}
// HARD: split-asserts.parts: total=3 {{.*}}sat=1
// HARD: result: sat

// false: x < 128 does not hold for every x
sea.lemma @small requires {
^bb0(%x: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%x: i8):
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %c128 = sea.const 128 : i8
  %ok = sea.icmp ult, %x, %c128 : i8
  sea.yield %ok
}

sea.program @many {
  %x = sea.nondet "x" [0] : i8
  sea.apply @small(%x : i8)
  %c1 = sea.const 1 : i8
  %c2 = sea.const 2 : i8
  %c3 = sea.const 3 : i8
  %c4 = sea.const 4 : i8
  %x1 = sea.add %x, %c1 : i8
  %x2 = sea.add %x, %c2 : i8
  %x3 = sea.add %x, %c3 : i8
  %x4 = sea.add %x, %c4 : i8
  %b1 = sea.icmp ne, %x1, %x : i8
  sea.assert %b1 loc("a1")
  %b2 = sea.icmp ne, %x2, %x : i8
  sea.assert %b2 loc("a2")
  %b3 = sea.icmp ne, %x3, %x : i8
  sea.assert %b3 loc("a3")
  %b4 = sea.icmp ne, %x4, %x : i8
  sea.assert %b4 loc("a4")
  sea.halt
}

sea.program @hard {
  %x = sea.nondet "nx" [0] : i128
  %y = sea.nondet "ny" [1] : i128
  %c1 = sea.const 1 : i128
  %lim = sea.const 4611686018427387904 : i128
  %a = sea.icmp ugt, %x, %c1 : i128
  %b = sea.icmp ugt, %y, %c1 : i128
  %c = sea.icmp ult, %x, %lim : i128
  %d = sea.icmp ult, %y, %lim : i128
  sea.assume %a
  sea.assume %b
  sea.assume %c
  sea.assume %d
  %p = sea.mul %x, %y : i128
  %n = sea.const 5316911983139663422034469018046464031 : i128
  %ok = sea.icmp ne, %p, %n : i128
  sea.assert %ok loc("factor")
  %c100 = sea.const 100 : i128
  %e = sea.icmp ne, %x, %c100 : i128
  sea.assert %e loc("after")
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
