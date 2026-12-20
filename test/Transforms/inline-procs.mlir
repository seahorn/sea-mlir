// RUN: sea-opt %s --sea-inline-procs | FileCheck %s
// RUN: sea-opt %s --sea-inline-procs --mlir-print-debuginfo --mlir-print-local-scope | FileCheck %s --check-prefix=LOC

// sea-inline-procs (docs/design/Procedures.md, section 3): each seaimp.call
// becomes a copy of the callee's lowered body; the procedures are dropped.

// CHECK-NOT: seaimp.proc
// LOC-NOT: seaimp.proc

// Several returns: the call's block is split after the call, the copied
// entry block merged into it, each seaimp.return a branch to the
// continuation, whose argument is the result. Copied blocks come right
// after the call's block, in the callee's order, then the continuation.
seaimp.proc @clamp(%x: i32, %hi: i32) -> i32 {
  %gt = sea.icmp sgt, %x, %hi : i32
  sea.cond_br %gt, ^big, ^small
^big:
  seaimp.return %hi : i32
^small:
  seaimp.return %x : i32
}

// CHECK-LABEL: sea.program @returns
// CHECK: %[[A:.*]] = sea.nondet "a" [0] : i32
// CHECK: %[[B:.*]] = sea.nondet "b" [1] : i32
// CHECK: %[[GT:.*]] = sea.icmp sgt, %[[A]], %[[B]] : i32
// CHECK: sea.cond_br %[[GT]], ^[[BIG:.*]], ^[[SMALL:[^ ]*]]
// CHECK: ^[[BIG]]:
// CHECK-NEXT: sea.br ^[[CONT:.*]](%[[B]] : i32)
// CHECK: ^[[SMALL]]:
// CHECK-NEXT: sea.br ^[[CONT]](%[[A]] : i32)
// CHECK: ^[[CONT]](%[[R:.*]]: i32):
// CHECK-NEXT: %[[OK:.*]] = sea.icmp sle, %[[R]], %[[B]] : i32
// CHECK-NEXT: sea.assert %[[OK]]
// CHECK-NEXT: sea.halt
sea.program @returns {
  %a = sea.nondet "a" [0] : i32
  %b = sea.nondet "b" [1] : i32
  %r = seaimp.call @clamp(%a, %b) : (i32, i32) -> i32
  %ok = sea.icmp sle, %r, %b : i32
  sea.assert %ok
  sea.halt
}

// No return: the procedure always blocks, the continuation has no
// predecessor.
seaimp.proc @stop() {
  %f = sea.const 0 : i1
  sea.assume %f
  sea.br ^spin
^spin:
  sea.br ^spin
}

// CHECK-LABEL: sea.program @no_return
// CHECK: %[[F:.*]] = sea.const false
// CHECK-NEXT: sea.assume %[[F]]
// CHECK-NEXT: sea.br ^[[SPIN:.*]]
// CHECK: ^[[SPIN]]:
// CHECK-NEXT: sea.br ^[[SPIN]]
// CHECK: ^{{.*}}:  // no predecessors
// CHECK-NEXT: sea.halt
sea.program @no_return {
  seaimp.call @stop() : () -> ()
  sea.halt
}

// Site numbering: the copies' sites are fresh, from one past the program's
// largest site (here 5), in call order, and within a copy in the callee's
// order. The initial value of an unset variable is made at the
// procedure's entry (the lowering of the procedure), so it comes first.
seaimp.proc @two(%x: i8) -> i8 {
  %v = seaimp.var "v" [7] : !seaimp.var<i8>
  %a = sea.nondet "first" [3] : i8
  %b = sea.nondet "second" [0] : i8
  %s = sea.add %a, %b : i8
  %i = seaimp.get %v : !seaimp.var<i8>
  %t = sea.add %s, %i : i8
  seaimp.return %t : i8
}

// CHECK-LABEL: sea.program @sites
// CHECK: sea.nondet "p" [5] : i8
// CHECK: sea.nondet "v" [6] : i8
// CHECK-NEXT: sea.nondet "first" [7] : i8
// CHECK-NEXT: sea.nondet "second" [8] : i8
// CHECK: sea.nondet "v" [9] : i8
// CHECK-NEXT: sea.nondet "first" [10] : i8
// CHECK-NEXT: sea.nondet "second" [11] : i8
sea.program @sites {
  %p = sea.nondet "p" [5] : i8
  %q = sea.nondet "q" [2] : i8
  %r1 = seaimp.call @two(%p) : (i8) -> i8
  %r2 = seaimp.call @two(%q) : (i8) -> i8
  sea.halt
}

// A callee with a CFG loop: the loop is copied as it is (sea-unroll sees it
// as a loop of the program).
seaimp.proc @count(%n: i8) -> i8 {
  %z = sea.const 0 : i8
  sea.br ^head(%z : i8)
^head(%i: i8):
  %lt = sea.icmp ult, %i, %n : i8
  sea.cond_br %lt, ^body, ^done
^body:
  %one = sea.const 1 : i8
  %j = sea.add %i, %one : i8
  sea.br ^head(%j : i8)
^done:
  seaimp.return %i : i8
}

// CHECK-LABEL: sea.program @callee_loop
// CHECK: sea.br ^[[HEAD:[^(]*]](
// CHECK: ^[[HEAD]](%[[I:.*]]: i8):
// CHECK: sea.cond_br %{{.*}}, ^[[BODY:.*]], ^[[DONE:[^ ]*]]
// CHECK: ^[[BODY]]:
// CHECK: sea.br ^[[HEAD]](
// CHECK: ^[[DONE]]:
// CHECK-NEXT: sea.br ^[[CONT:[^(]*]](%[[I]] : i8)
// CHECK: ^[[CONT]](%{{.*}}: i8):
// CHECK-NEXT: sea.halt
sea.program @callee_loop {
  %n = sea.nondet "n" [0] : i8
  %r = seaimp.call @count(%n) : (i8) -> i8
  sea.halt
}

// A call in a loop body and a call in a loop head: the head's block is
// split, the back edge still targets its first part.
seaimp.proc @inc(%x: i8) -> i8 {
  %d = sea.nondet "d" [0] : i8
  %s = sea.add %x, %d : i8
  seaimp.return %s : i8
}

// CHECK-LABEL: sea.program @in_loops
// CHECK: sea.br ^[[H:[^(]*]](
// CHECK: ^[[H]](%[[X:[^:]*]]: i8):
// CHECK-NEXT: sea.nondet "d" [2] : i8
// CHECK-NEXT: sea.add %[[X]]
// CHECK-NEXT: sea.br ^[[HC:[^(]*]](
// CHECK: ^[[HC]](%{{.*}}: i8):
// CHECK: sea.cond_br %{{.*}}, ^[[B:.*]], ^[[OUT:[^ ]*]]
// CHECK: ^[[B]]:
// CHECK-NEXT: sea.nondet "d" [3] : i8
// CHECK-NEXT: sea.add
// CHECK-NEXT: sea.br ^[[BC:[^(]*]](
// CHECK: ^[[BC]](%[[Y:.*]]: i8):
// CHECK-NEXT: sea.br ^[[H]](%[[Y]] : i8)
// CHECK: ^[[OUT]]:
// CHECK-NEXT: sea.halt
sea.program @in_loops {
  %n = sea.nondet "n" [1] : i8
  sea.br ^head(%n : i8)
^head(%x: i8):
  %h = seaimp.call @inc(%x) : (i8) -> i8
  %c = sea.const 100 : i8
  %lt = sea.icmp ult, %h, %c : i8
  sea.cond_br %lt, ^body, ^out
^body:
  %y = seaimp.call @inc(%h) : (i8) -> i8
  sea.br ^head(%y : i8)
^out:
  sea.halt
}

// Locations: every copied op is callsite(<its position in the callee> at
// <the call>), the continuation's arguments are at the call. The lines are
// those of this file above.
// LOC-LABEL: sea.program @returns
// LOC: sea.icmp sgt, {{.*}} loc(callsite("{{.*}}inline-procs.mlir":15:9 at "{{.*}}inline-procs.mlir":39:8))
// LOC: sea.br ^bb3(%{{.*}} : i32) loc(callsite("{{.*}}inline-procs.mlir":18:3 at "{{.*}}inline-procs.mlir":39:8))
// LOC: ^bb3(%{{.*}}: i32 loc("{{.*}}inline-procs.mlir":39:8)):
// LOC-LABEL: sea.program @in_loops
// LOC: sea.nondet "d" [2] : i8 loc(callsite("{{.*}}inline-procs.mlir":133:8 at "{{.*}}inline-procs.mlir":158:8))
// LOC: sea.nondet "d" [3] : i8 loc(callsite("{{.*}}inline-procs.mlir":133:8 at "{{.*}}inline-procs.mlir":163:8))

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
