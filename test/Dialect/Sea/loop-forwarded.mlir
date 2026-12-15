// RUN: sea-opt %s -split-input-file -verify-diagnostics
// The sea.loop verifier's memory rules on versions that branches forward
// to block arguments (docs/design/PureLoops.md, "Minimal first step";
// Memory.md, "In place"). Rule I (in place): a version that an `inplace`
// update consumes has no other consumer on its path, block arguments that
// the path's edges bind to it included. Rule L (last version): no consumer
// of a loop.next / loop.exit operand runs before it on its path. Plain
// consumers may share a version (a persistent fork). A nested loop's iter
// operand counts as an in-place update when the nested body updates its
// head argument (or an argument forwarded from it) in place, and binds
// its exit block's argument when the body passes the head argument (or
// such an alias, also one carried to a head argument by loop.next)
// unchanged to loop.exit.

!m = !sea.mem<!sea.addr<64>, i8>
// Rule I: the path writes %m in place, then forwards %m
sea.program @fwd_stale {
  %m0 = sea.mem.nondet "m" [1] : !m
  %c = sea.nondet "c" [2] : i1
  sea.loop iter(%m0 : !m) ins(%c : i1) exits [^done] {
  ^h(%m: !m, %c_: i1):
    %a = sea.const 0 : i64
    %p = sea.addr.from_int %a : i64 to !sea.addr<64>
    %v = sea.const 1 : i8
    // expected-note@+1 {{also consumed here}}
    %m1 = sea.store %m[%p], %v inplace : !m, i8
    // expected-error@+1 {{updates it in place}}
    sea.cond_br %c_, ^e(%m : !m), ^e(%m : !m)
  ^e(%x: !m):
    sea.loop.exit 0 (%x : !m)
  }
^done(%r: !m):
  sea.halt
}

// -----

!m = !sea.mem<!sea.addr<64>, i8>
// Rule I: the version before the in-place write on one edge, the written
// one on the other
sea.program @fwd_mixed {
  %m0 = sea.mem.nondet "m" [1] : !m
  %c = sea.nondet "c" [2] : i1
  sea.loop iter(%m0 : !m) ins(%c : i1) exits [^done] {
  ^h(%m: !m, %c_: i1):
    %a = sea.const 0 : i64
    %p = sea.addr.from_int %a : i64 to !sea.addr<64>
    %v = sea.const 1 : i8
    // expected-note@+1 {{also consumed here}}
    %m1 = sea.store %m[%p], %v inplace : !m, i8
    // expected-error@+1 {{updates it in place}}
    sea.cond_br %c_, ^e(%m : !m), ^e(%m1 : !m)
  ^e(%x: !m):
    sea.loop.exit 0 (%x : !m)
  }
^done(%r: !m):
  sea.halt
}

// -----

!m = !sea.mem<!sea.addr<64>, i8>
// Rule I: the join takes %m, then its block writes %m in place under the
// old name and forwards the join's argument
sea.program @fwd_join_stale {
  %m0 = sea.mem.nondet "m" [1] : !m
  %c = sea.nondet "c" [2] : i1
  sea.loop iter(%m0 : !m) ins(%c : i1) exits [^done] {
  ^h(%m: !m, %c_: i1):
    %a = sea.const 0 : i64
    %p = sea.addr.from_int %a : i64 to !sea.addr<64>
    %v = sea.const 1 : i8
    // expected-note@+1 {{also consumed here}}
    sea.cond_br %c_, ^j(%m : !m), ^j(%m : !m)
  ^j(%mj: !m):
    // expected-error@+1 {{updates it in place}}
    %m1 = sea.store %m[%p], %v inplace : !m, i8
    sea.br ^e(%mj : !m)
  ^e(%x: !m):
    sea.loop.exit 0 (%x : !m)
  }
^done(%r: !m):
  sea.halt
}

// -----

!m = !sea.mem<!sea.addr<64>, i8>
// Rule I through an alias: the join's argument is updated in place, then
// a plain update of %m, the version the edge bound to it
sea.program @alias_then_stale {
  %m0 = sea.mem.nondet "m" [1] : !m
  sea.loop iter(%m0 : !m) exits [^done] {
  ^h(%m: !m):
    %a = sea.const 0 : i64
    %p = sea.addr.from_int %a : i64 to !sea.addr<64>
    %v = sea.const 1 : i8
    // expected-note@+1 {{also consumed here}}
    sea.br ^j(%m : !m)
  ^j(%mj: !m):
    %m1 = sea.store %mj[%p], %v inplace : !m, i8
    // expected-error@+1 {{updates it in place}}
    %m2 = sea.store %m[%p], %v : !m, i8
    sea.loop.exit 0 (%m1 : !m)
  }
^done(%r: !m):
  sea.halt
}

// -----

!m = !sea.mem<!sea.addr<64>, i8>
// Rule I: one edge passes %m twice, and one of the two arguments is
// updated in place
sea.program @fwd_twice {
  %m0 = sea.mem.nondet "m" [1] : !m
  sea.loop iter(%m0 : !m) exits [^done] {
  ^h(%m: !m):
    // expected-error@+1 {{passes one memory version twice}}
    sea.br ^e(%m, %m : !m, !m)
  ^e(%x: !m, %y: !m):
    %a = sea.const 0 : i64
    %p = sea.addr.from_int %a : i64 to !sea.addr<64>
    %v = sea.const 1 : i8
    %y1 = sea.store %y[%p], %v inplace : !m, i8
    sea.loop.exit 0 (%x : !m)
  }
^done(%r: !m):
  sea.halt
}

// -----

!m = !sea.mem<!sea.addr<64>, i8>
// Rule I: a nested loop takes %m after an in-place update of it
sea.program @iter_after_inplace {
  %m0 = sea.mem.nondet "m" [1] : !m
  sea.loop iter(%m0 : !m) exits [^done] {
  ^h(%m: !m):
    %a = sea.const 0 : i64
    %p = sea.addr.from_int %a : i64 to !sea.addr<64>
    %v = sea.const 1 : i8
    // expected-note@+1 {{also consumed here}}
    %m1 = sea.store %m[%p], %v inplace : !m, i8
    // expected-error@+1 {{updates it in place}}
    sea.loop iter(%m : !m) exits [^x] {
    ^ih(%q: !m):
      sea.loop.exit 0 (%q : !m)
    }
  ^x(%r1: !m):
    sea.loop.exit 0 (%r1 : !m)
  }
^done(%r: !m):
  sea.halt
}

// -----

!m = !sea.mem<!sea.addr<64>, i8>
// accepted: two levels of forwarding (a join whose edges both pass %m,
// then ^e), an in-place write of the join's argument on one path, and one
// version on both edges of a branch
sea.program @fwd_ok {
  %m0 = sea.mem.nondet "m" [1] : !m
  %c = sea.nondet "c" [2] : i1
  sea.loop iter(%m0 : !m) ins(%c : i1) exits [^done] {
  ^h(%m: !m, %c_: i1):
    sea.cond_br %c_, ^j(%m : !m), ^j(%m : !m)
  ^j(%mj: !m):
    sea.cond_br %c_, ^e(%mj : !m), ^w
  ^w:
    %a = sea.const 0 : i64
    %p = sea.addr.from_int %a : i64 to !sea.addr<64>
    %v = sea.const 1 : i8
    %m1 = sea.store %mj[%p], %v inplace : !m, i8
    sea.cond_br %c_, ^e(%m1 : !m), ^n(%m1 : !m)
  ^n(%mn: !m):
    sea.loop.next %mn : !m
  ^e(%x: !m):
    sea.loop.exit 0 (%x : !m)
  }
^done(%r: !m):
  sea.halt
}

// -----

!m = !sea.mem<!sea.addr<64>, i8>
// accepted: on one path the join's argument is %t, updated plainly on
// the way to the join; on the other it is %t itself; the join's argument
// is updated in place (its version is %t only on the path without the
// plain update)
sea.program @join_ok {
  %m0 = sea.mem.nondet "m" [1] : !m
  %c = sea.nondet "c" [2] : i1
  sea.loop iter(%m0 : !m) ins(%c : i1) exits [^done] {
  ^h(%t: !m, %c_: i1):
    %a = sea.const 0 : i64
    %p = sea.addr.from_int %a : i64 to !sea.addr<64>
    %v = sea.const 1 : i8
    sea.cond_br %c_, ^v(%t : !m), ^w
  ^w:
    %k = sea.store %t[%p], %v : !m, i8
    sea.br ^v(%k : !m)
  ^v(%x: !m):
    %x1 = sea.store %x[%p], %v inplace : !m, i8
    sea.loop.exit 0 (%x1 : !m)
  }
^done(%r: !m):
  sea.halt
}

// -----

!m = !sea.mem<!sea.addr<64>, i8>
// accepted: an edge passes %m, then two paths: a plain update of %m on
// one, an in-place update of the argument on the other
sea.program @diamond_ok {
  %m0 = sea.mem.nondet "m" [1] : !m
  %c = sea.nondet "c" [2] : i1
  sea.loop iter(%m0 : !m) ins(%c : i1) exits [^done] {
  ^h(%m: !m, %c_: i1):
    %a = sea.const 0 : i64
    %p = sea.addr.from_int %a : i64 to !sea.addr<64>
    %v = sea.const 1 : i8
    sea.br ^b(%m : !m)
  ^b(%y: !m):
    sea.cond_br %c_, ^l, ^r
  ^l:
    %m1 = sea.store %m[%p], %v : !m, i8
    sea.loop.exit 0 (%m1 : !m)
  ^r:
    %y1 = sea.store %y[%p], %v inplace : !m, i8
    sea.loop.exit 0 (%y1 : !m)
  }
^done(%r: !m):
  sea.halt
}

// -----

!m = !sea.mem<!sea.addr<64>, i8>
// accepted (Rule L tests the exit's own operand): a plain update, then a
// branch forwards the old version to the exit
sea.program @plain_then_forward {
  %m0 = sea.mem.nondet "m" [1] : !m
  sea.loop iter(%m0 : !m) exits [^done] {
  ^h(%m: !m):
    %a = sea.const 0 : i64
    %p = sea.addr.from_int %a : i64 to !sea.addr<64>
    %v = sea.const 1 : i8
    %m1 = sea.store %m[%p], %v : !m, i8
    sea.br ^e(%m : !m)
  ^e(%x: !m):
    sea.loop.exit 0 (%x : !m)
  }
^done(%r: !m):
  sea.halt
}

// -----

!m = !sea.mem<!sea.addr<64>, i8>
// accepted: a plain update, the old version forwarded to a block that only
// reads it
sea.program @plain_then_read {
  %m0 = sea.mem.nondet "m" [1] : !m
  sea.loop iter(%m0 : !m) exits [^done] {
  ^h(%m: !m):
    %a = sea.const 0 : i64
    %p = sea.addr.from_int %a : i64 to !sea.addr<64>
    %v = sea.const 1 : i8
    %m1 = sea.store %m[%p], %v : !m, i8
    sea.br ^r(%m : !m)
  ^r(%x: !m):
    %l = sea.load %x[%p] : !m -> i8
    sea.loop.exit 0 (%m1 : !m)
  }
^done(%r: !m):
  sea.halt
}

// -----

!m = !sea.mem<!sea.addr<64>, i8>
// accepted: a plain update, then a nested loop on the old version
sea.program @plain_then_iter {
  %m0 = sea.mem.nondet "m" [1] : !m
  sea.loop iter(%m0 : !m) exits [^done] {
  ^h(%m: !m):
    %a = sea.const 0 : i64
    %p = sea.addr.from_int %a : i64 to !sea.addr<64>
    %v = sea.const 1 : i8
    %m1 = sea.store %m[%p], %v : !m, i8
    sea.loop iter(%m : !m) exits [^x] {
    ^ih(%q: !m):
      sea.loop.exit 0 (%q : !m)
    }
  ^x(%r1: !m):
    %m2 = sea.store %m1[%p], %v : !m, i8
    sea.loop.exit 0 (%r1 : !m)
  }
^done(%r: !m):
  sea.halt
}

// -----

!m = !sea.mem<!sea.addr<64>, i8>
// accepted: one edge passes %m twice, both arguments updated plainly
sea.program @twice_plain {
  %m0 = sea.mem.nondet "m" [1] : !m
  sea.loop iter(%m0 : !m) exits [^done] {
  ^h(%m: !m):
    sea.br ^e(%m, %m : !m, !m)
  ^e(%x: !m, %y: !m):
    %a = sea.const 0 : i64
    %p = sea.addr.from_int %a : i64 to !sea.addr<64>
    %v = sea.const 1 : i8
    %x1 = sea.store %x[%p], %v : !m, i8
    %y1 = sea.store %y[%p], %v : !m, i8
    sea.loop.exit 0 (%x1 : !m)
  }
^done(%r: !m):
  sea.halt
}

// -----

!m = !sea.mem<!sea.addr<64>, i8>
// accepted: a persistent fork, two plain updates of one version
sea.program @fork_ok {
  %m0 = sea.mem.nondet "m" [1] : !m
  sea.loop iter(%m0 : !m) exits [^done] {
  ^h(%m: !m):
    %a = sea.const 0 : i64
    %p = sea.addr.from_int %a : i64 to !sea.addr<64>
    %v = sea.const 1 : i8
    %m1 = sea.store %m[%p], %v : !m, i8
    %m2 = sea.store %m[%p], %v : !m, i8
    sea.loop.exit 0 (%m2 : !m)
  }
^done(%r: !m):
  sea.halt
}

// -----

!m = !sea.mem<!sea.addr<64>, i8>
// Rule I: a nested loop takes %m and updates its head argument in place,
// then a branch forwards %m to the exit (a nested loop's iter is a
// consumer that updates in place when its body does)
sea.program @iter_inplace_then_forward {
  %m0 = sea.mem.nondet "m" [1] : !m
  sea.loop iter(%m0 : !m) exits [^done] {
  ^h(%m: !m):
    // expected-note@+1 {{also consumed here}}
    sea.loop iter(%m : !m) exits [^x] {
    ^ih(%q: !m):
      %a2 = sea.const 0 : i64
      %p2 = sea.addr.from_int %a2 : i64 to !sea.addr<64>
      %v2 = sea.const 2 : i8
      %q1 = sea.store %q[%p2], %v2 inplace : !m, i8
      sea.loop.exit 0 (%q1 : !m)
    }
  ^x(%r1: !m):
    // expected-error@+1 {{updates it in place}}
    sea.br ^e(%m : !m)
  ^e(%y: !m):
    sea.loop.exit 0 (%y : !m)
  }
^done(%r: !m):
  sea.halt
}

// -----

!m = !sea.mem<!sea.addr<64>, i8>
// Rule I: a plain update of %m, then a nested loop on %m whose body updates
// its head argument in place (as a branch to a block argument would)
sea.program @plain_then_iter_inplace {
  %m0 = sea.mem.nondet "m" [1] : !m
  sea.loop iter(%m0 : !m) exits [^done] {
  ^h(%m: !m):
    %a = sea.const 0 : i64
    %p = sea.addr.from_int %a : i64 to !sea.addr<64>
    %v = sea.const 1 : i8
    // expected-note@+1 {{also consumed here}}
    %m1 = sea.store %m[%p], %v : !m, i8
    // expected-error@+1 {{updates it in place}}
    sea.loop iter(%m : !m) exits [^x] {
    ^ih(%q: !m):
      %a2 = sea.const 0 : i64
      %p2 = sea.addr.from_int %a2 : i64 to !sea.addr<64>
      %v2 = sea.const 2 : i8
      sea.br ^ib(%q : !m)
    ^ib(%qb: !m):
      %q1 = sea.store %qb[%p2], %v2 inplace : !m, i8
      sea.loop.exit 0 (%q1 : !m)
    }
  ^x(%r1: !m):
    sea.loop.exit 0 (%r1 : !m)
  }
^done(%r: !m):
  sea.halt
}

// -----

!m = !sea.mem<!sea.addr<64>, i8>
// Rule I: a nested loop passes its head argument unchanged to its exit,
// so its result is %m; the result is updated in place, then %m is
// updated (plain)
sea.program @iter_passes_then_stale {
  %m0 = sea.mem.nondet "m" [1] : !m
  sea.loop iter(%m0 : !m) exits [^done] {
  ^h(%m: !m):
    %a = sea.const 0 : i64
    %p = sea.addr.from_int %a : i64 to !sea.addr<64>
    %v = sea.const 1 : i8
    // expected-note@+1 {{also consumed here}}
    sea.loop iter(%m : !m) exits [^x] {
    ^ih(%q: !m):
      sea.br ^ie(%q : !m)
    ^ie(%qe: !m):
      sea.loop.exit 0 (%qe : !m)
    }
  ^x(%r1: !m):
    %r2 = sea.store %r1[%p], %v inplace : !m, i8
    // expected-error@+1 {{updates it in place}}
    %z = sea.store %m[%p], %v : !m, i8
    sea.loop.exit 0 (%r2 : !m)
  }
^done(%r: !m):
  sea.halt
}

// -----

!m = !sea.mem<!sea.addr<64>, i8>
// Rule I: as above, the plain update of %m before the nested loop
sea.program @stale_then_iter_passes {
  %m0 = sea.mem.nondet "m" [1] : !m
  sea.loop iter(%m0 : !m) exits [^done] {
  ^h(%m: !m):
    %a = sea.const 0 : i64
    %p = sea.addr.from_int %a : i64 to !sea.addr<64>
    %v = sea.const 1 : i8
    // expected-note@+1 {{also consumed here}}
    %z = sea.store %m[%p], %v : !m, i8
    // expected-error@+1 {{updates it in place}}
    sea.loop iter(%m : !m) exits [^x] {
    ^ih(%q: !m):
      sea.loop.exit 0 (%q : !m)
    }
  ^x(%r1: !m):
    %r2 = sea.store %r1[%p], %v inplace : !m, i8
    sea.loop.exit 0 (%r2 : !m)
  }
^done(%r: !m):
  sea.halt
}

// -----

!m = !sea.mem<!sea.addr<64>, i8>
// accepted: the nested loop writes (plain) before its exit, so its result
// is a new version; updating it in place leaves %m alone
sea.program @iter_writes_then_inplace {
  %m0 = sea.mem.nondet "m" [1] : !m
  sea.loop iter(%m0 : !m) exits [^done] {
  ^h(%m: !m):
    %a = sea.const 0 : i64
    %p = sea.addr.from_int %a : i64 to !sea.addr<64>
    %v = sea.const 1 : i8
    sea.loop iter(%m : !m) exits [^x] {
    ^ih(%q: !m):
      %a2 = sea.const 0 : i64
      %p2 = sea.addr.from_int %a2 : i64 to !sea.addr<64>
      %v2 = sea.const 2 : i8
      %q1 = sea.store %q[%p2], %v2 : !m, i8
      sea.loop.exit 0 (%q1 : !m)
    }
  ^x(%r1: !m):
    %r2 = sea.store %r1[%p], %v inplace : !m, i8
    %z = sea.store %m[%p], %v : !m, i8
    sea.loop.exit 0 (%r2 : !m)
  }
^done(%r: !m):
  sea.halt
}

// -----

!m = !sea.mem<!sea.addr<64>, i8>
// Rule I: the nested loop swaps its two states on loop.next and updates
// state 1 in place: in its second iteration it writes the buffer of iter
// operand 0 (%m); the outer body then forwards %m
sea.program @iter_swaps_states {
  %m0 = sea.mem.nondet "m" [1] : !m
  %n0 = sea.mem.nondet "n" [2] : !m
  %c = sea.nondet "c" [3] : i1
  sea.loop iter(%m0, %n0 : !m, !m) ins(%c : i1) exits [^done] {
  ^h(%m: !m, %n: !m, %c_: i1):
    // expected-note@+1 {{also consumed here}}
    sea.loop iter(%m, %n : !m, !m) ins(%c_ : i1) exits [^x] {
    ^ih(%a: !m, %b: !m, %ci: i1):
      %z = sea.const 0 : i64
      %p = sea.addr.from_int %z : i64 to !sea.addr<64>
      %v = sea.const 1 : i8
      %b1 = sea.store %b[%p], %v inplace : !m, i8
      sea.cond_br %ci, ^nx(%b1, %a : !m, !m), ^ex(%a, %b1 : !m, !m)
    ^nx(%p1: !m, %p2: !m):
      sea.loop.next %p1, %p2 : !m, !m
    ^ex(%q1: !m, %q2: !m):
      sea.loop.exit 0 (%q1, %q2 : !m, !m)
    }
  ^x(%r1: !m, %r2: !m):
    // expected-error@+1 {{updates it in place}}
    sea.br ^e(%m, %r2 : !m, !m)
  ^e(%y: !m, %w: !m):
    sea.loop.exit 0 (%y, %w : !m, !m)
  }
^done(%f1: !m, %f2: !m):
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
