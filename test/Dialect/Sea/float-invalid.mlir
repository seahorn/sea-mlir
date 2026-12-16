// RUN: sea-opt %s -split-input-file -verify-diagnostics
// Float values (docs/design/FloatingPoint.md, S1a): the formats are f32,
// f16 and bf16 only; a bitcast is between a float and the integer of its
// width; the places not audited for floats refuse them with a kind.

sea.program @nondet_f64 {
  // expected-error@+1 {{result #0 must be}}
  %a = sea.nondet "d" [0] : f64
  sea.halt
}

// -----

sea.program @float_to_float {
  %a = sea.nondet "h" [0] : f16
  // expected-error@+1 {{casts between a float type and an integer type}}
  %b = sea.bitcast %a : f16 to bf16
  sea.halt
}

// -----

sea.program @int_to_int {
  %a = sea.nondet "h" [0] : i16
  // expected-error@+1 {{casts between a float type and an integer type}}
  %b = sea.bitcast %a : i16 to i16
  sea.halt
}

// -----

sea.program @width {
  %a = sea.nondet "x" [0] : f32
  // expected-error@+1 {{input and result must have the same width}}
  %b = sea.bitcast %a : f32 to i16
  sea.halt
}

// -----

sea.program @fmt {
  %a = sea.nondet "x" [0] : f32
  // expected-error@+1 {{format 'x' needs an integer}}
  sea.print "a" %a : f32 {fmt = "x"}
  sea.halt
}

// -----

// expected-error@+1 {{(struct.float-value)}}
sea.program @struct_leaf attributes {t = !sea.struct<i32, f32>} {
  sea.halt
}

// -----

sea.program @seaimp_var {
  // expected-error@+1 {{(seaimp.float-value)}}
  %v = seaimp.var "v" [0] : !seaimp.var<f32>
  sea.halt
}

// -----

sea.program @loop_state {
  %x = sea.nondet "x" [0] : f32
  // expected-error@+1 {{(loop.float-value)}}
  sea.loop iter(%x : f32) exits [^done] {
  ^head(%s: f32):
    sea.loop.exit 0
  }
^done:
  sea.halt
}

// -----

sea.program @loop_ins {
  %x = sea.nondet "x" [0] : f32
  %c0 = sea.const 0 : i32
  // expected-error@+1 {{(loop.float-value)}}
  sea.loop iter(%c0 : i32) ins(%x : f32) exits [^done] {
  ^head(%s: i32, %y: f32):
    sea.loop.exit 0
  }
^done:
  sea.halt
}

// -----

sea.program @loop_result {
  %c0 = sea.const 0 : i32
  // expected-error@+1 {{(loop.float-value)}}
  sea.loop iter(%c0 : i32) exits [^done] {
  ^head(%s: i32):
    %f = sea.nondet "f" [1] : f32
    sea.loop.exit 0 (%f : f32)
  }
^done(%r: f32):
  sea.halt
}

// -----

// expected-error@+1 {{(func.float-value)}}
sea.func @arg(%x: f32) -> i1 {
  %t = sea.const 1 : i1
  sea.return %t : i1
}

// -----

sea.func @body(%x: i32) -> i32 {
  // expected-error@+1 {{(func.float-value)}}
  %f = sea.bitcast %x : i32 to f32
  %y = sea.bitcast %f : f32 to i32
  sea.return %y : i32
}

// -----

sea.func @id(%x: i32) -> i32 {
  sea.return %x : i32
}
sea.program @call {
  %x = sea.nondet "x" [0] : f32
  // expected-error@+1 {{operand #0 must be variadic of signless integer}}
  %y = sea.call @id(%x) : (f32) -> i32
  sea.halt
}

// -----

// expected-error@+1 {{(lemma.float-value)}}
sea.lemma @arg requires {
^bb0(%x: f32):
  %t = sea.const 1 : i1
  sea.yield %t
} body {
^bb0(%x: f32):
  sea.lemma.end
} ensures {
^bb0(%x: f32):
  %t = sea.const 1 : i1
  sea.yield %t
}

// -----

sea.lemma @body requires {
^bb0(%x: i32):
  %t = sea.const 1 : i1
  sea.yield %t
} body {
^bb0(%x: i32):
  sea.lemma.end
} ensures {
^bb0(%x: i32):
  // expected-error@+1 {{(lemma.float-value)}}
  %f = sea.bitcast %x : i32 to f32
  %y = sea.bitcast %f : f32 to i32
  %t = sea.icmp eq, %x, %y : i32
  sea.yield %t
}

// -----

sea.program @box_all {
  %n = sea.const 4 : i64
  %all = sea.box.all (%i) = (0) to (%n) {
    %t = sea.trunc %i : i64 to i32
    // expected-error@+1 {{(box-all.float-value)}}
    %f = sea.bitcast %t : i32 to f32
    %g = sea.bitcast %f : f32 to i32
    %e = sea.icmp eq, %g, %t : i32
    sea.yield %e
  }
  sea.assert %all
  sea.halt
}

// -----

sea.program @box_set {
  %n = sea.const 8 : i64
  %z = sea.const 0 : i32
  %b = sea.const 64 : i64
  %p = sea.addr.from_int %b : i64 to !sea.addr<64>
  %m0 = sea.mem.const %z : !sea.mem<!sea.addr<64>, i32, keyed>
  %m1 = sea.box.set %m0[%p] (%t) = 0 to %n {
    %v = sea.trunc %t : i64 to i32
    // expected-error@+1 {{(box-set.float-value)}}
    %f = sea.bitcast %v : i32 to f32
    %g = sea.bitcast %f : f32 to i32
    sea.yield %g : i32
  } inplace : !sea.mem<!sea.addr<64>, i32, keyed>
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
