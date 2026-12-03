// RUN: sea-opt %s -split-input-file -verify-diagnostics
// The sea.loop verifier (docs/design/PureLoops.md, "Minimal first step").

sea.program @head_args {
  %c0 = sea.const 0 : i32
  // expected-error@+1 {{head arguments must be the iter types followed by the ins types}}
  sea.loop iter(%c0 : i32) ins(%c0 : i32) exits [^done] {
  ^h(%i: i32):
    sea.loop.exit 0
  }
^done:
  sea.halt
}

// -----

sea.program @next_types {
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) exits [^done] {
  ^h(%i: i32):
    %t = sea.trunc %i : i32 to i8
    // expected-error@+1 {{operand types must be the sea.loop's iter types}}
    sea.loop.next %t : i8
  }
^done:
  sea.halt
}

// -----

sea.program @exit_range {
  sea.loop exits [^done] {
    // expected-error@+1 {{exit 1 out of range}}
    sea.loop.exit 1
  }
^done:
  sea.halt
}

// -----

sea.program @exit_types {
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) exits [^done] {
  ^h(%i: i32):
    // expected-error@+1 {{operand types must be the argument types of exit 0}}
    sea.loop.exit 0 (%i : i32)
  }
^done(%x: i8):
  sea.halt
}

// -----

sea.program @alloca {
  sea.loop exits [^done] {
    %s = sea.const 4 : i64
    // expected-error@+1 {{in a sea.loop body}}
    %a = sea.alloca %s align 4 [1] : i64 -> !sea.ptr<64>
    sea.loop.exit 0
  }
^done:
  sea.halt
}

// -----

sea.program @malloc_nested {
  sea.loop exits [^done] {
    sea.loop exits [^o] {
      %s = sea.const 4 : i64
      // expected-error@+1 {{in a sea.loop body}}
      %a = sea.malloc %s align 4 [1] : i64 -> !sea.ptr<64>
      sea.loop.exit 0
    }
  ^o:
    sea.loop.exit 0
  }
^done:
  sea.halt
}

// -----

sea.program @ptr_nondet {
  sea.loop exits [^done] {
    // expected-error@+1 {{in a sea.loop body}}
    %p = sea.ptr.nondet "p" [1] : !sea.ptr<64>
    sea.loop.exit 0
  }
^done:
  sea.halt
}

// -----

sea.program @global {
  sea.loop exits [^done] {
    // expected-error@+1 {{in a sea.loop body}}
    %g = sea.global @g size 4 align 4 : !sea.ptr<64>
    sea.loop.exit 0
  }
^done:
  sea.halt
}

// -----

sea.program @segment {
  sea.loop exits [^done] {
    // expected-error@+1 {{in a sea.loop body}}
    %b = sea.segment "stack.0" base 16 : i64 size 16 : i64 align 8 kind "stack" : !sea.addr<64>
    sea.loop.exit 0
  }
^done:
  sea.halt
}

// -----

sea.program @halt {
  sea.loop exits [^done] {
    // expected-error@+1 {{expects parent op 'sea.program'}}
    sea.halt
  }
^done:
  sea.halt
}

// -----

sea.program @unreachable {
  sea.loop exits [^done] {
    // expected-error@+1 {{expects parent op 'sea.program'}}
    sea.unreachable
  }
^done:
  sea.halt
}

// -----

sea.program @cycle {
  // expected-error@+1 {{body has a CFG cycle}}
  sea.loop exits [^done] {
    sea.br ^a
  ^a:
    sea.br ^b
  ^b:
    sea.br ^a
  }
^done:
  sea.halt
}

// -----

sea.program @ctx {
  sea.loop exits [^done] {
    // expected-error@+1 {{must not carry a ctx}}
    %x = sea.nondet "x" [1] ctx [0] : i32
    sea.loop.exit 0
  }
^done:
  sea.halt
}

// -----

sea.program @isolated {
  %c0 = sea.const 0 : i32
  // expected-note@+1 {{required by region isolation constraints}}
  sea.loop exits [^done] {
    // expected-error@+1 {{using value defined outside the region}}
    %x = sea.add %c0, %c0 : i32
    sea.loop.exit 0
  }
^done:
  sea.halt
}

// -----

!m = !sea.mem<!sea.addr<64>, i8>
sea.program @not_last {
  %m0 = sea.mem.nondet "m" [1] : !m
  sea.loop iter(%m0 : !m) exits [^done] {
  ^h(%m: !m):
    %a = sea.const 0 : i64
    %p = sea.addr.from_int %a : i64 to !sea.addr<64>
    %v = sea.const 1 : i8
    // expected-note@+1 {{consumed here}}
    %m1 = sea.store %m[%p], %v inplace : !m, i8
    // expected-error@+1 {{not the last version on its path}}
    sea.loop.next %m : !m
  }
^done:
  sea.halt
}

// -----

!m = !sea.mem<!sea.addr<64>, i8>
sea.program @not_last_other_block {
  %m0 = sea.mem.nondet "m" [1] : !m
  %c = sea.nondet "c" [2] : i1
  sea.loop iter(%m0 : !m) ins(%c : i1) exits [^done] {
  ^h(%m: !m, %c_: i1):
    %a = sea.const 0 : i64
    %p = sea.addr.from_int %a : i64 to !sea.addr<64>
    %v = sea.const 1 : i8
    // expected-note@+1 {{consumed here}}
    %m1 = sea.store %m[%p], %v inplace : !m, i8
    sea.cond_br %c_, ^x, ^y
  ^x:
    sea.loop.next %m1 : !m
  ^y:
    // expected-error@+1 {{not the last version on its path}}
    sea.loop.exit 0 (%m : !m)
  }
^done(%r: !m):
  sea.halt
}

// -----

!m = !sea.mem<!sea.addr<64>, i8>
sea.program @input_consumed {
  %m0 = sea.mem.nondet "m" [1] : !m
  sea.loop ins(%m0 : !m) exits [^done] {
  ^h(%m: !m):
    %a = sea.const 0 : i64
    %p = sea.addr.from_int %a : i64 to !sea.addr<64>
    %v = sea.const 1 : i8
    // expected-error@+1 {{consumes a memory input}}
    %m1 = sea.store %m[%p], %v inplace : !m, i8
    sea.loop.exit 0
  }
^done:
  sea.halt
}

// -----

!m = !sea.mem<!sea.addr<64>, i8>
sea.program @state_and_input {
  %m0 = sea.mem.nondet "m" [1] : !m
  // expected-error@+1 {{as state and as input}}
  sea.loop iter(%m0 : !m) ins(%m0 : !m) exits [^done] {
  ^h(%m: !m, %n: !m):
    sea.loop.exit 0
  }
^done:
  sea.halt
}

// -----

!m = !sea.mem<!sea.addr<64>, i8>
sea.program @twice {
  %m0 = sea.mem.nondet "m" [1] : !m
  sea.loop iter(%m0 : !m) exits [^done] {
  ^h(%m: !m):
    // expected-error@+1 {{passes one memory version twice}}
    sea.loop.exit 0 (%m, %m : !m, !m)
  }
^done(%a: !m, %b: !m):
  sea.halt
}

// -----

!m = !sea.mem<!sea.addr<64>, i8>
sea.program @input_twice {
  %m0 = sea.mem.nondet "m" [1] : !m
  // expected-error@+1 {{twice as input}}
  sea.loop ins(%m0, %m0 : !m, !m) exits [^done] {
  ^h(%a: !m, %b: !m):
    sea.loop.exit 0
  }
^done:
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
