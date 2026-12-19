// RUN: sea-opt --pass-pipeline='builtin.module(sea-summarize-loops)' %s 2>%t.err | FileCheck %s
// RUN: FileCheck %s --check-prefix=WARN < %t.err

// sea-summarize-loops (docs/design/PureLoops.md, "Formal semantics and
// summaries", D6, D8): a sea.loop with a summary -> Init (assert Inv(s0)),
// a fresh state at context [*] with Inv assumed, one copy of the body
// whose sites read at [*], Step (assert Inv(s'), then blocked) on
// loop.next, and on an exit with Post_j: assert Post_j(x, s0, v), fresh
// v' at [*], assume Post_j(x, s0, v'). Fresh sites come after every site
// of the program. Loops the first slice does not handle stay, with a
// warning each.

!m = !sea.mem<!sea.addr<64>, i8>

// CHECK-LABEL: sea.program @count attributes {sea.summarized = 1 : i64}
// CHECK: %[[N:.*]] = sea.nondet "n" [1] : i32
// CHECK: %[[Z:.*]] = sea.const 0 : i32
// CHECK: %[[I0:.*]] = sea.icmp ule, %[[Z]], %[[N]] : i32
// CHECK: sea.assert %[[I0]]
// CHECK: %[[S:.*]] = sea.nondet "sea.summary.state" [3] ctx [*] : i32
// CHECK: %[[I1:.*]] = sea.icmp ule, %[[S]], %[[N]] : i32
// CHECK: sea.assume %[[I1]]
// CHECK: sea.br ^[[H:.*]](%[[S]] : i32)
// CHECK: ^[[H]](%[[I:.*]]: i32):
// CHECK: sea.nondet "x" [2] ctx [*] : i32
// CHECK: %[[I2:.*]] = sea.icmp ule, %{{.*}}, %[[N]] : i32
// CHECK-NEXT: sea.assert %[[I2]]
// CHECK-NEXT: sea.unreachable
// CHECK: %[[P0:.*]] = sea.icmp eq, %[[I]], %[[N]] : i32
// CHECK-NEXT: sea.assert %[[P0]]
// CHECK-NEXT: %[[V:.*]] = sea.nondet "sea.summary.exit" [4] ctx [*] : i32
// CHECK-NEXT: %[[P1:.*]] = sea.icmp eq, %[[V]], %[[N]] : i32
// CHECK-NEXT: sea.assume %[[P1]]
// CHECK-NEXT: sea.br ^{{.*}}(%[[V]] : i32)
// CHECK-NOT: sea.loop
sea.program @count {
  %n = sea.nondet "n" [1] : i32
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) ins(%n : i32) exits [^done] {
  ^head(%i: i32, %n_: i32):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %x = sea.nondet "x" [2] : i32
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1 : i32
  ^out:
    sea.loop.exit 0 (%i : i32)
  } inv {
  ^bb0(%i: i32, %n_: i32):
    %ok = sea.icmp ule, %i, %n_ : i32
    sea.yield %ok
  } post 0 {
  ^bb0(%n_: i32, %i0: i32, %v: i32):
    %ok = sea.icmp eq, %v, %n_ : i32
    sea.yield %ok
  }
^done(%r: i32):
  sea.halt
}

// A memory state of integers: a fresh memory (sea.mem.nondet at [*]); an
// exit without Post continues with the body's value.
// CHECK-LABEL: sea.program @mem
// CHECK: sea.nondet "sea.summary.state" [2] ctx [*] : i32
// CHECK: %[[M:.*]] = sea.mem.nondet "sea.summary.state" [3] ctx [*]
// CHECK: sea.br ^{{.*}}(%{{.*}}, %[[M]] : i32,
// CHECK: sea.store
// CHECK: sea.unreachable
// CHECK: sea.br ^[[D:.*]](%{{.*}} : !sea.mem
// CHECK: ^[[D]](
sea.program @mem {
  %m0 = sea.mem.nondet "m" [1] : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %m0 : i32, !m) exits [^done] {
  ^head(%i: i32, %m: !m):
    %c4 = sea.const 4 : i32
    %lt = sea.icmp ult, %i, %c4 : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %i64 = sea.zext %i : i32 to i64
    %p = sea.addr.from_int %i64 : i64 to !sea.addr<64>
    %b = sea.trunc %i : i32 to i8
    %m1 = sea.store %m[%p], %b inplace : !m, i8
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  } inv {
  ^bb0(%i: i32, %m: !m):
    %c4 = sea.const 4 : i32
    %ok = sea.icmp ule, %i, %c4 : i32
    sea.yield %ok
  }
^done(%r: !m):
  sea.halt
}

// A loop in a CFG loop: its context is not a constant.
// WARN-DAG: sea.loop summary not used, the loop stays: the loop is in a sea.loop body or a CFG loop{{.*}}[summarize.nested]
// CHECK-LABEL: sea.program @in_cfg_loop
// CHECK: sea.loop
// CHECK: } inv {
sea.program @in_cfg_loop {
  %c0 = sea.const 0 : i32
  sea.br ^outer
^outer:
  %c = sea.nondet "c" [1] : i1
  sea.loop iter(%c0 : i32) exits [^next] {
  ^h(%i: i32):
    sea.loop.exit 0
  } inv {
  ^bb0(%i: i32):
    %t = sea.const 1 : i1
    sea.yield %t
  }
^next:
  sea.cond_br %c, ^outer, ^end
^end:
  sea.halt
}

// A nested sea.loop in the body.
// WARN-DAG: the body holds a sea.loop{{.*}}[summarize.inner-loop]
// CHECK-LABEL: sea.program @inner
// CHECK: sea.loop
// CHECK: } inv {
sea.program @inner {
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) exits [^end] {
  ^h(%i: i32):
    sea.loop exits [^x] {
      sea.loop.exit 0
    }
  ^x:
    sea.loop.exit 0
  } inv {
  ^bb0(%i: i32):
    %t = sea.const 1 : i1
    sea.yield %t
  }
^end:
  sea.halt
}

// A pointer state: no fresh pointer.
// WARN-DAG: neither an integer, a float nor a memory{{.*}}[summarize.state-type]
// CHECK-LABEL: sea.program @ptr_state
// CHECK: sea.loop
sea.program @ptr_state {
  %p = sea.ptr.null : !sea.ptr<64>
  sea.loop iter(%p : !sea.ptr<64>) exits [^end] {
  ^h(%q: !sea.ptr<64>):
    sea.loop.exit 0
  } inv {
  ^bb0(%q: !sea.ptr<64>):
    %t = sea.const 1 : i1
    sea.yield %t
  }
^end:
  sea.halt
}

// D8: a havocked memory, and the program stores a pointer.
// WARN-DAG: the program stores a pointer into memory{{.*}}[summarize.mem-pointer-pieces]
// CHECK-LABEL: sea.program @ptr_pieces
// CHECK: sea.loop
!pm = !sea.mem<!sea.ptr<64>, i8>
sea.program @ptr_pieces {
  %m0 = sea.mem.nondet "m" [1] : !pm
  %s = sea.const 8 : i64
  %a = sea.alloca %s align 8 [2] : i64 -> !sea.ptr<64>
  %m1 = sea.store %m0[%a], %a inplace : !pm, !sea.ptr<64>
  sea.loop iter(%m1 : !pm) exits [^end] {
  ^h(%m: !pm):
    sea.loop.exit 0
  } inv {
  ^bb0(%m: !pm):
    %t = sea.const 1 : i1
    sea.yield %t
  }
^end:
  sea.halt
}

// D8: a havocked memory, and the program tracks modifications.
// WARN-DAG: the program tracks modifications{{.*}}[summarize.mem-tracked]
// CHECK-LABEL: sea.program @tracked
// CHECK: sea.loop
sea.program @tracked {
  %m0 = sea.mem.nondet "m" [1] : !m
  %z = sea.const 0 : i64
  %p = sea.addr.from_int %z : i64 to !sea.addr<64>
  %b = sea.const 1 : i8
  %m1 = sea.store %m0[%p], %b inplace tracked : !m, i8
  sea.loop iter(%m1 : !m) exits [^end] {
  ^h(%m: !m):
    sea.loop.exit 0
  } inv {
  ^bb0(%m: !m):
    %t = sea.const 1 : i1
    sea.yield %t
  }
^end:
  sea.halt
}

// A shadow memory in the state, and in a post exit's values: its fresh
// value is an arbitrary shadow memory, `sea.mem.nondet ... shadow`
// (docs/design/ShadowMemories.md, section 11); a data memory's stays a data
// one. The program stores a pointer into a data memory: a shadow memory
// holds none, so no mem-pointer-pieces refusal.
// CHECK-LABEL: sea.program @shadow_state attributes {sea.summarized = 1 : i64}
// CHECK: sea.mem.nondet "sea.summary.state" [{{[0-9]+}}] ctx [*] shadow : !sea.mem<!sea.ptr<64>, i8>
// CHECK: sea.mem.nondet "sea.summary.exit" [{{[0-9]+}}] ctx [*] shadow : !sea.mem<!sea.ptr<64>, i8>
// CHECK-NOT: sea.loop {{.*}}{
sea.program @shadow_state {
  %z = sea.const 0 : i8
  %m0 = sea.mem.const %z shadow : !pm
  %d0 = sea.mem.nondet "d" [1] : !pm
  %s = sea.const 8 : i64
  %a = sea.alloca %s align 8 [2] : i64 -> !sea.ptr<64>
  %d1 = sea.store %d0[%a], %a inplace : !pm, !sea.ptr<64>
  sea.loop iter(%m0 : !pm) exits [^end] {
  ^h(%m: !pm):
    sea.loop.exit 0 (%m : !pm)
  } inv {
  ^bb0(%m: !pm):
    %t = sea.const 1 : i1
    sea.yield %t
  } post 0 {
  ^bb0(%pm0: !pm, %vm: !pm):
    %t = sea.const 1 : i1
    sea.yield %t
  }
^end(%r: !pm):
  sea.halt
}

// A data and a shadow memory in the state: one fresh value of each role.
// CHECK-LABEL: sea.program @shadow_and_data attributes {sea.summarized = 1 : i64}
// CHECK: sea.mem.nondet "sea.summary.state" [{{[0-9]+}}] ctx [*] : !sea.mem<!sea.addr<64>, i8>
// CHECK-NEXT: sea.mem.nondet "sea.summary.state" [{{[0-9]+}}] ctx [*] shadow : !sea.mem<!sea.addr<64>, i8>
sea.program @shadow_and_data {
  %z = sea.const 0 : i8
  %d0 = sea.mem.nondet "d" [1] : !m
  %m0 = sea.mem.const %z shadow : !m
  sea.loop iter(%d0, %m0 : !m, !m) exits [^end] {
  ^h(%d: !m, %m: !m):
    sea.loop.exit 0
  } inv {
  ^bb0(%d: !m, %m: !m):
    %t = sea.const 1 : i1
    sea.yield %t
  }
^end:
  sea.halt
}

// A memory that is a shadow memory on one path and a data memory on the
// other (sea-verify-shadow refuses it too, shadow.mixed-chain): no fresh
// value has both roles.
// WARN-DAG: shadow memory on some runs and a data memory on others{{.*}}[summarize.shadow-state]
// CHECK-LABEL: sea.program @mixed_state
// CHECK: sea.loop
sea.program @mixed_state {
  %z = sea.const 0 : i8
  %c = sea.nondet "c" [1] : i1
  %s0 = sea.mem.const %z shadow : !m
  %d0 = sea.mem.nondet "d" [2] : !m
  sea.cond_br %c, ^l(%s0 : !m), ^l(%d0 : !m)
^l(%m0: !m):
  sea.loop iter(%m0 : !m) exits [^end] {
  ^h(%m: !m):
    sea.loop.exit 0
  } inv {
  ^bb0(%m: !m):
    %t = sea.const 1 : i1
    sea.yield %t
  }
^end:
  sea.halt
}

// Two summarized loops in sequence: fresh sites continue across loops
// (state of the first, its exit value, state of the second), each read at
// [*]; the body sites keep theirs at [*].
// CHECK-LABEL: sea.program @two attributes {sea.summarized = 2 : i64}
// CHECK: sea.nondet "sea.summary.state" [3] ctx [*] : i32
// CHECK: sea.nondet "x" [2] ctx [*] : i32
// CHECK: sea.nondet "sea.summary.exit" [4] ctx [*] : i32
// CHECK: sea.nondet "sea.summary.state" [5] ctx [*] : i32
// CHECK-NOT: sea.loop {{.*}}{
sea.program @two {
  %n = sea.nondet "n" [1] : i32
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) ins(%n : i32) exits [^mid] {
  ^h(%i: i32, %n_: i32):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^b, ^o
  ^b:
    %x = sea.nondet "x" [2] : i32
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1 : i32
  ^o:
    sea.loop.exit 0 (%i : i32)
  } inv {
  ^bb0(%i: i32, %n_: i32):
    %ok = sea.icmp ule, %i, %n_ : i32
    sea.yield %ok
  } post 0 {
  ^bb0(%n_: i32, %i0: i32, %v: i32):
    %ok = sea.icmp eq, %v, %n_ : i32
    sea.yield %ok
  }
^mid(%r: i32):
  sea.loop iter(%r : i32) exits [^end] {
  ^h2(%j: i32):
    sea.loop.exit 0
  } inv {
  ^bb0(%j: i32):
    %t = sea.const 1 : i1
    sea.yield %t
  }
^end:
  sea.halt
}

// A loop without a summary is left alone.
// CHECK-LABEL: sea.program @plain {
// CHECK: sea.loop exits
sea.program @plain {
  sea.loop exits [^end] {
    sea.loop.exit 0
  }
^end:
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
