// RUN: sea-opt %s | sea-opt | FileCheck %s
// Float values (docs/design/FloatingPoint.md, S1a): f32 / f16 / bf16
// constants (NaN payloads kept in hex form), nondets, selects, block
// arguments, bitcasts and prints round-trip; the environment attribute
// sea.fp_env too.

// CHECK: sea.fp_env = {denormal = "ieee", fp_to_int = "saturate", nan = "canonical"}
module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
// CHECK-LABEL: sea.program @moves
sea.program @moves {
  // CHECK: sea.const 1.5{{0*}}e+00 : f32
  %a = sea.const 1.5 : f32
  // CHECK: sea.const 0x7FC00001 : f32
  %n = sea.const 0x7FC00001 : f32
  // CHECK: sea.const -0.0{{0*}}e+00 : f16
  %z = sea.const -0.0 : f16
  // CHECK: sea.const 0x7FC1 : bf16
  %q = sea.const 0x7FC1 : bf16
  // CHECK: sea.nondet "nondet_float" [0] : f32
  %x = sea.nondet "nondet_float" [0] : f32
  // CHECK: sea.nondet "nondet_bf16" [1] : bf16
  %h = sea.nondet "nondet_bf16" [1] : bf16
  %c = sea.nondet "c" [2] : i1
  // CHECK: sea.select %{{.*}}, %{{.*}}, %{{.*}} : f32
  %s = sea.select %c, %x, %n : f32
  // CHECK: sea.bitcast %{{.*}} : f32 to i32
  %i = sea.bitcast %s : f32 to i32
  // CHECK: sea.bitcast %{{.*}} : i16 to f16
  %j = sea.bitcast %h : bf16 to i16
  %f = sea.bitcast %j : i16 to f16
  // CHECK: sea.print "s" %{{.*}} : f32
  sea.print "s" %s : f32
  // CHECK: sea.print "x" = "nd.0" : f32
  sea.print "x" = "nd.0" : f32
  // CHECK: sea.br ^bb1(%{{.*}} : f16)
  sea.br ^bb1(%f : f16)
// CHECK: ^bb1(%{{.*}}: f16)
^bb1(%y: f16):
  sea.print "y" %y : f16
  sea.halt
}
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
