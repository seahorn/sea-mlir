// sea-promote-allocas keeps an object in memory, with a counted reason,
// for each way its pointer may escape the syntactic check
// (docs/design/PromoteAllocas.md): one program per reason, each with a
// decoy object that stays (and its accesses), next to a private cell that
// is promoted where the reason is per object.
// RUN: sea-opt --mlir-disable-threading --sea-promote-allocas %s 2>%t.err | FileCheck %s
// RUN: FileCheck %s --check-prefix=STAT < %t.err
// RUN: FileCheck %s --check-prefix=WARN < %t.err
// RUN: FileCheck %s --check-prefix=QUIET --implicit-check-not=[promote.kept-symbolic-offset] --implicit-check-not=[promote.kept-range-op] --implicit-check-not=[promote.kept-size] --implicit-check-not=[promote.kept-box-body] --implicit-check-not=[promote.kept-width] < %t.err
// RUN: sea-opt --mlir-disable-threading --sea-promote-allocas --log=promote.kept-array:2 %s 2>&1 >/dev/null | FileCheck %s --check-prefix=LOG

// A private cell beside each per-object decoy is promoted.
// STAT-DAG: promote: program=stored objects=3 promoted=1 kept=2
// STAT-DAG: promote.kept: program=stored reason=stored count=1
// STAT-DAG: promote.kept: program=stored reason=pointer count=1
// STAT-DAG: promote.kept: program=passed reason=passed count=2
// STAT-DAG: promote.kept: program=compared reason=compared count=1
// STAT-DAG: promote.kept: program=converted reason=converted count=1
// STAT-DAG: promote.kept: program=rangeop reason=range-op count=1
// STAT-DAG: promote.kept: program=tracked reason=tracked count=2
// STAT-DAG: promote.kept: program=printed reason=printed count=1
// STAT-DAG: promote.kept: program=boxbody reason=box-body count=1
// STAT-DAG: promote.kept: program=symoff reason=symbolic-offset count=1
// STAT-DAG: promote.kept: program=oob reason=out-of-bounds count=3
// STAT-DAG: promote.kept: program=width reason=width count=1
// STAT-DAG: promote.kept: program=layout reason=layout count=1
// STAT-DAG: promote.kept: program=memories reason=memories count=1
// STAT-DAG: promote.kept: program=shadow reason=shadow count=1
// STAT-DAG: promote.kept: program=other reason=other count=1
// STAT-DAG: promote.kept: program=size reason=size count=1
// STAT-DAG: promote.kept: program=loopop reason=loop-op count=1
// STAT-DAG: promote: program=inttoptr objects=1 promoted=0 kept=1
// STAT-DAG: promote.kept: program=inttoptr reason=int-to-ptr count=1
// STAT-DAG: promote.kept: program=nonlinear reason=non-linear count=1
// STAT-DAG: promote.kept: program=root reason=root count=2
// STAT-DAG: promote: program=addr objects=1 promoted=1 kept=0
// STAT-DAG: promote.kept: program=alignword reason=layout count=1
// STAT-DAG: promote.kept: program=loopmem reason=loop-op count=1
// STAT-DAG: promote.kept: program=irreducible reason=irreducible count=1

// One warning per kind; repeats summarized.
// WARN-DAG: [promote.kept-stored]
// WARN-DAG: [promote.kept-passed]
// WARN-DAG: [promote.kept-loop-op]
// WARN-DAG: [promote.kept-int-to-ptr]
// WARN-DAG: [promote.kept-non-linear]
// WARN-DAG: [promote.kept-root]

// The reasons that only say the object is an array (symbolic-offset,
// range-op, size, box-body, width) are no warnings: the count lines above
// and the log event promote.kept-array report them.
// QUIET: promote: program=stored
// LOG-DAG: log: promote.kept-array kept object=alloca.1 reason=range-op
// LOG-DAG: log: promote.kept-array kept object=alloca.1 reason=box-body
// LOG-DAG: log: promote.kept-array kept object=alloca.1 reason=symbolic-offset
// LOG-DAG: log: promote.kept-array kept object=alloca.1 reason=width
// LOG-DAG: log: promote.kept-array kept object=alloca.2 reason=size

!m = !sea.mem<!sea.ptr<64>, i8>

// The decoy's pointer is stored (into a sink, whose pointer store keeps it:
// pointer); the private cell %c is promoted.
// CHECK-LABEL: sea.program @stored
// CHECK: seaimp.var
// CHECK: sea.store {{.*}} : !sea.mem<!sea.ptr<64>, i8>, !sea.ptr<64>
sea.program @stored {
  %c8 = sea.const 8 : i64
  %m0 = sea.mem.nondet "m" [0] : !m
  %d = sea.alloca %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %sink = sea.alloca %c8 align 8 [2] : i64 -> !sea.ptr<64>
  %c = sea.alloca %c8 align 8 [3] : i64 -> !sea.ptr<64>
  %m1 = sea.store %m0[%sink], %d inplace : !m, !sea.ptr<64>
  %v = sea.nondet "v" [4] : i32
  %m2 = sea.store %m1[%c], %v inplace : !m, i32
  %x = sea.load %m2[%c] : !m -> i32
  sea.print "x" %x : i32
  sea.halt
}

sea.program @passed {
  %c8 = sea.const 8 : i64
  %m0 = sea.mem.nondet "m" [0] : !m
  %a = sea.alloca %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %b = sea.alloca %c8 align 8 [2] : i64 -> !sea.ptr<64>
  %k = sea.nondet "k" [3] : i1
  %p = sea.select %k, %a, %b : !sea.ptr<64>
  %x = sea.load %m0[%p] : !m -> i32
  sea.print "x" %x : i32
  sea.halt
}

sea.program @compared {
  %c8 = sea.const 8 : i64
  %m0 = sea.mem.nondet "m" [0] : !m
  %a = sea.alloca %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %n = sea.ptr.null : !sea.ptr<64>
  %e = sea.ptr.cmp eq, %a, %n : !sea.ptr<64>
  sea.print "e" %e : i1
  sea.halt
}

sea.program @converted {
  %c8 = sea.const 8 : i64
  %c4 = sea.const 4 : i64
  %m0 = sea.mem.nondet "m" [0] : !m
  %a = sea.alloca %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %a4 = sea.ptr.add %a, %c4 : !sea.ptr<64>, i64
  %b = sea.ptr.base %a4 : !sea.ptr<64>
  %x = sea.load %m0[%b] : !m -> i32
  sea.print "x" %x : i32
  sea.halt
}

sea.program @rangeop {
  %c8 = sea.const 8 : i64
  %z = sea.const 0 : i8
  %m0 = sea.mem.nondet "m" [0] : !m
  %a = sea.alloca %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %m1 = sea.memset %m0[%a], %z, %c8 inplace : !m
  %x = sea.load %m1[%a] : !m -> i32
  sea.print "x" %x : i32
  sea.halt
}

sea.program @tracked {
  %c8 = sea.const 8 : i64
  %v = sea.const 1 : i32
  %m0 = sea.mem.nondet "m" [0] : !m
  %a = sea.alloca %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %b = sea.alloca %c8 align 8 [2] : i64 -> !sea.ptr<64>
  %m1 = sea.store %m0[%a], %v inplace tracked : !m, i32
  %f = sea.mem.is_modified %m1[%b] : !m
  sea.print "f" %f : i1
  sea.halt
}

sea.program @printed {
  %c8 = sea.const 8 : i64
  %c4 = sea.const 4 : i64
  %m0 = sea.mem.nondet "m" [0] : !m
  %a = sea.alloca %c8 align 8 [1] : i64 -> !sea.ptr<64>
  sea.print.mem "a" %m0[%a] : !m -> i32
  sea.halt
}

sea.program @boxbody {
  %c8 = sea.const 8 : i64
  %z = sea.const 0 : i8
  %m0 = sea.mem.nondet "m" [0] : !m
  %a = sea.alloca %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %all = sea.box.all (%i) = (0) to (%c8) {
    %x = sea.load %m0[%a] : !m -> i8
    %e = sea.icmp eq, %x, %z : i8
    sea.yield %e
  }
  sea.assert %all
  sea.halt
}

sea.program @symoff {
  %c8 = sea.const 8 : i64
  %m0 = sea.mem.nondet "m" [0] : !m
  %a = sea.alloca %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %o = sea.nondet "o" [2] : i64
  %p = sea.ptr.add %a, %o : !sea.ptr<64>, i64
  %x = sea.load %m0[%p] : !m -> i8
  sea.print "x" %x : i8
  sea.halt
}

// A load past the end, a pointer before the start (back in bounds), and a
// flagged GEP whose constant product breaks its promise.
sea.program @oob {
  %c8 = sea.const 8 : i64
  %c6 = sea.const 6 : i64
  %cm = sea.const -4 : i64
  %c4 = sea.const 4 : i64
  %m0 = sea.mem.nondet "m" [0] : !m
  %a = sea.alloca %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %a6 = sea.ptr.add %a, %c6 : !sea.ptr<64>, i64
  %x = sea.load %m0[%a6] : !m -> i32
  %b = sea.alloca %c8 align 8 [2] : i64 -> !sea.ptr<64>
  %bm = sea.ptr.add %b, %cm : !sea.ptr<64>, i64
  %b0 = sea.ptr.add %bm, %c4 : !sea.ptr<64>, i64
  %y = sea.load %m0[%b0] : !m -> i32
  %c = sea.alloca %c8 align 8 [3] : i64 -> !sea.ptr<64>
  %big = sea.const 4611686018427387904 : i64
  %cz = sea.ptr.index %c [%big, %big] strides [2, -2] offset 0 inbounds : !sea.ptr<64>, i64, i64
  %z = sea.load %m0[%cz] : !m -> i32
  sea.print "x" %x : i32
  sea.print "y" %y : i32
  sea.print "z" %z : i32
  sea.halt
}

sea.program @width {
  %c8 = sea.const 8 : i64
  %c1 = sea.const 1 : i64
  %v = sea.const 7 : i32
  %m0 = sea.mem.nondet "m" [0] : !m
  %a = sea.alloca %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %m1 = sea.store %m0[%a], %v inplace : !m, i32
  %a1 = sea.ptr.add %a, %c1 : !sea.ptr<64>, i64
  %x = sea.load %m1[%a1] : !m -> i8
  sea.print "x" %x : i8
  sea.halt
}

sea.program @layout {
  %c8 = sea.const 8 : i64
  %m0 = sea.mem.nondet "m" [0] : !sea.mem<!sea.ptr<64>, i32, unaligned>
  %a = sea.alloca %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %x = sea.load %m0[%a] : !sea.mem<!sea.ptr<64>, i32, unaligned> -> i32
  sea.print "x" %x : i32
  sea.halt
}

sea.program @memories {
  %c8 = sea.const 8 : i64
  %m0 = sea.mem.nondet "m" [0] : !m
  %q0 = sea.mem.nondet "q" [1] : !m
  %a = sea.alloca %c8 align 8 [2] : i64 -> !sea.ptr<64>
  %x = sea.load %m0[%a] : !m -> i32
  %y = sea.load %q0[%a] : !m -> i32
  sea.print "x" %x : i32
  sea.print "y" %y : i32
  sea.halt
}

sea.program @shadow {
  %c8 = sea.const 8 : i64
  %z = sea.const 0 : i8
  %s0 = sea.mem.const %z shadow : !m
  %a = sea.alloca %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %x = sea.load %s0[%a] : !m -> i8
  sea.print "x" %x : i8
  sea.halt
}

// A use with no classification (a seaimp region op on a sea.alloca's
// pointer): kept.
sea.program @other {
  %r = seaimp.var "r" [0] : !seaimp.var<!m>
  %c8 = sea.const 8 : i64
  %a = sea.alloca %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %x = seaimp.load %r[%a] : !seaimp.var<!m> -> i32
  sea.print "x" %x : i32
  sea.halt
}

sea.program @size {
  %n = sea.nondet "n" [0] : i64
  %m0 = sea.mem.nondet "m" [1] : !m
  %a = sea.alloca %n align 8 [2] : i64 -> !sea.ptr<64>
  %x = sea.load %m0[%a] : !m -> i8
  sea.print "x" %x : i8
  sea.halt
}

// The pointer passed into a sea.loop (a sea.loop body allocates nothing).
sea.program @loopop {
  %c8 = sea.const 8 : i64
  %c0 = sea.const 0 : i32
  %m0 = sea.mem.nondet "m" [0] : !m
  %a = sea.alloca %c8 align 8 [1] : i64 -> !sea.ptr<64>
  sea.loop iter(%c0 : i32) ins(%a, %m0 : !sea.ptr<64>, !m) exits [^done] {
  ^head(%i: i32, %a_: !sea.ptr<64>, %m: !m):
    %x = sea.load %m[%a_] : !m -> i32
    %z = sea.const 0 : i32
    %e = sea.icmp eq, %x, %z : i32
    sea.cond_br %e, ^next, ^out
  ^next:
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1 : i32
  ^out:
    sea.loop.exit 0
  }
^done:
  sea.halt
}

sea.program @inttoptr {
  %c8 = sea.const 8 : i64
  %m0 = sea.mem.nondet "m" [0] : !m
  %a = sea.alloca %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %x = sea.load %m0[%a] : !m -> i32
  %z = sea.const 0 : i64
  %np = sea.ptr.from_int %z : i64 to !sea.ptr<64>
  sea.print "x" %x : i32
  sea.halt
}

// A load of the root after it was consumed (an earlier version).
sea.program @nonlinear {
  %c8 = sea.const 8 : i64
  %v = sea.const 1 : i32
  %m0 = sea.mem.nondet "m" [0] : !m
  %a = sea.alloca %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %m1 = sea.store %m0[%a], %v inplace : !m, i32
  %x = sea.load %m0[%a] : !m -> i32
  sea.print "x" %x : i32
  sea.halt
}

// A root outside the entry block, and a sea.mem.const of a non-constant.
sea.program @root {
  %c8 = sea.const 8 : i64
  %a = sea.alloca %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %b = sea.alloca %c8 align 8 [2] : i64 -> !sea.ptr<64>
  %n = sea.nondet "n" [3] : i8
  %q0 = sea.mem.const %n : !m
  %y = sea.load %q0[%b] : !m -> i32
  sea.print "y" %y : i32
  sea.br ^bb1
^bb1:
  %m0 = sea.mem.nondet "m" [0] : !m
  %x = sea.load %m0[%a] : !m -> i32
  sea.print "x" %x : i32
  sea.halt
}

// Addresses cannot reach an object: addr.from_int in the program does not
// keep it.
sea.program @addr {
  %c8 = sea.const 8 : i64
  %m0 = sea.mem.nondet "m" [0] : !m
  %a = sea.alloca %c8 align 8 [1] : i64 -> !sea.ptr<64>
  %x = sea.load %m0[%a] : !m -> i32
  %k = sea.const 16 : i64
  %ad = sea.addr.from_int %k : i64 to !sea.addr<64>
  sea.print "x" %x : i32
  sea.halt
}

// An aligned word memory and an object aligned below the word: the
// interpreter refuses its accesses (misaligned words), so they must stay.
sea.program @alignword {
  %c8 = sea.const 8 : i64
  %m0 = sea.mem.nondet "m" [0] : !sea.mem<!sea.ptr<64>, i32, aligned>
  %a = sea.alloca %c8 align 1 [1] : i64 -> !sea.ptr<64>
  %x = sea.load %m0[%a] : !sea.mem<!sea.ptr<64>, i32, aligned> -> i32
  sea.print "x" %x : i32
  sea.halt
}

// The memory comes out of a sea.loop at its exit: loop-op. (sea.loop is
// the only op besides roots and updates that makes a memory version; a
// memory is no register value for select, call or sea.func, so the
// non-linear case "a version made by another op" has no program today.)
sea.program @loopmem {
  %c8 = sea.const 8 : i64
  %c0 = sea.const 0 : i32
  %v = sea.const 5 : i32
  %m0 = sea.mem.nondet "m" [0] : !m
  %a = sea.alloca %c8 align 8 [1] : i64 -> !sea.ptr<64>
  sea.loop iter(%m0 : !m) exits [^done] {
  ^head(%m: !m):
    sea.loop.exit 0 (%m : !m)
  }
^done(%mf: !m):
  %m1 = sea.store %mf[%a], %v inplace : !m, i32
  %x = sea.load %m1[%a] : !m -> i32
  sea.print "x" %x : i32
  sea.halt
}

// An object allocated in a block of an irreducible CFG (two entries into
// the cycle ^a <-> ^b): the interpreter runs it without loop contexts.
sea.program @irreducible {
  %c4 = sea.const 4 : i64
  %m0 = sea.mem.nondet "m" [0] : !m
  %k0 = sea.nondet "k" [2] : i1
  sea.cond_br %k0, ^a(%m0 : !m), ^b(%m0 : !m)
^a(%ma: !m):
  %o = sea.alloca %c4 align 4 [1] : i64 -> !sea.ptr<64>
  %x = sea.load %ma[%o] : !m -> i32
  sea.print "x" %x : i32
  %k1 = sea.nondet "k1" [3] : i1
  sea.cond_br %k1, ^b(%ma : !m), ^done
^b(%mb: !m):
  %k2 = sea.nondet "k2" [4] : i1
  sea.cond_br %k2, ^a(%mb : !m), ^done
^done:
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
