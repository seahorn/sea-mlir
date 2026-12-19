// RUN: sea-opt %s -split-input-file -verify-diagnostics

// The lemma verifier (docs/design/Lemmas.md, "Refusals"): integer
// signature, region shapes, the ops each region admits, a loop-free body,
// applications of existing lemmas with their types, in a program or a
// lemma body, an acyclic apply graph, and guide labels other than those
// the lowering gives its own checks (a guide named assert0 would clash
// with an unnamed guide's label).

// signature: a non-integer argument
// expected-error@+1 {{arguments must be signless integers}}
sea.lemma @ptr requires {
^bb0(%p: !sea.ptr<64>):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%p: !sea.ptr<64>):
  sea.lemma.end
} ensures {
^bb0(%p: !sea.ptr<64>):
  %ok = sea.const 1 : i1
  sea.yield %ok
}

// -----

// signature: regions disagree
// expected-error@+1 {{requires, when, body and ensures must have the same arguments (lemma.signature)}}
sea.lemma @sig requires {
^bb0(%x: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%x: i8):
  sea.lemma.end
} ensures {
^bb0(%x: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
}

// -----

// z3_params entry not key=value
// expected-error@+1 {{z3_params entry 'smt' is not one key=value (lemma.z3-params)}}
sea.lemma @params z3_params ["smt"] requires {
^bb0(%x: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%x: i16):
  sea.lemma.end
} ensures {
^bb0(%x: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
}

// -----

// z3_params entry with two parameters
// expected-error@+1 {{z3_params entry 'a=1,b=2' is not one key=value (lemma.z3-params)}}
sea.lemma @params2 z3_params ["a=1,b=2"] requires {
^bb0(%x: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%x: i16):
  sea.lemma.end
} ensures {
^bb0(%x: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
}

// -----

// requires yields a non-i1
// expected-error@+1 {{requires must end with sea.yield of an i1 (lemma.region)}}
sea.lemma @pre16 requires {
^bb0(%x: i16):
  sea.yield %x : i16
} body {
^bb0(%x: i16):
  sea.lemma.end
} ensures {
^bb0(%x: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
}

// -----

// an op with effects in ensures
sea.lemma @post_nd requires {
^bb0(%x: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%x: i16):
  sea.lemma.end
} ensures {
^bb0(%x: i16):
  // expected-error@+1 {{not allowed in a sea.lemma ensures: an op with effects}}
  %n = sea.nondet "n" [0] : i1
  sea.yield %n
}

// -----

// an apply in requires
sea.lemma @pre_apply requires {
^bb0(%x: i16):
  // expected-error@+1 {{must be in a block of a sea.program or of a sea.lemma body (lemma.apply-place)}}
  sea.apply @pre_apply(%x : i16)
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%x: i16):
  sea.lemma.end
} ensures {
^bb0(%x: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
}

// -----

// assume in the body
sea.lemma @assume requires {
^bb0(%x: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%x: i16):
  %c = sea.const 0 : i1
  // expected-error@+1 {{not allowed in a sea.lemma body: an assume or unreachable would weaken the obligation}}
  sea.assume %c
  sea.lemma.end
} ensures {
^bb0(%x: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
}

// -----

// nondet in the body
sea.lemma @nd requires {
^bb0(%x: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%x: i16):
  // expected-error@+1 {{not allowed in a sea.lemma body: an op with effects}}
  %n = sea.nondet "n" [0] : i16
  sea.lemma.end
} ensures {
^bb0(%x: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
}

// -----

// memory in the body
sea.lemma @mem requires {
^bb0(%x: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%x: i16):
  // expected-error@+1 {{not allowed in a sea.lemma body: an op with effects}}
  %m = sea.mem.nondet "m" [0] : !sea.mem<!sea.addr<64>, i8>
  sea.lemma.end
} ensures {
^bb0(%x: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
}

// -----

// halt in the body
sea.lemma @halt requires {
^bb0(%x: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%x: i16):
  // expected-error@+1 {{expects parent op 'sea.program'}}
  sea.halt
} ensures {
^bb0(%x: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
}

// -----

// yield ends a body block
sea.lemma @yield requires {
^bb0(%x: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%x: i16):
  %c = sea.const 1 : i1
  // expected-error@+1 {{a sea.lemma body block must end with sea.br, sea.cond_br or sea.lemma.end (lemma.region)}}
  sea.yield %c
} ensures {
^bb0(%x: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
}

// -----

// a CFG cycle in the body
// expected-error@+1 {{the body has a CFG cycle; a proof is loop-free (lemma.body-cycle)}}
sea.lemma @cyc requires {
^bb0(%x: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%x: i16):
  sea.br ^a
^a:
  sea.br ^a
} ensures {
^bb0(%x: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
}

// -----

// lemma.end outside a lemma
sea.program @p {
  // expected-error@+1 {{expects parent op 'sea.lemma'}}
  sea.lemma.end
}

// -----

// undefined lemma
sea.program @p {
  %x = sea.nondet "x" [0] : i16
  // expected-error@+1 {{no sea.lemma named @nope (lemma.undefined)}}
  sea.apply @nope(%x : i16)
  sea.halt
}

// -----

// not a lemma
sea.func @f(%x: i16) -> i16 {
  sea.return %x : i16
}
sea.program @p {
  %x = sea.nondet "x" [0] : i16
  // expected-error@+1 {{no sea.lemma named @f (lemma.undefined)}}
  sea.apply @f(%x : i16)
  sea.halt
}

// -----

// operand types
sea.lemma @l requires {
^bb0(%x: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%x: i16):
  sea.lemma.end
} ensures {
^bb0(%x: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
}
sea.program @p {
  %x = sea.nondet "x" [0] : i8
  // expected-error@+1 {{operand types must be the argument types of @l (lemma.apply-types)}}
  sea.apply @l(%x : i8)
  sea.halt
}

// -----

// apply in a sea.loop body
sea.lemma @l requires {
^bb0(%x: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%x: i16):
  sea.lemma.end
} ensures {
^bb0(%x: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
}
sea.program @p {
  %x = sea.nondet "x" [0] : i16
  sea.loop ins(%x : i16) exits [^done] {
  ^h(%y: i16):
    // expected-error@+1 {{must be in a block of a sea.program or of a sea.lemma body (lemma.apply-place)}}
    sea.apply @l(%y : i16)
    sea.loop.exit 0
  }
^done:
  sea.halt
}

// -----

// self application
sea.lemma @self requires {
^bb0(%x: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%x: i16):
  // expected-error@+1 {{application of @self in @self closes a cycle of lemma applications (lemma.cycle}}
  sea.apply @self(%x : i16)
  sea.lemma.end
} ensures {
^bb0(%x: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
}

// -----

// a cycle through another lemma
sea.lemma @a requires {
^bb0(%x: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%x: i16):
  sea.apply @b(%x : i16)
  sea.lemma.end
} ensures {
^bb0(%x: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
}
sea.lemma @b requires {
^bb0(%x: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%x: i16):
  // expected-error@+1 {{application of @a in @b closes a cycle of lemma applications (lemma.cycle}}
  sea.apply @a(%x : i16)
  sea.lemma.end
} ensures {
^bb0(%x: i16):
  %ok = sea.const 1 : i1
  sea.yield %ok
}

// -----

// label: a guide named ensures, reserved for the lowering's own checks
// expected-error@+1 {{guide label 'ensures' is reserved: the lowering names its own checks ensures, requires, apply.<K>.* and assert<i> (lemma.label)}}
sea.lemma @lbl_ensures requires {
^bb0(%x: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%x: i8):
  %g = sea.const 1 : i1
  sea.assert %g loc("ensures")
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
}

// -----

// label: a guide named requires, reserved for the lowering's own checks
// expected-error@+1 {{guide label 'requires' is reserved}}
sea.lemma @lbl_requires requires {
^bb0(%x: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%x: i8):
  %g = sea.const 1 : i1
  sea.assert %g loc("requires")
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
}

// -----

// label: a guide named apply.k.requires, reserved for the lowering's own checks
// expected-error@+1 {{guide label 'apply.k.requires' is reserved}}
sea.lemma @lbl_apply requires {
^bb0(%x: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%x: i8):
  %g = sea.const 1 : i1
  sea.assert %g loc("apply.k.requires")
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
}

// -----

// label: a guide named assert0, reserved for the lowering's own checks
// expected-error@+1 {{guide label 'assert0' is reserved}}
sea.lemma @lbl_numbered requires {
^bb0(%x: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
} body {
^bb0(%x: i8):
  %g = sea.const 1 : i1
  sea.assert %g loc("assert0")
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
}

// -----

// requires left out takes ensures' arguments: a body with others is
// still a signature error
// expected-error@+1 {{requires, when, body and ensures must have the same arguments (lemma.signature)}}
sea.lemma @absent_pre_sig body {
^bb0(%x: i16):
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
}

// -----

// requires left out and an empty ensures: no arguments to give it
// expected-error@+4 {{an empty `ensures` region}}
sea.lemma @absent_pre_empty body {
^bb0(%x: i8):
  sea.lemma.end
} ensures {
}

// -----

// requires written must not be empty (leave it out for true)
// expected-error@+1 {{('pre') failed to verify constraint: region with 1 blocks}}
sea.lemma @empty_pre requires {
} body {
^bb0(%x: i8):
  sea.lemma.end
} ensures {
^bb0(%x: i8):
  %ok = sea.const 1 : i1
  sea.yield %ok
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
