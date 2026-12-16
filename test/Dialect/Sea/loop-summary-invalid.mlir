// RUN: sea-opt %s -split-input-file -verify-diagnostics
// The sea.loop summary verifier (docs/design/PureLoops.md, "Formal
// semantics and summaries"): Inv / Post_j signatures, pure integer ops
// that cannot fail, sea.yield only in a summary, loop.next / loop.exit
// only in the body; the summary entry `*` of a context.

sea.program @inv_args {
  %c0 = sea.const 0 : i32
  // expected-error@+1 {{inv region arguments must be the iter types followed by the ins types}}
  sea.loop iter(%c0 : i32) ins(%c0 : i32) exits [^done] {
  ^h(%i: i32, %n: i32):
    sea.loop.exit 0
  } inv {
  ^bb0(%i: i32):
    %t = sea.const 1 : i1
    sea.yield %t
  }
^done:
  sea.halt
}

// -----

sea.program @post_args {
  %c0 = sea.const 0 : i32
  // expected-error@+1 {{post 0 region arguments must be the ins types, the iter types (the initial state) and the exit's argument types}}
  sea.loop iter(%c0 : i32) exits [^done] {
  ^h(%i: i32):
    sea.loop.exit 0 (%i : i32)
  } inv {
  ^bb0(%i: i32):
    %t = sea.const 1 : i1
    sea.yield %t
  } post 0 {
  ^bb0(%v: i32):
    %t = sea.const 1 : i1
    sea.yield %t
  }
^done(%r: i32):
  sea.halt
}

// -----

!m = !sea.mem<!sea.addr<64>, i8>
sea.program @inv_load {
  %c0 = sea.const 0 : i32
  %m0 = sea.mem.nondet "m" [1] : !m
  %z = sea.const 0 : i64
  %a = sea.addr.from_int %z : i64 to !sea.addr<64>
  sea.loop iter(%c0, %m0 : i32, !m) ins(%a : !sea.addr<64>) exits [^done] {
  ^h(%i: i32, %m: !m, %a_: !sea.addr<64>):
    sea.loop.exit 0
  } inv {
  ^bb0(%i: i32, %m: !m, %a_: !sea.addr<64>):
    // expected-error@+1 {{not allowed in a sea.loop summary (inv): a non-integer, non-float operand or result}}
    %v = sea.load %m[%a_] : !m -> i8
    %t = sea.trunc %v : i8 to i1
    sea.yield %t
  }
^done:
  sea.halt
}

// -----

sea.program @inv_nondet {
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) exits [^done] {
  ^h(%i: i32):
    sea.loop.exit 0
  } inv {
  ^bb0(%i: i32):
    // expected-error@+1 {{not allowed in a sea.loop summary (inv): an op with effects}}
    %t = sea.nondet "t" [2] : i1
    sea.yield %t
  }
^done:
  sea.halt
}

// -----

sea.program @inv_nsw {
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) exits [^done] {
  ^h(%i: i32):
    sea.loop.exit 0
  } inv {
  ^bb0(%i: i32):
    // expected-error@+1 {{not allowed in a sea.loop summary (inv): a no-wrap promise}}
    %j = sea.add %i, %i nsw : i32
    %t = sea.icmp ule, %i, %j : i32
    sea.yield %t
  }
^done:
  sea.halt
}

// -----

sea.program @inv_assert {
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) exits [^done] {
  ^h(%i: i32):
    sea.loop.exit 0
  } inv {
  ^bb0(%i: i32):
    %t = sea.const 1 : i1
    // expected-error@+1 {{not allowed in a sea.loop summary (inv): an op with effects}}
    sea.assert %t
    sea.yield %t
  }
^done:
  sea.halt
}

// -----

sea.program @next_in_inv {
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) exits [^done] {
  ^h(%i: i32):
    sea.loop.exit 0
  } inv {
  ^bb0(%i: i32):
    // expected-error@+1 {{only in the body of its sea.loop (not in a summary region)}}
    sea.loop.next %i : i32
  }
^done:
  sea.halt
}

// -----

sea.program @yield_in_body {
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) exits [^done] {
  ^h(%i: i32):
    %t = sea.const 1 : i1
    // expected-error@+1 {{in a sea.loop body}}
    sea.yield %t
  }
^done:
  sea.halt
}

// -----

sea.program @post_no_inv {
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) exits [^done] {
  ^h(%i: i32):
    sea.loop.exit 0
  // expected-error@+1 {{a sea.loop `post` region needs an `inv`}}
  } post 0 {
  ^bb0(%i0: i32):
    %t = sea.const 1 : i1
    sea.yield %t
  }
^done:
  sea.halt
}

// -----

sea.program @post_range {
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) exits [^done] {
  ^h(%i: i32):
    sea.loop.exit 0
  } inv {
  ^bb0(%i: i32):
    %t = sea.const 1 : i1
    sea.yield %t
  // expected-error@+1 {{post 1: the sea.loop has 1 exits}}
  } post 1 {
  ^bb0(%i0: i32):
    %t = sea.const 1 : i1
    sea.yield %t
  }
^done:
  sea.halt
}

// -----

sea.program @ctx_negative {
  // expected-error@+1 {{context entries must be non-negative iteration indices or `*`}}
  %x = sea.nondet "x" [1] ctx [-1] : i32
  sea.halt
}

// -----

sea.program @ctx_star_duplicate {
  // expected-note@+1 {{previous use here}}
  %x = sea.nondet "x" [1] ctx [*] : i32
  // expected-error@+1 {{duplicate nondet site 1 ctx [*]}}
  %y = sea.nondet "y" [1] ctx [*] : i32
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
