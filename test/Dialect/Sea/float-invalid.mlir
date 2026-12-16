// RUN: sea-opt %s -split-input-file -verify-diagnostics
// Float values (docs/design/FloatingPoint.md, S1a): the formats are f32,
// f16 and bf16 only; a bitcast is between a float and the integer of its
// width; the places not audited for floats (sea.loop state, inputs and
// results) refuse them with a kind.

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

sea.program @loop_struct_state {
  %st = sea.struct.nondet "s" [0] : !sea.struct<f32, i8>
  // expected-error@+1 {{(loop.float-value)}}
  sea.loop iter(%st : !sea.struct<f32, i8>) exits [^done] {
  ^head(%s: !sea.struct<f32, i8>):
    sea.loop.exit 0
  }
^done:
  sea.halt
}

// -----

sea.func @id(%x: i32) -> i32 {
  sea.return %x : i32
}
sea.program @call {
  %x = sea.nondet "x" [0] : f32
  // expected-error@+1 {{operand and result types must be the signature of @id}}
  %y = sea.call @id(%x) : (f32) -> i32
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
