// RUN: sea-opt %s -split-input-file -verify-diagnostics
// The sea.loop verifier's last-version rule on versions that a branch
// forwards to a block argument (docs/design/PureLoops.md, "Minimal first
// step"): no consumer of a version may run on a path after another
// consumer of it when the later one passes the version on (loop.next /
// loop.exit, a branch that forwards it) or either is an `inplace` update.
// Accepted: forwarding through two block arguments, one version on both
// edges of a branch, and a persistent fork (two plain updates).

!m = !sea.mem<!sea.addr<64>, i8>
// a stale name: the path writes %m in place, then forwards %m
sea.program @fwd_stale {
  %m0 = sea.mem.nondet "m" [1] : !m
  %c = sea.nondet "c" [2] : i1
  sea.loop iter(%m0 : !m) ins(%c : i1) exits [^done] {
  ^h(%m: !m, %c_: i1):
    %a = sea.const 0 : i64
    %p = sea.addr.from_int %a : i64 to !sea.addr<64>
    %v = sea.const 1 : i8
    // expected-note@+1 {{consumed here}}
    %m1 = sea.store %m[%p], %v inplace : !m, i8
    // expected-error@+1 {{not the last version on its path}}
    sea.cond_br %c_, ^e(%m : !m), ^e(%m : !m)
  ^e(%x: !m):
    sea.loop.exit 0 (%x : !m)
  }
^done(%r: !m):
  sea.halt
}

// -----

!m = !sea.mem<!sea.addr<64>, i8>
// the version before the write on one edge, the written one on the other
sea.program @fwd_mixed {
  %m0 = sea.mem.nondet "m" [1] : !m
  %c = sea.nondet "c" [2] : i1
  sea.loop iter(%m0 : !m) ins(%c : i1) exits [^done] {
  ^h(%m: !m, %c_: i1):
    %a = sea.const 0 : i64
    %p = sea.addr.from_int %a : i64 to !sea.addr<64>
    %v = sea.const 1 : i8
    // expected-note@+1 {{consumed here}}
    %m1 = sea.store %m[%p], %v inplace : !m, i8
    // expected-error@+1 {{not the last version on its path}}
    sea.cond_br %c_, ^e(%m : !m), ^e(%m1 : !m)
  ^e(%x: !m):
    sea.loop.exit 0 (%x : !m)
  }
^done(%r: !m):
  sea.halt
}

// -----

!m = !sea.mem<!sea.addr<64>, i8>
// the join takes %m, then its block writes %m in place under the old
// name and forwards the join's argument
sea.program @fwd_join_stale {
  %m0 = sea.mem.nondet "m" [1] : !m
  %c = sea.nondet "c" [2] : i1
  sea.loop iter(%m0 : !m) ins(%c : i1) exits [^done] {
  ^h(%m: !m, %c_: i1):
    %a = sea.const 0 : i64
    %p = sea.addr.from_int %a : i64 to !sea.addr<64>
    %v = sea.const 1 : i8
    // expected-note@+1 {{consumed here}}
    sea.cond_br %c_, ^j(%m : !m), ^j(%m : !m)
  ^j(%mj: !m):
    // expected-error@+1 {{not the last version on its path}}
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
// a branch passes one version to two block arguments
sea.program @fwd_twice {
  %m0 = sea.mem.nondet "m" [1] : !m
  sea.loop iter(%m0 : !m) exits [^done] {
  ^h(%m: !m):
    // expected-error@+1 {{passes one memory version twice}}
    sea.br ^e(%m, %m : !m, !m)
  ^e(%x: !m, %y: !m):
    sea.loop.exit 0 (%x : !m)
  }
^done(%r: !m):
  sea.halt
}

// -----

!m = !sea.mem<!sea.addr<64>, i8>
// accepted: two levels of forwarding (a join whose edges both pass %m,
// then ^e), a write of the join's argument on one path, and one version
// on both edges of a branch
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
// a plain (persistent) update, then a branch forwards the old version
sea.program @fwd_stale_plain {
  %m0 = sea.mem.nondet "m" [1] : !m
  sea.loop iter(%m0 : !m) exits [^done] {
  ^h(%m: !m):
    %a = sea.const 0 : i64
    %p = sea.addr.from_int %a : i64 to !sea.addr<64>
    %v = sea.const 1 : i8
    // expected-note@+1 {{consumed here}}
    %m1 = sea.store %m[%p], %v : !m, i8
    // expected-error@+1 {{not the last version on its path}}
    sea.br ^e(%m : !m)
  ^e(%x: !m):
    sea.loop.exit 0 (%x : !m)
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

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
