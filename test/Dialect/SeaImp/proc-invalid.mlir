// RUN: sea-opt %s -split-input-file -verify-diagnostics -allow-unregistered-dialect

// Each refusal of the first version of procedures is a verifier error of
// its own kind (docs/design/Procedures.md, section 2).

// expected-error@+1 {{a memory argument is not supported in the first version (proc.memory-arg)}}
seaimp.proc @mem_arg(%m: !sea.mem<!sea.ptr<64>, i8>) {
  seaimp.return
}

// -----

// expected-error@+1 {{(proc.memory-arg)}}
seaimp.proc @mem_result() -> !sea.mem<!sea.ptr<64>, i8> {
  %m = sea.mem.nondet "m" [0] : !sea.mem<!sea.ptr<64>, i8>
  seaimp.return %m : !sea.mem<!sea.ptr<64>, i8>
}

// -----

// expected-error@+1 {{argument type '!sea.struct<i8, i8>' is not a signless integer, a float (f64, f32, f16, bf16) or a !sea.ptr (proc.signature)}}
seaimp.proc @struct_arg(%s: !sea.struct<i8, i8>) {
  seaimp.return
}

// -----

// expected-error@+1 {{(proc.signature)}}
seaimp.proc @addr_result(%a: !sea.addr<64>) -> !sea.addr<64> {
  seaimp.return %a : !sea.addr<64>
}

// -----

// expected-error@+1 {{(proc.body)}}
seaimp.proc private @decl(i32) -> i32

// -----

seaimp.proc @mem_var() {
  // expected-error@+1 {{(proc.memory-var;}}
  %m = seaimp.var "m" [0] : !seaimp.var<!sea.mem<!sea.ptr<64>, i8>>
  seaimp.return
}

// -----

seaimp.proc @mem_op(%p: !sea.ptr<64>) -> i8 {
  // expected-error@+1 {{(proc.memory;}}
  %m = sea.mem.nondet "m" [0] : !sea.mem<!sea.ptr<64>, i8>
  %v = sea.load %m[%p] : !sea.mem<!sea.ptr<64>, i8> -> i8
  seaimp.return %v : i8
}

// -----

seaimp.proc @tracking() {
  // expected-error@+1 {{(proc.memory;}}
  sea.tracking_on
  seaimp.return
}

// -----

seaimp.proc @alloca() -> !sea.ptr<64> {
  %n = sea.const 4 : i64
  // expected-error@+1 {{(proc.alloc;}}
  %p = sea.alloca %n align 4 [0] : i64 -> !sea.ptr<64>
  seaimp.return %p : !sea.ptr<64>
}

// -----

seaimp.proc @global() -> !sea.ptr<64> {
  // expected-error@+1 {{(proc.alloc;}}
  %g = sea.global @g size 4 align 4 : !sea.ptr<64>
  seaimp.return %g : !sea.ptr<64>
}

// -----

seaimp.proc @free(%p: !sea.ptr<64>) {
  // expected-error@+1 {{(proc.alloc;}}
  sea.free %p : !sea.ptr<64>
  seaimp.return
}

// -----

seaimp.proc @halt() {
  // expected-error@+1 {{(proc.halt;}}
  sea.halt
}

// -----

seaimp.proc @unreachable() {
  // expected-error@+1 {{a path that blocks is sea.assume of 0 followed by a seaimp.return (proc.unreachable;}}
  sea.unreachable
}

// -----

seaimp.proc @cover(%c: i1) {
  // expected-error@+1 {{(proc.cover;}}
  sea.cover %c
  seaimp.return
}

// -----

seaimp.proc @loop(%n: i8) {
  %z = sea.const 0 : i8
  // expected-error@+1 {{(proc.loop;}}
  sea.loop iter(%z : i8) ins(%n : i8) exits [^done] {
  ^h(%i: i8, %n_: i8):
    sea.loop.exit 0
  }
^done:
  seaimp.return
}

// -----

seaimp.proc @weak_print(%x: i32) {
  // expected-error@+1 {{(proc.weak-print;}}
  sea.print "x" = "x" : i32
  seaimp.return
}

// -----

seaimp.proc @block_ids() {
  // expected-error@+1 {{(proc.block-ids;}}
  seaimp.return {sea.block_ids = ["0"]}
}

// -----

seaimp.proc @loop_name() {
  // expected-error@+1 {{(proc.block-ids;}}
  sea.br ^bb1 {sea.loop_name = "l"}
^bb1:
  seaimp.return
}

// -----

seaimp.proc @site_ctx() -> i8 {
  // expected-error@+1 {{contexts come from unrolling, which runs after inlining (proc.site-context;}}
  %a = sea.nondet "nd" [0] ctx [1] : i8
  seaimp.return %a : i8
}

// -----

seaimp.proc @leaf() {
  seaimp.return
}

seaimp.proc @nested() {
  // expected-error@+1 {{(proc.nested-call;}}
  seaimp.call @leaf() : () -> ()
  seaimp.return
}

// -----

seaimp.proc @other() {
  // expected-error@+1 {{'test.op' is not allowed in a procedure body (proc.op;}}
  "test.op"() : () -> ()
  seaimp.return
}

// -----

seaimp.proc @apply(%x: i32) {
  // expected-error@+1 {{(lemma.apply-place)}}
  sea.apply @l(%x : i32)
  seaimp.return
}

sea.lemma @l body {
^bb0(%x: i32):
  sea.lemma.end
} ensures {
^bb0(%x: i32):
  %t = sea.const 1 : i1
  sea.yield %t
}

// -----

seaimp.proc @dup_site() {
  // expected-note@+1 {{previous use here}}
  %a = sea.nondet "nd" [1] : i32
  // expected-error@+1 {{duplicate nondet site 1}}
  %b = sea.nondet "nd" [1] : i32
  seaimp.return
}

// -----

// A procedure's sites are its own namespace: the program's site 0 and the
// procedure's site 0 do not clash.
seaimp.proc @own_sites() -> i32 {
  %a = sea.nondet "nd" [0] : i32
  seaimp.return %a : i32
}

sea.program @own_sites_main {
  %a = sea.nondet "nd" [0] : i32
  %r = seaimp.call @own_sites() : () -> i32
  sea.halt
}

// -----

seaimp.proc @ret_types(%x: i32) -> i32 {
  // expected-error@+1 {{operand types must be the result types of @ret_types (proc.return-types)}}
  seaimp.return
}

// -----

sea.program @undefined {
  // expected-error@+1 {{no seaimp.proc named @nope (proc.undefined)}}
  seaimp.call @nope() : () -> ()
  sea.halt
}

// -----

sea.func @mac(%x: i32) -> i32 {
  sea.return %x : i32
}

sea.program @callee_func {
  %a = sea.nondet "nd" [0] : i32
  // expected-error@+1 {{@mac is a sea.func, not a seaimp.proc (proc.callee)}}
  %r = seaimp.call @mac(%a) : (i32) -> i32
  sea.halt
}

// -----

seaimp.proc @p(%x: i32) -> i32 {
  seaimp.return %x : i32
}

sea.program @call_types {
  %a = sea.nondet "nd" [0] : i8
  // expected-error@+1 {{operand and result types must be the signature of @p (proc.call-types)}}
  %r = seaimp.call @p(%a) : (i8) -> i32
  sea.halt
}

// -----

seaimp.proc @p() -> i32 {
  %a = sea.nondet "nd" [0] : i32
  seaimp.return %a : i32
}

sea.func @in_macro(%x: i32) -> i32 {
  // expected-error@+1 {{must be in a block of a sea.program (not in sea.func; proc.call-place}}
  %r = seaimp.call @p() : () -> i32
  sea.return %r : i32
}

// -----

seaimp.proc @p() {
  seaimp.return
}

sea.program @call_with_ids {
  // expected-error@+1 {{(proc.block-ids;}}
  seaimp.call @p() : () -> ()
  // expected-note@+1 {{ids here}}
  sea.halt {sea.block_ids = ["0"]}
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
