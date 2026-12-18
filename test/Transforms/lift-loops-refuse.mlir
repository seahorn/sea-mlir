// RUN: sea-opt --split-input-file --sea-lift-loops %s --log=warn.lift.memory-linearity:2 2>&1 >/dev/null | FileCheck %s
// RUN: sea-opt --split-input-file --sea-lift-loops %s 2>/dev/null | FileCheck %s --check-prefix=KEEP

// sea-lift-loops refuses visibly: one warning lift.<reason> per loop, and
// the loop (with its whole nest) stays a CFG loop.
// KEEP-NOT: sea.loop

// An irreducible CFG: every loop stays.
// CHECK: [lift.irreducible]
sea.program @irreducible {
  %c = sea.nondet "c" [1] : i1
  sea.cond_br %c, ^a, ^b
^a:
  %d = sea.nondet "d" [2] : i1
  sea.cond_br %d, ^b, ^x
^b:
  %e = sea.nondet "e" [3] : i1
  sea.cond_br %e, ^a, ^x
^x:
  sea.halt
}

// -----

// An object named in the loop.
// CHECK: 'sea.segment' creates or names an object in the loop{{.*}}[lift.allocation]
sea.program @allocation {
  %c = sea.nondet "c" [1] : i1
  sea.br ^h
^h:
  %s = sea.segment "heap.1" base 16 : i64 size 8 : i64 align 8 kind "heap" : !sea.addr<64>
  sea.cond_br %c, ^h, ^x
^x:
  sea.halt
}

// -----

// A site that already has a context (an unrolled copy).
// CHECK: [lift.site-context]
sea.program @site_context {
  sea.br ^h
^h:
  %c = sea.nondet "c" [1] ctx [0] : i1
  sea.cond_br %c, ^h, ^x
^x:
  sea.halt
}

// -----

// seaimp ops: the pass runs after sea-lower-seaimp.
// CHECK: [lift.seaimp]
sea.program @seaimp {
  %v = seaimp.var "v" [1] : !seaimp.var<i1>
  sea.br ^h
^h:
  %c = seaimp.get %v : !seaimp.var<i1>
  sea.cond_br %c, ^h, ^x
^x:
  sea.halt
}

// -----

// A value of the loop used after it without an exit argument.
// CHECK: run sea-lcssa first{{.*}}[lift.not-lcssa]
sea.program @not_lcssa {
  %z = sea.const 0 : i32
  sea.br ^h(%z : i32)
^h(%i: i32):
  %c = sea.nondet "c" [1] : i1
  %one = sea.const 1 : i32
  %i1 = sea.add %i, %one : i32
  sea.cond_br %c, ^h(%i1 : i32), ^x
^x:
  sea.print "i" %i1 : i32
  sea.halt
}

// -----

// A memory read in the loop that is also its initial state.
// CHECK: consumed before the loop is entered{{.*}}[lift.memory-linearity]
!m = !sea.mem<!sea.addr<64>, i8>
sea.program @state_and_input {
  %m0 = sea.mem.nondet "m" [1] : !m
  %z = sea.const 0 : i64
  %a = sea.addr.from_int %z : i64 to !sea.addr<64>
  sea.br ^h(%m0 : !m)
^h(%m: !m):
  %v = sea.load %m0[%a] : !m -> i8
  %m1 = sea.store %m[%a], %v inplace : !m, i8
  %c = sea.nondet "c" [2] : i1
  sea.cond_br %c, ^h(%m1 : !m), ^x(%m1 : !m)
^x(%mx: !m):
  sea.halt
}

// -----

// An exit that passes a version an earlier op of the iteration consumed.
// CHECK: that an earlier op of the iteration consumed{{.*}}[lift.memory-linearity]
!m = !sea.mem<!sea.addr<64>, i8>
sea.program @consumed_then_passed {
  %m0 = sea.mem.nondet "m" [1] : !m
  %z = sea.const 0 : i64
  %a = sea.addr.from_int %z : i64 to !sea.addr<64>
  %b = sea.const 1 : i8
  sea.br ^h(%m0 : !m)
^h(%m: !m):
  %m1 = sea.store %m[%a], %b inplace : !m, i8
  %c = sea.nondet "c" [2] : i1
  sea.cond_br %c, ^h(%m1 : !m), ^x(%m : !m)
^x(%mx: !m):
  sea.halt
}

// -----

// A memory input updated in the loop.
// CHECK: a memory input of the loop is consumed in it{{.*}}[lift.memory-linearity]
!m = !sea.mem<!sea.addr<64>, i8>
sea.program @input_updated {
  %m0 = sea.mem.nondet "m" [1] : !m
  %z = sea.const 0 : i64
  %a = sea.addr.from_int %z : i64 to !sea.addr<64>
  %b = sea.const 1 : i8
  sea.br ^h
^h:
  %m1 = sea.store %m0[%a], %b inplace : !m, i8
  %c = sea.nondet "c" [2] : i1
  sea.cond_br %c, ^h, ^x
^x:
  sea.halt
}

// -----

// An exit that passes one memory version twice.
// CHECK: an exit or feedback edge passes one memory version twice{{.*}}[lift.memory-linearity]
!m = !sea.mem<!sea.addr<64>, i8>
sea.program @passed_twice {
  %m0 = sea.mem.nondet "m" [1] : !m
  sea.br ^h(%m0 : !m)
^h(%m: !m):
  %c = sea.nondet "c" [2] : i1
  sea.cond_br %c, ^h(%m : !m), ^x(%m, %m : !m, !m)
^x(%ma: !m, %mb: !m):
  sea.halt
}

// -----

// A feedback edge that passes a memory input as the next state: the
// branch consumes the input in the loop.
// CHECK: a memory input of the loop is consumed in it{{.*}}[lift.memory-linearity]
!m = !sea.mem<!sea.addr<64>, i8>
sea.program @input_as_next_state {
  %m0 = sea.mem.nondet "m" [1] : !m
  %n0 = sea.mem.nondet "n" [2] : !m
  sea.br ^h(%m0 : !m)
^h(%m: !m):
  %c = sea.nondet "c" [3] : i1
  sea.cond_br %c, ^h(%n0 : !m), ^x(%m : !m)
^x(%mx: !m):
  sea.halt
}

// -----

// An unreachable block branches into the middle of the loop.
// CHECK: an unreachable block uses a value of the loop or branches into it{{.*}}[lift.dead-code]
sea.program @dead_code {
  sea.br ^h
^h:
  %c = sea.nondet "c" [1] : i1
  sea.cond_br %c, ^b, ^x
^b:
  sea.br ^h
^dead:
  sea.br ^b
^x:
  sea.halt
}

// -----

// A loop is lifted only with its whole nest: the inner loop updates the
// outer loop's state version, a memory input of the inner loop; the outer
// loop is fine by itself and stays too.
// CHECK: a memory input of the loop is consumed in it{{.*}}[lift.memory-linearity]
// CHECK: another loop of its nest is not lifted{{.*}}[lift.nest]
!m = !sea.mem<!sea.addr<64>, i8>
sea.program @nest {
  %m0 = sea.mem.nondet "m" [1] : !m
  %z = sea.const 0 : i64
  %a = sea.addr.from_int %z : i64 to !sea.addr<64>
  %b = sea.const 1 : i8
  sea.br ^oh(%m0 : !m)
^oh(%m: !m):
  %c = sea.nondet "c" [2] : i1
  sea.cond_br %c, ^ih, ^x(%m : !m)
^ih:
  %m1 = sea.store %m[%a], %b inplace : !m, i8
  %d = sea.nondet "d" [3] : i1
  sea.cond_br %d, ^ih, ^ol(%m1 : !m)
^ol(%mm: !m):
  sea.br ^oh(%mm : !m)
^x(%mx: !m):
  sea.halt
}

// -----

// An in-place update of %m, then a branch inside the loop forwards %m
// (the sea.loop verifier's in-place rule).
// CHECK: breaks a memory rule of the sea.loop verifier: {{.*}}updates it in place{{.*}}[lift.memory-linearity]
!m = !sea.mem<!sea.addr<64>, i8>
sea.program @inplace_then_forwarded {
  %m0 = sea.mem.nondet "m" [1] : !m
  %z = sea.const 0 : i64
  %a = sea.addr.from_int %z : i64 to !sea.addr<64>
  %b = sea.const 1 : i8
  %c = sea.nondet "c" [2] : i1
  sea.br ^h(%m0 : !m)
^h(%m: !m):
  %m1 = sea.store %m[%a], %b inplace : !m, i8
  sea.cond_br %c, ^r(%m : !m), ^x
^r(%y: !m):
  sea.br ^h(%y : !m)
^x:
  sea.halt
}

// -----

// The same in an outer loop, the old version passed to an inner loop: the
// inner loop is fine, the nest stays (lift.nest, shown once above).
// CHECK: breaks a memory rule of the sea.loop verifier: {{.*}}updates it in place{{.*}}[lift.memory-linearity]
!m = !sea.mem<!sea.addr<64>, i8>
sea.program @inplace_then_inner {
  %m0 = sea.mem.nondet "m" [1] : !m
  %z = sea.const 0 : i64
  %a = sea.addr.from_int %z : i64 to !sea.addr<64>
  %b = sea.const 1 : i8
  %c = sea.nondet "c" [2] : i1
  sea.br ^oh(%m0 : !m)
^oh(%m: !m):
  %m1 = sea.store %m[%a], %b inplace : !m, i8
  sea.cond_br %c, ^ih(%m : !m), ^x
^ih(%q: !m):
  %d = sea.nondet "d" [3] : i1
  sea.cond_br %d, ^ih(%q : !m), ^ol
^ol:
  sea.br ^oh(%m1 : !m)
^x:
  sea.halt
}

// -----

// An inner loop's exit edge passes the outer state %m (lifted, through a
// `.w` block that forwards it); its target updates the argument in place,
// then %m itself.
// CHECK: breaks a memory rule of the sea.loop verifier: {{.*}}updates it in place{{.*}}[lift.memory-linearity]
!m = !sea.mem<!sea.addr<64>, i8>
sea.program @inner_exit_forwards {
  %m0 = sea.mem.nondet "m" [1] : !m
  %c = sea.nondet "c" [2] : i1
  %d = sea.nondet "d" [3] : i1
  %a = sea.const 0 : i64
  %p = sea.addr.from_int %a : i64 to !sea.addr<64>
  %v = sea.const 1 : i8
  %z0 = sea.const 0 : i64
  %one = sea.const 1 : i64
  sea.br ^h(%m0 : !m)
^h(%m: !m):
  sea.br ^ih(%z0 : i64)
^ih(%i: i64):
  %i1 = sea.add %i, %one : i64
  sea.cond_br %c, ^ih(%i1 : i64), ^v(%m : !m)
^v(%y: !m):
  %y1 = sea.store %y[%p], %v inplace : !m, i8
  %z = sea.store %m[%p], %v : !m, i8
  sea.cond_br %d, ^h(%y1 : !m), ^x
^x:
  sea.halt
}

// -----

// An inner loop that updates its head argument in place takes %m, then
// %m is forwarded to a block that passes it on the feedback edge (the
// nested loop's iter, on the CFG).
// CHECK: breaks a memory rule of the sea.loop verifier: {{.*}}updates it in place{{.*}}[lift.memory-linearity]
!m = !sea.mem<!sea.addr<64>, i8>
sea.program @inner_inplace_then_forward {
  %m0 = sea.mem.nondet "m" [1] : !m
  %c = sea.nondet "c" [2] : i1
  %d = sea.nondet "d" [3] : i1
  %a = sea.const 0 : i64
  %p = sea.addr.from_int %a : i64 to !sea.addr<64>
  %v = sea.const 1 : i8
  sea.br ^h(%m0 : !m)
^h(%m: !m):
  sea.br ^ih(%m : !m)
^ih(%q: !m):
  %q1 = sea.store %q[%p], %v inplace : !m, i8
  sea.cond_br %c, ^ih(%q1 : !m), ^o
^o:
  sea.br ^f(%m : !m)
^f(%y: !m):
  sea.cond_br %d, ^h(%y : !m), ^x
^x:
  sea.halt
}

// -----

// An inner loop passes its head argument unchanged out of the loop (the
// lifted loop's result is %m); the result is updated in place, then %m.
// CHECK: breaks a memory rule of the sea.loop verifier: {{.*}}updates it in place{{.*}}[lift.memory-linearity]
!m = !sea.mem<!sea.addr<64>, i8>
sea.program @inner_passes_then_stale {
  %m0 = sea.mem.nondet "m" [1] : !m
  %c = sea.nondet "c" [2] : i1
  %d = sea.nondet "d" [3] : i1
  %a = sea.const 0 : i64
  %p = sea.addr.from_int %a : i64 to !sea.addr<64>
  %v = sea.const 1 : i8
  sea.br ^h(%m0 : !m)
^h(%m: !m):
  sea.br ^ih(%m : !m)
^ih(%q: !m):
  sea.cond_br %c, ^ih(%q : !m), ^o(%q : !m)
^o(%r1: !m):
  %r2 = sea.store %r1[%p], %v inplace : !m, i8
  %z = sea.store %m[%p], %v : !m, i8
  sea.cond_br %d, ^h(%r2 : !m), ^x
^x:
  sea.halt
}

// -----

// An inner loop exits straight into the head of a sibling inner loop,
// which updates its argument in place; the outer body also updated %m
// (plain) before the first inner loop.
// CHECK: breaks a memory rule of the sea.loop verifier: {{.*}}updates it in place{{.*}}[lift.memory-linearity]
!m = !sea.mem<!sea.addr<64>, i8>
sea.program @exit_into_sibling_head {
  %m0 = sea.mem.nondet "m" [1] : !m
  %c = sea.nondet "c" [2] : i1
  %d = sea.nondet "d" [3] : i1
  %e = sea.nondet "e" [4] : i1
  %a = sea.const 0 : i64
  %p = sea.addr.from_int %a : i64 to !sea.addr<64>
  %v = sea.const 1 : i8
  sea.br ^h(%m0 : !m)
^h(%m: !m):
  %s = sea.store %m[%p], %v : !m, i8
  sea.br ^k1(%m : !m)
^k1(%x: !m):
  sea.cond_br %c, ^k1(%x : !m), ^k2(%x : !m)
^k2(%b: !m):
  %b1 = sea.store %b[%p], %v inplace : !m, i8
  sea.cond_br %d, ^k2(%b1 : !m), ^t(%b1 : !m)
^t(%z: !m):
  sea.cond_br %e, ^h(%z : !m), ^out
^out:
  sea.halt
}

// -----

// An inner loop swaps its two states on its feedback edge and updates one
// in place: in its second iteration it writes the version the outer body
// then forwards.
// CHECK: breaks a memory rule of the sea.loop verifier: {{.*}}updates it in place{{.*}}[lift.memory-linearity]
!m = !sea.mem<!sea.addr<64>, i8>
sea.program @inner_swaps_states {
  %m0 = sea.mem.nondet "m" [1] : !m
  %n0 = sea.mem.nondet "n" [2] : !m
  %c = sea.nondet "c" [3] : i1
  %d = sea.nondet "d" [4] : i1
  %z = sea.const 0 : i64
  %p = sea.addr.from_int %z : i64 to !sea.addr<64>
  %v = sea.const 1 : i8
  sea.br ^h(%m0, %n0 : !m, !m)
^h(%m: !m, %n: !m):
  sea.br ^ih(%m, %n : !m, !m)
^ih(%a: !m, %b: !m):
  %b1 = sea.store %b[%p], %v inplace : !m, i8
  sea.cond_br %c, ^ih(%b1, %a : !m, !m), ^x(%a, %b1 : !m, !m)
^x(%r1: !m, %r2: !m):
  sea.br ^e(%m, %r2 : !m, !m)
^e(%y: !m, %w: !m):
  sea.cond_br %d, ^h(%y, %w : !m, !m), ^out
^out:
  sea.halt
}

// -----

// A float carried by the loop: sea-lift-loops is not audited for floats.
// CHECK: [lift.float-value]
sea.program @float_value {
  %c = sea.nondet "c" [1] : i1
  %f = sea.nondet "f" [2] : f32
  %g = sea.nondet "g" [3] : f32
  sea.br ^h(%f : f32)
^h(%x: f32):
  %y = sea.select %c, %g, %x : f32
  sea.cond_br %c, ^h(%y : f32), ^x
^x:
  sea.halt
}

// -----

// A struct with a float leaf carried by the loop.
// CHECK: [lift.float-value]
sea.program @float_struct {
  %c = sea.nondet "c" [1] : i1
  %s = sea.struct.nondet "s" [2] : !sea.struct<f32, i8>
  %t = sea.struct.nondet "t" [3] : !sea.struct<f32, i8>
  sea.br ^h(%s : !sea.struct<f32, i8>)
^h(%x: !sea.struct<f32, i8>):
  sea.cond_br %c, ^b, ^x
^b:
  sea.br ^h(%t : !sea.struct<f32, i8>)
^x:
  sea.print "x" %x : !sea.struct<f32, i8>
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
