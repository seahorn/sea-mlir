// The copies --unroll makes of an assert share its name=, at= and
// inlined-at=; each carries the context of its copy (sea-unroll's
// kAssertCtxAttr), ` ctx=[i]` on its `split-asserts.part` line (jsonl
// `ctx`, the manifest's part entry `ctx`, the --split-asserts-log lines
// ` ctx=` per assumed assert, jsonl `at_ctx`), the same context text as
// the `nondet:` lines. name= with ctx= selects one copy; a name alone
// matches every copy and is ambiguous. An assert outside the loop has no
// ctx=. Here the body has copies at i = 0, 1, 2 (--unroll=3: three head
// copies): the application of @f and the claim each have three copies.
// RUN: sea-vc %s --program=main --lower --unroll=3 --split-asserts --lower-opt=false --split-asserts-log | FileCheck %s --check-prefix=SPLIT
// RUN: sea-vc %s --program=main --lower --unroll=3 --split-asserts --lower-opt=false --split-asserts-log | grep '^split-asserts.part:' | sed 's/.* name=\([^ ]*\) \(ctx=[^ ]* \)\{0,1\}.*/\1 \2/' | sort | uniq -d | not grep .
// RUN: sea-vc %s --program=main --lower --unroll=3 --split-asserts --lower-opt=false --split-asserts-log > %t.txt
// RUN: sea-vc %s --program=main --lower --unroll=3 --split-asserts --lower-opt=false --split-asserts-log --format=jsonl > %t.jsonl
// RUN: %python %sea_src_root/utils/jsonl-check.py --text %t.txt --jsonl %t.jsonl --require split-asserts.part:ctx --require split-asserts.assumed:at_ctx
// RUN: sea-vc %s --program=main --lower --unroll=3 --split-asserts --lower-opt=false '--split-asserts-only=name=apply.f.0.requires ctx=[1]' > %t.only.txt
// RUN: FileCheck %s --check-prefix=ONLY --input-file=%t.only.txt
// RUN: grep -c '^split-asserts.part:' %t.only.txt | FileCheck %s --check-prefix=ONE
// RUN: sea-vc %s --program=main --lower --unroll=3 --split-asserts --lower-opt=false '--split-asserts-only=name=claim ctx=[1]' | FileCheck %s --check-prefix=STABLE
// RUN: sea-vc %s --program=main --lower --unroll=5 --split-asserts --lower-opt=false '--split-asserts-only=name=claim ctx=[1]' | FileCheck %s --check-prefix=STABLE
// RUN: not sea-vc %s --program=main --lower --unroll=3 --split-asserts --lower-opt=false --split-asserts-only=name=claim 2>&1 | FileCheck %s --check-prefix=AMB
// RUN: not sea-vc %s --program=main --lower --unroll=3 --split-asserts --lower-opt=false '--split-asserts-only=name=claim ctx=[]' 2>&1 | FileCheck %s --check-prefix=BAD
// RUN: rm -rf %t.dir
// RUN: sea-vc %s --program=main --lower --unroll=3 --split-asserts --lower-opt=false --vcgen-only --split-asserts-dir=%t.dir > /dev/null
// RUN: %python -c "import json,sys; [print('part', p.get('at_name'), p.get('ctx')) for p in json.load(open(sys.argv[1]))['parts']]" %t.dir/manifest.json | FileCheck %s --check-prefix=MAN
// RUN: sea-vc %s --program=fails --lower --unroll=3 | FileCheck %s --check-prefix=REPLAY
// RUN: sea-vc %s --program=fails --lower --unroll=3 --format=jsonl | FileCheck %s --check-prefix=REPLAYJ

// SPLIT-DAG: name=apply.f.0.requires ctx=[0] assumed={{[0-9]+}} result=unsat
// SPLIT-DAG: name=apply.f.0.requires ctx=[1] assumed={{[0-9]+}} result=unsat
// SPLIT-DAG: name=apply.f.0.requires ctx=[2] assumed={{[0-9]+}} result=unsat
// SPLIT-DAG: name=claim ctx=[0] assumed={{[0-9]+}} result=unsat
// SPLIT-DAG: name=claim ctx=[1] assumed={{[0-9]+}} result=unsat
// SPLIT-DAG: name=claim ctx=[2] assumed={{[0-9]+}} result=unsat
// SPLIT-DAG: name=after assumed={{[0-9]+}} result=unsat
// SPLIT-DAG: split-asserts.assumed: {{.*}} name=claim ctx=[1] part=
// SPLIT: result: unsat

// ONLY: split-asserts.only: part={{[0-9]+}} asserts={{[0-9]+}}
// ONLY: name=apply.f.0.requires ctx=[1] assumed={{[0-9]+}} result=unsat
// ONLY: result: unsat
// ONE: {{^1$}}

// The selector names the same copy at another bound (its part number
// shifts, its name and context do not), assuming the same asserts.
// STABLE: name=claim ctx=[1] assumed=3 result=unsat

// AMB: --split-asserts-only='name=claim': 3 asserts match
// AMB-DAG: name=claim ctx=[0]
// AMB-DAG: name=claim ctx=[1]
// AMB-DAG: name=claim ctx=[2] [vc.split-asserts-only-ambiguous]

// BAD: ctx=[] is no unroll context

// MAN-DAG: part apply.f.0.requires [0]
// MAN-DAG: part apply.f.0.requires [2]
// MAN-DAG: part claim [1]
// MAN-DAG: part after None

// The claim fails in iteration 1 only: the replay names the copy.
// REPLAY: replay: assert-failed
// REPLAY: replay: assert-ctx: [1]
// REPLAY: result: sat
// REPLAYJ: "kind":"replay",{{.*}}"assert_ctx":"[1]"

// x < 100 -> x < 200
sea.lemma @f requires {
^bb0(%x: i8):
  %c = sea.const 100 : i8
  %ok = sea.icmp ult, %x, %c : i8
  sea.yield %ok
} body {
^bb0(%x: i8):
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %c = sea.const 200 : i8
  %ok = sea.icmp ult, %x, %c : i8
  sea.yield %ok
}

sea.program @main {
  %z = sea.const 0 : i8
  %one = sea.const 1 : i8
  %three = sea.const 3 : i8
  sea.br ^h(%z : i8)
^h(%i: i8):
  %c = sea.icmp ult, %i, %three : i8
  sea.cond_br %c, ^b, ^x
^b:
  %v = sea.nondet "v" [1] : i8
  %c50 = sea.const 50 : i8
  %small = sea.icmp ult, %v, %c50 : i8
  sea.assume %small
  %w = sea.add %v, %i : i8
  sea.apply @f(%w : i8)
  %c200 = sea.const 200 : i8
  %ok = sea.icmp ult, %w, %c200 : i8
  sea.assert %ok loc("claim")
  %j = sea.add %i, %one : i8
  sea.br ^h(%j : i8)
^x:
  %ok2 = sea.icmp ule, %i, %three : i8
  sea.assert %ok2 loc("after")
  sea.halt
}

sea.program @fails {
  %z = sea.const 0 : i8
  %one = sea.const 1 : i8
  %three = sea.const 3 : i8
  %seven = sea.const 7 : i8
  sea.br ^h(%z : i8)
^h(%i: i8):
  %c = sea.icmp ult, %i, %three : i8
  sea.cond_br %c, ^b, ^x
^b:
  %v = sea.nondet "v" [1] : i8
  %is1 = sea.icmp eq, %i, %one : i8
  %is7 = sea.icmp eq, %v, %seven : i8
  %bad = sea.and %is1, %is7 : i1
  %t = sea.const true
  %ok = sea.xor %bad, %t : i1
  sea.assert %ok loc("claim")
  %j = sea.add %i, %one : i8
  sea.br ^h(%j : i8)
^x:
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
