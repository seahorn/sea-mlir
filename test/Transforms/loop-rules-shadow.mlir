// The loop write rules on a shadow written memory (docs/design/
// LoopWriteRules.md, section 4.5), the shapes: distinct, effect and pair
// of one loop over an arbitrary shadow memory (sea.mem.nondet ... shadow)
// and the effect over two loops. The summarized iteration and the pair
// program's fresh states of the written memory are shadow memories; the
// effect's box.set is over the loop's initial shadow memory;
// sea.loop.nowrap (the tile's keys below offset 2^64) stands before the
// value assert, at each sea.loop.next of one loop and at L1's of two
// loops (both tiles of the round). rests_on lists a program's
// --check-inb exactly when that program accesses a data memory: @one
// accesses shadow memories only (no check-inb anywhere); @reads loads an
// input data memory in the body (the iteration program's and the pair
// program's check-inb); @claim loads one after the loop only (the
// iteration program's, not the pair program's).
// RUN: rm -rf %t && split-file %s %t
// DEFINE: %{rules} = sea-opt --mlir-print-debuginfo --sea-stamp-block-ids --sea-summarize-loops
// DEFINE: %{rests} = %python -c "import json,sys; m=json.load(open(sys.argv[1]))['programs']; [print('rule', k, r['rule'], *[o['check'] + ':' + o['program'] for o in r.get('rests_on', []) if 'check' in o]) for k, v in m.items() for l in v.get('loops', []) for r in l.get('rules', []) if 'rests_on' in r]; [print('pair', k, *[o.get('check', 'asserts') + ':' + o['program'] for o in v['rests_on']]) for k, v in m.items() if v.get('kind') == 'pair']"
// RUN: %{rules}='distinct=1 effect=1 pair=1 strip-markers=true manifest=%t/m.json' %t/one.mlir | sea-opt | FileCheck %s
// RUN: FileCheck %s --check-prefix=MAN < %t/m.json
// RUN: %{rests} %t/m.json | FileCheck %s --check-prefix=RESTS
// RUN: %{rules}='effect=1+5 strip-markers=true manifest=%t/m2.json' %t/two.mlir -o /dev/null
// RUN: FileCheck %s --check-prefix=TWO < %t/m2.json
// RUN: %{rests} %t/m2.json | FileCheck %s --check-prefix=RESTS2
// CHECK-LABEL: sea.program @one {
// CHECK: %[[F0:[0-9]+]] = sea.mem.nondet "f" [3] shadow : !sea.mem<!sea.ptr<64>, i8>
// CHECK: sea.mem.nondet "sea.summary.state" [{{[0-9]+}}] shadow : !sea.mem<!sea.ptr<64>, i8>
// CHECK: sea.box.set %[[F0]][%{{[0-9]+}}]
// CHECK-LABEL: sea.program @one.pair.1 attributes {sea.pair_iteration
// CHECK: sea.mem.nondet "sea.pair.a.state" [{{[0-9]+}}] shadow : !sea.mem<!sea.ptr<64>, i8>
// CHECK: sea.mem.nondet "sea.pair.b.state" [{{[0-9]+}}] shadow : !sea.mem<!sea.ptr<64>, i8>
// CHECK-LABEL: sea.program @reads.pair.1 attributes {sea.pair_iteration
// CHECK: sea.mem.nondet "sea.pair.a.state" [{{[0-9]+}}] shadow : !sea.mem<!sea.ptr<64>, i8>
// MAN: "one": {
// MAN: "role": "within"
// MAN: "at_name": "sea.loop.nowrap",
// MAN-NEXT: "role": "nowrap"
// MAN: "at_name": "sea.loop.value",
// RESTS-DAG: rule one distinct{{$}}
// RESTS-DAG: rule one footprint{{$}}
// RESTS-DAG: rule one effect{{$}}
// RESTS-DAG: pair one.pair.1 asserts:one{{$}}
// RESTS-DAG: rule reads distinct check-inb:reads{{$}}
// RESTS-DAG: rule reads footprint check-inb:reads{{$}}
// RESTS-DAG: rule reads effect check-inb:reads{{$}}
// RESTS-DAG: pair reads.pair.1 asserts:reads check-inb:reads check-inb:reads.pair.1{{$}}
// RESTS-DAG: rule claim distinct check-inb:claim{{$}}
// RESTS-DAG: rule claim footprint check-inb:claim{{$}}
// RESTS-DAG: rule claim effect check-inb:claim{{$}}
// RESTS-DAG: pair claim.pair.1 asserts:claim check-inb:claim{{$}}
// RESTS2: rule hv effect{{$}}
// RESTS2: rule hv effect{{$}}
// TWO: "at_name": "sea.loop.within",
// TWO: "at_name": "sea.loop.nowrap",
// TWO-NEXT: "role": "nowrap"
// TWO: "at_name": "sea.loop.value",
// TWO: "at_name": "sea.loop.adjacent",
// TWO: "role": "rank.init"
// TWO: "at_name": "sea.loop.within",
// TWO-NOT: "role": "nowrap"
// TWO: "rests_on": [],
// TWO-NEXT: "rule": "effect"

//--- one.mlir
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @one {
  %n = sea.nondet "n" [1] : i32
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %f0 = sea.mem.nondet "f" [3] shadow : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %f0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^done] {
  ^head(%i: i32, %f: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [4] offset 0 : !sea.ptr<64>, i32
    %f1 = sea.memset %f[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %f1 : i32, !m
  ^out:
    sea.loop.exit 0 (%i, %f : i32, !m)
  } inv {
  ^bb0(%si: i32, %sf: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^done(%r: i32, %rf: !m):
  sea.halt
}
// the body reads a data memory (an input): the pair program keeps an A-INB premise
sea.program @reads {
  %n = sea.nondet "n" [1] : i32
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %d = sea.mem.nondet "d" [4] : !m
  %v0 = sea.const 0 : i8
  %f0 = sea.mem.const %v0 shadow : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %f0 : i32, !m) ins(%n, %a, %d : i32, !sea.ptr<64>, !m) exits [^done] {
  ^head(%i: i32, %f: !m, %n_: i32, %a_: !sea.ptr<64>, %d_: !m):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.load %d_[%a_] : !m -> i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [4] offset 0 : !sea.ptr<64>, i32
    %f1 = sea.memset %f[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %f1 : i32, !m
  ^out:
    sea.loop.exit 0 (%i, %f : i32, !m)
  } inv {
  ^bb0(%si: i32, %sf: !m, %sn: i32, %sb: !sea.ptr<64>, %sd: !m):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^done(%r: i32, %rf: !m):
  sea.halt
}

// the body writes the shadow memory only, the code after the loop loads
// a data memory: the iteration program rests on its --check-inb, the pair
// program (no code after the loop) does not
sea.program @claim {
  %n = sea.nondet "n" [1] : i32
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %d = sea.mem.nondet "d" [4] : !m
  %v0 = sea.const 0 : i8
  %f0 = sea.mem.const %v0 shadow : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %f0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^done] {
  ^head(%i: i32, %f: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [4] offset 0 : !sea.ptr<64>, i32
    %f1 = sea.memset %f[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %f1 : i32, !m
  ^out:
    sea.loop.exit 0 (%i, %f : i32, !m)
  } inv {
  ^bb0(%si: i32, %sf: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^done(%r: i32, %rf: !m):
  %x = sea.load %d[%a] : !m -> i8
  %y = sea.load %rf[%a] : !m -> i8
  %e = sea.icmp uge, %y, %x : i8
  sea.assert %e
  sea.halt
}

//--- two.mlir
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @hv {
  %nn = sea.nondet "n" [1] : i32
  %seven = sea.const 7 : i32
  %n = sea.and %nn, %seven : i32
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] shadow : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %m0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^mid] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [8] offset 0 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  } inv {
  ^bb0(%si: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^mid(%mm: !m):
  sea.loop iter(%c0, %mm : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^done] {
  ^head(%j: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %j, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v2 = sea.const 1 : i8
    %len2 = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%j] strides [8] offset 4 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v2, %len2 inplace : !m
    %c1 = sea.const 1 : i32
    %j1 = sea.add %j, %c1 : i32
    sea.loop.next %j1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  } inv {
  ^bb0(%sj: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %sj, %sn : i32
    sea.yield %ok
  }
^done(%rm: !m):
  %k = sea.nondet "k" [4] : i64
  %lim = sea.const 64 : i64
  %kin = sea.icmp ult, %k, %lim : i64
  sea.assume %kin
  %n64 = sea.zext %n : i32 to i64
  %c8 = sea.const 8 : i64
  %end = sea.mul %n64, %c8 : i64
  %pk = sea.ptr.add %a, %k : !sea.ptr<64>, i64
  %vk = sea.load %rm[%pk] : !m -> i8
  %old = sea.load %m0[%pk] : !m -> i8
  %one = sea.const 1 : i8
  %w1 = sea.icmp eq, %vk, %one : i8
  %w0 = sea.icmp eq, %vk, %old : i8
  %below = sea.icmp ult, %k, %end : i64
  %ok = sea.select %below, %w1, %w0 : i1
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
