// RUN: sea-opt %s | sea-opt | FileCheck %s --check-prefix=RT
// RUN: sea-run --program=sum '--input=3=0x3F000000' %s | FileCheck %s --check-prefix=EXEC
// RUN: sea-opt %s --pass-pipeline='builtin.module(sea.program(sea-inline-loops))' > %t.cfg.mlir
// RUN: sea-run --program=sum '--input=3=0x3F000000' %t.cfg.mlir | FileCheck %s --check-prefix=EXEC
// RUN: sea-vc --lower --unroll=4 --program=sum_ok %s | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc --lower --unroll=4 --program=sum_bad %s | FileCheck %s --check-prefix=SAT
// RUN: sea-run --program=pair '--input=3=0x3F000000' %s | FileCheck %s --check-prefix=PAIR
// RUN: sea-vc --lower --unroll=4 --program=pair %s | FileCheck %s --check-prefix=SAT
// RUN: sea-opt %s --pass-pipeline='builtin.module(sea-summarize-loops)' | FileCheck %s --check-prefix=SUMMARIZE
// RUN: sea-opt --sea-stamp-block-ids --sea-dump-loops='out=%t.loops.json' %s -o /dev/null
// RUN: FileCheck %s --check-prefix=DUMP < %t.loops.json

// Float state, inputs and results of sea.loop (docs/design/FloatingPoint.md,
// "As implemented (numerics)"): moves, carried by the interpreter and by
// sea-inline-loops as any value. sea-summarize-loops leaves a loop without
// a summary alone (summarize.mlir: loops with one).

// RT: sea.loop iter(%{{.*}}, %{{.*}} : i32, f32) ins(%{{.*}} : f32)
// RT: sea.loop.exit 0(%{{.*}} : f32)

// 0 + x + x + x with x = 0.5 (0x3F000000): 1.5
// EXEC: print: s = 1.5 : f32 (0x3fc00000)
// EXEC: status: halted

// A float in a struct state: 3 additions of 0.5, counted in the struct
// PAIR: print: p = 1.5 : f32 (0x3fc00000)
// PAIR: status: assert-failed

// UNSAT: result: unsat
// SAT: validate: {{.*}} mismatches=0
// SAT: result: sat
// DUMP: "sum": {
// DUMP: "head": "1",
// SUMMARIZE: sea.loop iter(%{{.*}}, %{{.*}} : i32, f32) ins(%{{.*}} : f32)

module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
sea.program @sum {
  %z = sea.const 0 : i32
  %f0 = sea.const 0.0 : f32
  %x = sea.nondet "x" [3] : f32
  sea.loop iter(%z, %f0 : i32, f32) ins(%x : f32) exits [^done] {
  ^h(%i: i32, %acc: f32, %y: f32):
    %three = sea.const 3 : i32
    %lt = sea.icmp ult, %i, %three : i32
    sea.cond_br %lt, ^b, ^o
  ^b:
    %one = sea.const 1 : i32
    %i1 = sea.add %i, %one : i32
    %a1 = sea.fp.add to_nearest_even %acc, %y : f32
    sea.loop.next %i1, %a1 : i32, f32
  ^o:
    sea.loop.exit 0 (%acc : f32)
  }
^done(%r: f32):
  sea.print "s" %r : f32
  sea.halt
}

// three additions of 0.5 from +0: 1.5 (exact)
sea.program @sum_ok {
  %z = sea.const 0 : i32
  %f0 = sea.const 0.0 : f32
  %x = sea.const 0.5 : f32
  sea.loop iter(%z, %f0 : i32, f32) ins(%x : f32) exits [^done] {
  ^h(%i: i32, %acc: f32, %y: f32):
    %three = sea.const 3 : i32
    %lt = sea.icmp ult, %i, %three : i32
    sea.cond_br %lt, ^b, ^o
  ^b:
    %one = sea.const 1 : i32
    %i1 = sea.add %i, %one : i32
    %a1 = sea.fp.add to_nearest_even %acc, %y : f32
    sea.loop.next %i1, %a1 : i32, f32
  ^o:
    sea.loop.exit 0 (%acc : f32)
  }
^done(%r: f32):
  %want = sea.const 1.5 : f32
  %eq = sea.fp.cmp oeq, %r, %want : f32
  sea.assert %eq
  sea.halt
}

// the same with a nondet addend: the sum need not be 1.5
sea.program @sum_bad {
  %z = sea.const 0 : i32
  %f0 = sea.const 0.0 : f32
  %x = sea.nondet "x" [3] : f32
  sea.loop iter(%z, %f0 : i32, f32) ins(%x : f32) exits [^done] {
  ^h(%i: i32, %acc: f32, %y: f32):
    %three = sea.const 3 : i32
    %lt = sea.icmp ult, %i, %three : i32
    sea.cond_br %lt, ^b, ^o
  ^b:
    %one = sea.const 1 : i32
    %i1 = sea.add %i, %one : i32
    %a1 = sea.fp.add to_nearest_even %acc, %y : f32
    sea.loop.next %i1, %a1 : i32, f32
  ^o:
    sea.loop.exit 0 (%acc : f32)
  }
^done(%r: f32):
  %want = sea.const 1.5 : f32
  %eq = sea.fp.cmp oeq, %r, %want : f32
  sea.assert %eq
  sea.halt
}

// the state is a struct of a float and a counter; the assert fails (1.5 != 1.0)
sea.program @pair {
  %f0 = sea.const 0.0 : f32
  %c0 = sea.const 0 : i8
  %s0 = sea.struct.create %f0, %c0 : f32, i8 -> !sea.struct<f32, i8>
  %x = sea.nondet "x" [3] : f32
  sea.loop iter(%s0 : !sea.struct<f32, i8>) ins(%x : f32) exits [^done] {
  ^h(%s: !sea.struct<f32, i8>, %y: f32):
    %c = sea.struct.extract %s[1] : !sea.struct<f32, i8> -> i8
    %acc = sea.struct.extract %s[0] : !sea.struct<f32, i8> -> f32
    %three = sea.const 3 : i8
    %lt = sea.icmp ult, %c, %three : i8
    sea.cond_br %lt, ^b, ^o
  ^b:
    %one = sea.const 1 : i8
    %c1 = sea.add %c, %one : i8
    %a1 = sea.fp.add to_nearest_even %acc, %y : f32
    %s1 = sea.struct.create %a1, %c1 : f32, i8 -> !sea.struct<f32, i8>
    sea.loop.next %s1 : !sea.struct<f32, i8>
  ^o:
    sea.loop.exit 0 (%acc : f32)
  }
^done(%r: f32):
  sea.print "p" %r : f32
  %want = sea.const 1.0 : f32
  %eq = sea.fp.cmp oeq, %r, %want : f32
  sea.assert %eq
  sea.halt
}
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
