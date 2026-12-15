// RUN: sea-opt --split-input-file --log=lift.loops --sea-lift-loops %s 2> %t.err | FileCheck %s
// RUN: FileCheck %s --check-prefix=LOG --implicit-check-not='[lift.' < %t.err
// sea-lift-loops drops trivial block arguments before lifting: an
// argument whose incoming values are all one value v or the argument
// itself is v (docs/design/PureLoops.md, "Lifting CFG loops"). A memory
// the loop only reads, threaded through the head unchanged, is then an
// input of the sea.loop, not a state component. Arguments with two
// incoming values and the exit arguments of loop-closed form stay.

// A memory threaded through the head and passed back unchanged; the
// loop loads from it. The state is the counter alone; the memory is an
// input, read in place.
// CHECK-LABEL: sea.program @threaded
// CHECK: %[[M0:.*]] = sea.mem.nondet "m"
// CHECK: sea.loop iter(%{{.*}} : i64) ins({{.*}}%[[M0]]{{.*}})
// CHECK: ^bb0(%{{.*}}: i64, {{.*}}):
// CHECK: sea.loop.next %{{[0-9]+}} : i64
// LOG: log: lift.loops lifted=1 refused=0 trivial-args=1
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @threaded {
  %n = sea.nondet "n" [1] : i64
  %sz = sea.const 32 : i64
  %t = sea.alloca %sz align 8 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %c0 = sea.const 0 : i64
  sea.br ^h(%c0, %m0 : i64, !m)
^h(%i: i64, %m: !m):
  %lt = sea.icmp ult, %i, %n : i64
  sea.cond_br %lt, ^b, ^x
^b:
  %p = sea.ptr.add %t, %i : !sea.ptr<64>, i64
  %v = sea.load %m[%p] : !m -> i64
  %i1 = sea.add %i, %v : i64
  sea.br ^h(%i1, %m : i64, !m)
^x:
  sea.halt
}

// -----

// A chain: the inner head's memory is the outer head's (passed
// unchanged), the inner exit carries it out in loop-closed form, and the
// outer back edge passes that. Dropping the inner argument makes the exit
// argument trivial (the outer head's argument, defined in the outer
// loop), and that makes the outer one trivial: three drops, to the entry
// memory.
// CHECK-LABEL: sea.program @chain
// CHECK: %[[M0:.*]] = sea.mem.nondet "m"
// CHECK: sea.loop iter(%{{.*}} : i64) ins({{.*}}%[[M0]]{{.*}})
// CHECK: sea.loop iter(%{{.*}} : i64) ins(
// LOG: log: lift.loops lifted=2 refused=0 trivial-args=3
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @chain {
  %n = sea.nondet "n" [1] : i64
  %sz = sea.const 32 : i64
  %t = sea.alloca %sz align 8 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %c0 = sea.const 0 : i64
  %c1 = sea.const 1 : i64
  sea.br ^oh(%c0, %m0 : i64, !m)
^oh(%i: i64, %m: !m):
  %lt = sea.icmp ult, %i, %n : i64
  sea.cond_br %lt, ^ih(%c0, %m : i64, !m), ^x
^ih(%j: i64, %mi: !m):
  %p = sea.ptr.add %t, %j : !sea.ptr<64>, i64
  %v = sea.load %mi[%p] : !m -> i64
  %lt2 = sea.icmp ult, %j, %v : i64
  %j1 = sea.add %j, %c1 : i64
  sea.cond_br %lt2, ^ih(%j1, %mi : i64, !m), ^ie(%mi : !m)
^ie(%me: !m):
  %i1 = sea.add %i, %c1 : i64
  sea.br ^oh(%i1, %me : i64, !m)
^x:
  sea.halt
}

// -----

// Not trivial: the head's second argument gets %a on entry and %b on the
// back edge; it stays a state component.
// CHECK-LABEL: sea.program @two_values
// CHECK: sea.loop iter(%{{.*}}, %{{.*}} : i64, i64)
// LOG: log: lift.loops lifted=1 refused=0 trivial-args=0
sea.program @two_values {
  %n = sea.nondet "n" [1] : i64
  %a = sea.nondet "a" [2] : i64
  %b = sea.nondet "b" [3] : i64
  %c0 = sea.const 0 : i64
  %c1 = sea.const 1 : i64
  sea.br ^h(%c0, %a : i64, i64)
^h(%i: i64, %y: i64):
  %lt = sea.icmp ult, %i, %n : i64
  sea.cond_br %lt, ^b, ^x
^b:
  %i1 = sea.add %i, %y : i64
  sea.br ^h(%i1, %b : i64, i64)
^x:
  sea.halt
}

// -----

// Loop-closed form is kept: the exit block's argument carries the
// counter out of the loop (one incoming value, defined in the loop); it
// is not dropped, and the loop is lifted with it as its exit value.
// CHECK-LABEL: sea.program @lcssa
// CHECK: sea.loop iter(%{{.*}} : i64) {{.*}}exits[^[[X:bb[0-9]+]]]
// CHECK: ^[[X]](%[[R:.*]]: i64):
// CHECK: sea.print "i" %[[R]]
// LOG: log: lift.loops lifted=1 refused=0 trivial-args=0
sea.program @lcssa {
  %n = sea.nondet "n" [1] : i64
  %c0 = sea.const 0 : i64
  %c1 = sea.const 1 : i64
  sea.br ^h(%c0 : i64)
^h(%i: i64):
  %lt = sea.icmp ult, %i, %n : i64
  sea.cond_br %lt, ^b, ^x(%i : i64)
^b:
  %i1 = sea.add %i, %c1 : i64
  sea.br ^h(%i1 : i64)
^x(%r: i64):
  sea.print "i" %r : i64
  sea.halt
}

// -----

// Kept for the memory rules: the loop updates the threaded memory %m (a
// plain store, result unused) and passes it back unchanged through ^r.
// Dropping ^r's argument would make the feedback edge pass a version the
// store consumed, and dropping the head's would make the store consume an
// input; the sea.loop rules forbid both. Both stay, and the loop is
// lifted with %m as state.
// CHECK-LABEL: sea.program @updated
// CHECK: sea.loop iter(%{{.*}} : !sea.mem<!sea.addr<64>, i8>)
// LOG: log: lift.loops lifted=1 refused=0 trivial-args=0
!m = !sea.mem<!sea.addr<64>, i8>
sea.program @updated {
  %m0 = sea.mem.nondet "m" [1] : !m
  %z = sea.const 0 : i64
  %p = sea.addr.from_int %z : i64 to !sea.addr<64>
  %v = sea.const 1 : i8
  sea.br ^h(%m0 : !m)
^h(%m: !m):
  %m1 = sea.store %m[%p], %v : !m, i8
  %c = sea.nondet "c" [2] : i1
  sea.cond_br %c, ^r(%m : !m), ^x
^r(%y: !m):
  sea.br ^h(%y : !m)
^x:
  sea.halt
}

// -----

// The threaded memory is also updated on an error path that halts (a
// consumer of it that never reaches the loop): dropped, an input.
// CHECK-LABEL: sea.program @error_path
// CHECK: %[[M0:.*]] = sea.mem.nondet "m"
// CHECK: sea.loop iter(%{{.*}} : i64) ins({{.*}}%[[M0]]{{.*}})
// LOG: log: lift.loops lifted=1 refused=0 trivial-args=1
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @error_path {
  %n = sea.nondet "n" [1] : i64
  %sz = sea.const 32 : i64
  %t = sea.alloca %sz align 8 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %c0 = sea.const 0 : i64
  %bad = sea.nondet "bad" [4] : i1
  sea.cond_br %bad, ^err, ^pre
^err:
  %me = sea.store %m0[%t], %c0 : !m, i64
  sea.halt
^pre:
  sea.br ^h(%c0, %m0 : i64, !m)
^h(%i: i64, %m: !m):
  %lt = sea.icmp ult, %i, %n : i64
  sea.cond_br %lt, ^b, ^x
^b:
  %p = sea.ptr.add %t, %i : !sea.ptr<64>, i64
  %v = sea.load %m[%p] : !m -> i64
  %i1 = sea.add %i, %v : i64
  sea.br ^h(%i1, %m : i64, !m)
^x:
  sea.halt
}

// -----

// Kept: the threaded memory is updated in place before the loop, on a path
// into it. As an input it would not be the current version at entry.
// CHECK-LABEL: sea.program @consumed_before
// CHECK: sea.loop iter(%{{.*}}, %{{.*}} : i64, !sea.mem<!sea.ptr<64>, i8>)
// LOG: log: lift.loops lifted=1 refused=0 trivial-args=0
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @consumed_before {
  %n = sea.nondet "n" [1] : i64
  %sz = sea.const 32 : i64
  %t = sea.alloca %sz align 8 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %c0 = sea.const 0 : i64
  %c1 = sea.const 1 : i64
  %bad = sea.nondet "bad" [4] : i1
  sea.cond_br %bad, ^w, ^pre
^w:
  %me = sea.store %m0[%t], %c0 inplace : !m, i64
  sea.br ^pre
^pre:
  sea.br ^h(%c0, %m0 : i64, !m)
^h(%i: i64, %m: !m):
  %lt = sea.icmp ult, %i, %n : i64
  sea.cond_br %lt, ^b, ^x
^b:
  %p = sea.ptr.add %t, %i : !sea.ptr<64>, i64
  %v = sea.load %m[%p] : !m -> i64
  %i1 = sea.add %i, %c1 : i64
  sea.br ^h(%i1, %m : i64, !m)
^x:
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
