// RUN: sea-opt %s -split-input-file -verify-diagnostics --allow-unregistered-dialect

// The macro verifier (docs/design/PureFunctions.md, section 2): integer
// signature with a result, one block of pure integer sea ops ending in
// sea.return, calls of existing macros with their signature, no recursion;
// sea.func_addr of a macro.

sea.func @nondet(%x: i32) -> i32 {
  // expected-error@+1 {{not allowed in a sea.func body: an op with effects}}
  %n = sea.nondet "n" [0] : i32
  sea.return %n : i32
}

// -----

sea.func @assert(%x: i1) -> i1 {
  // expected-error@+1 {{not allowed in a sea.func body: an op with effects}}
  sea.assert %x
  sea.return %x : i1
}

// -----

sea.func @assume(%x: i1) -> i1 {
  // expected-error@+1 {{not allowed in a sea.func body: an op with effects}}
  sea.assume %x
  sea.return %x : i1
}

// -----

sea.func @cover(%x: i1) -> i1 {
  // expected-error@+1 {{not allowed in a sea.func body: an op with effects}}
  sea.cover %x
  sea.return %x : i1
}

// -----

sea.func @addr_op(%x: i8) -> i8 {
  %z = sea.const 0 : i64
  // expected-error@+1 {{not allowed in a sea.func body: a non-integer, non-float operand or result}}
  %a = sea.addr.from_int %z : i64 to !sea.addr<64>
  sea.return %x : i8
}

// -----

sea.func @nsw(%x: i32) -> i32 {
  // expected-error@+1 {{not allowed in a sea.func body: a no-wrap promise}}
  %y = sea.add %x, %x nsw : i32
  sea.return %y : i32
}

// -----

// expected-error@+1 {{region with at most 1 blocks}}
sea.func @two_blocks(%x: i1) -> i1 {
  sea.br ^bb1
^bb1:
  sea.return %x : i1
}

// -----

// expected-error@+1 {{arguments and results must be signless integers}}
sea.func @ptr_arg(%p: !sea.ptr<64>) -> i1 {
  %t = sea.const 1 : i1
  sea.return %t : i1
}

// -----

// expected-error@+1 {{arguments and results must be signless integers}}
sea.func @signed_arg(%x: si32) -> i1 {
  %t = sea.const 1 : i1
  sea.return %t : i1
}

// -----

sea.func @box(%n: i64) -> i1 {
  // expected-error@+1 {{not allowed in a sea.func body: control flow or a nested region}}
  %b = sea.box.all (%t) = (0) to (%n) {
    %f = sea.const 1 : i1
    sea.yield %f
  }
  sea.return %b : i1
}

// -----

sea.func @print(%x: i32) -> i32 {
  // expected-error@+1 {{not allowed in a sea.func body: an op with effects}}
  sea.print "x" %x : i32
  sea.return %x : i32
}

// -----

sea.func @unregistered(%x: i32) -> i32 {
  // expected-error@+1 {{not allowed in a sea.func body: an op of another dialect}}
  %y = "foo.bar"(%x) : (i32) -> i32
  sea.return %y : i32
}

// -----

sea.program @inv_unregistered {
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) exits [^done] {
  ^h(%i: i32):
    sea.loop.exit 0
  } inv {
  ^bb0(%i: i32):
    // expected-error@+1 {{not allowed in a sea.loop summary (inv): an op of another dialect}}
    %t = "foo.bar"(%i) : (i32) -> i1
    sea.yield %t
  }
^done:
  sea.halt
}

// -----

sea.program @box_unregistered {
  %n = sea.const 4 : i64
  %b = sea.box.all (%t) = (0) to (%n) {
    // expected-error@+1 {{an op of another dialect}}
    %f = "foo.bar"(%t) : (i64) -> i1
    sea.yield %f
  }
  sea.assert %b
  sea.halt
}

// -----

// expected-error@+1 {{needs at least one result}}
sea.func @no_result(%x: i32) {
  sea.return
}

// -----

sea.func @ret_type(%x: i32) -> i1 {
  // expected-error@+1 {{operand types must be the result types}}
  sea.return %x : i32
}

// -----

sea.func @self(%x: i32) -> i32 {
  // expected-error@+1 {{recursive call of "self" (call.recursive}}
  %y = sea.call @self(%x) : (i32) -> i32
  sea.return %y : i32
}

// -----

// mutual: the first call the symbol verifier checks is reported
sea.func @even(%x: i32) -> i1 {
  %y = sea.call @odd(%x) : (i32) -> i1
  sea.return %y : i1
}
sea.func @odd(%x: i32) -> i1 {
  // expected-error@+1 {{recursive call of "odd" (call.recursive}}
  %y = sea.call @even(%x) : (i32) -> i1
  sea.return %y : i1
}

// -----

sea.program @unknown {
  %x = sea.const 1 : i32
  // expected-error@+1 {{no sea.func named @nope}}
  %y = sea.call @nope(%x) : (i32) -> i32
  sea.halt
}

// -----

sea.program @not_func {
  %x = sea.const 1 : i32
  // expected-error@+1 {{@not_func is no sea.func}}
  %y = sea.call @not_func(%x) : (i32) -> i32
  sea.halt
}

// -----

sea.func @id(%x: i32) -> i32 {
  sea.return %x : i32
}
sea.program @types {
  %x = sea.const 1 : i64
  // expected-error@+1 {{operand and result types must be the signature of @id}}
  %y = sea.call @id(%x) : (i64) -> i32
  sea.halt
}

// -----

sea.func @id(%x: i32) -> i32 {
  sea.return %x : i32
}
sea.program @addr {
  // expected-error@+1 {{@id is a sea.func (a macro), not a function with an address}}
  %f = sea.func_addr @id : !sea.ptr<64>
  sea.halt
}

// -----

sea.program @ret_outside {
  %x = sea.const 1 : i32
  // expected-error@+1 {{expects parent op 'sea.func'}}
  sea.return %x : i32
}

// -----

// A declaration must be private: its definition comes from a side file.
// expected-error@+1 {{is a declaration (no body), which must be private: write `sea.func private`, and give the definition in a side file passed with --link, or add `attributes {sea.uf}` to leave it an uninterpreted function (func.visibility)}}
sea.func @public_decl(i32) -> i1

// -----

sea.func private @decl(i32) -> i1
sea.program @p {
  %a = sea.const 1 : i32
  // expected-error@+1 {{operand and result types must be the signature of @decl}}
  %c = sea.call @decl(%a, %a) : (i32, i32) -> i1
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
