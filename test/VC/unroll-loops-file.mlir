// The loops file (docs/reference/loops-file.md): written by
// --unroll-loops-out and sea-dump-loops, read by --unroll-bounds.
//
// The dump: structure, bounds, and after a cut check the reached cuts.
// RUN: bash -c 'sea-vc --lower --unroll=2 --unroll-check-cuts --program=two --unroll-loops-out=%t.loops.json %s > %t.first 2>&1; test $? -eq 9'
// RUN: FileCheck %s --check-prefix=FIRST < %t.first
// RUN: %python -c "import json,sys; f=json.load(open(sys.argv[1])); assert f['version']==1; p=f['programs']['two']; assert p['bound']==2; assert p['cut_check']=={'status':'reached','complete':True}; l=p['loops']; assert [x['head'] for x in l]==['1','4']; assert l[0]['reached']==[[2]] and l[1]['reached']==[]; assert all('reached_uf_model' not in x for x in l); assert all(x['bound']==2 and x['depth']==1 and x['children']==[] for x in l)" %t.loops.json
// The loop a tool runs: raise the bound of every loop with a reached cut
// (by 2), read the file back, and the bounds cover every execution.
// RUN: %python -c "import json,sys; f=json.load(open(sys.argv[1])); [l.update(bound=l['bound']+2) for p in f['programs'].values() for l in p['loops'] if l['reached']]; json.dump(f, open(sys.argv[2],'w'))" %t.loops.json %t.raised.json
// RUN: sea-vc --lower --unroll=2 --unroll-check-cuts --program=two --unroll-bounds=%t.raised.json %s 2>&1 | FileCheck %s --check-prefix=RAISED
// The command line wins over the file.
// RUN: bash -c 'sea-vc --lower --unroll=2 --unroll-check-cuts --program=two --unroll-bounds=%t.raised.json --unroll-at=1=3 %s > %t.cli 2>&1; test $? -eq 9'
// RUN: FileCheck %s --check-prefix=CLI < %t.cli
//
// Round trip: a dump read back gives the same unrolling.
// RUN: sea-vc --lower --unroll=2 --program=two --unroll-loops-out=%t.rt.json --print-lowered=%t.rt1.mlir %s
// RUN: sea-vc --lower --unroll=2 --program=two --unroll-bounds=%t.rt.json --print-lowered=%t.rt2.mlir %s
// RUN: bash -c 'diff <(grep -v sea.unroll %t.rt1.mlir) <(grep -v sea.unroll %t.rt2.mlir)'
// The subset form: programs.<name>.loops[].{head, bound}.
// RUN: echo '{"programs": {"two": {"loops": [{"head": "1", "bound": 4}]}}}' > %t.subset.json
// RUN: sea-vc --lower --unroll=2 --unroll-check-cuts --program=two --unroll-bounds=%t.subset.json %s 2>&1 | FileCheck %s --check-prefix=RAISED
//
// Without --unroll: the structure, bounds null.
// RUN: sea-opt --sea-dump-loops %s -o /dev/null > %t.opt.json
// RUN: %python -c "import json,sys; f=json.load(open(sys.argv[1])); assert f['version']==1; p=f['programs']['two']; assert p['bound'] is None; l=p['loops']; assert [x['head'] for x in l]==['1','4']; assert l[0]['bound'] is None and l[0]['depth']==1 and l[0]['children']==[] and l[0]['exits']==['3']; assert l[0]['loc'].split(':')[0].endswith('unroll-loops-file.mlir'); assert 'reached' not in l[0] and 'cut_check' not in p" %t.opt.json
// RUN: sea-opt '--sea-dump-loops=bound=3 at=4=5' %s -o /dev/null
// RUN: not sea-opt '--sea-dump-loops=bound=3 at=9=5' %s 2>&1 | FileCheck %s --check-prefix=OPTBAD
//
// Errors: an unknown head, an unknown program, another version, a bad
// bound; the options need --unroll.
// RUN: echo '{"programs": {"two": {"loops": [{"head": "9", "bound": 4}]}}}' > %t.badhead.json
// RUN: not sea-vc --lower --unroll=2 --program=two --unroll-bounds=%t.badhead.json %s 2>&1 | FileCheck %s --check-prefix=BADHEAD
// RUN: echo '{"programs": {"nope": {"loops": []}}}' > %t.badprog.json
// RUN: not sea-vc --lower --unroll=2 --program=two --unroll-bounds=%t.badprog.json %s 2>&1 | FileCheck %s --check-prefix=BADPROG
// RUN: echo '{"version": 2, "programs": {}}' > %t.badver.json
// RUN: not sea-vc --lower --unroll=2 --program=two --unroll-bounds=%t.badver.json %s 2>&1 | FileCheck %s --check-prefix=BADVER
// RUN: echo '{"programs": {"two": {"loops": [{"head": "1", "bound": 0}]}}}' > %t.badk.json
// RUN: not sea-vc --lower --unroll=2 --program=two --unroll-bounds=%t.badk.json %s 2>&1 | FileCheck %s --check-prefix=BADK
// RUN: not sea-vc --lower --program=two --unroll-bounds=%t.subset.json %s 2>&1 | FileCheck %s --check-prefix=NOUNROLL

// FIRST: unroll-bound-reached: head=1 ctx=[2]
// FIRST: unroll-cuts: reached cuts=2 reached=1
// RAISED: unroll-cuts: unreachable cuts=2 reached=0
// RAISED: result: unsat
// CLI: unroll: bound=2 {{.*}} at=1:3
// CLI: unroll-bound-reached: head=1 ctx=[3]
// OPTBAD: no loop of the program has the head id '9'; the loop heads are: 1, 4
// BADHEAD: [unroll.unknown-head]
// BADPROG: no program 'nope' in the input; its programs are: two
// BADVER: version 2, this build reads version 1
// BADK: is not a positive integer
// NOUNROLL: need --unroll

// Two loops: the first runs its body up to 3 times (head 4), the second
// at most once (head 2).
sea.program @two {
  %z = sea.const 0 : i32
  %one = sea.const 1 : i32
  %three = sea.const 3 : i32
  sea.br ^h1(%z : i32)
^h1(%i: i32):
  %x = sea.nondet "x" [1] : i1
  %lt = sea.icmp ult, %i, %three : i32
  %c = sea.and %x, %lt : i1
  sea.cond_br %c, ^b1, ^x1
^b1:
  %i1 = sea.add %i, %one : i32
  sea.br ^h1(%i1 : i32)
^x1:
  sea.br ^h2(%z : i32)
^h2(%j: i32):
  %y = sea.nondet "y" [2] : i1
  %first = sea.icmp eq, %j, %z : i32
  %d = sea.and %y, %first : i1
  sea.cond_br %d, ^b2, ^x2
^b2:
  %j1 = sea.add %j, %one : i32
  sea.br ^h2(%j1 : i32)
^x2:
  %ok = sea.icmp ule, %i, %three : i32
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
