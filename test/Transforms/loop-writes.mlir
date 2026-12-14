// sea::loopWrites (docs/design/LoopWriteRules.md, section 3): the written
// memory of a sea.loop, every update of its chain, and each update's base
// (an `ins` pointer), offset and length as terms of the body. The shapes
// of the rules' first uses: a flag memory cleared before the loop, i32
// counters widened by sext, constant-length memsets of 1 written out of
// order within one tile per iteration; two loops in sequence; interleaved
// halves. The analysis changes nothing.
// RUN: sea-opt --sea-stamp-block-ids --sea-test-loop-writes %s 2>&1 >/dev/null | FileCheck %s
// RUN: sea-opt --sea-stamp-block-ids %s -o %t.ref
// RUN: sea-opt --sea-stamp-block-ids --sea-test-loop-writes %s -o %t.out 2>/dev/null
// RUN: diff %t.ref %t.out

!m = !sea.mem<!sea.ptr<64>, i8>

// One tile of 16 bytes per iteration at 16 * cell, made of four memsets
// of 4 bytes at 8, 0, 12, 4 (out of order); cell steps by 1, the trip
// count is n.
// CHECK-LABEL: loop-writes.program: tiles
// CHECK-NEXT: loop-writes.loop: 1
// CHECK-NEXT: loop-writes.memory: s2
// CHECK-NEXT: loop-writes.base: x1
// CHECK-NEXT: loop-writes.update: memset offset=8+16*sext64(s1) length=4{{$}}
// CHECK-NEXT: loop-writes.update: memset offset=0+16*sext64(s1) length=4{{$}}
// CHECK-NEXT: loop-writes.update: memset offset=12+16*sext64(s1) length=4{{$}}
// CHECK-NEXT: loop-writes.update: memset offset=4+16*sext64(s1) length=4{{$}}
// CHECK-NEXT: loop-writes.updates: 4
// CHECK-NEXT: loop-writes.exits: 0
sea.program @tiles {
  %n = sea.nondet "n" [1] : i32
  %sz = sea.const 256 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %z8 = sea.const 0 : i8
  %m1 = sea.memset %m0[%a], %z8, %sz inplace : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %c0, %m1 : i32, i32, !m) ins(%n, %a : i32, !sea.ptr<64>)
      exits [^done] {
  ^head(%i: i32, %cell: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp slt, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %one = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p0 = sea.ptr.index %a_ [%cell] strides [16] offset 8 : !sea.ptr<64>, i32
    %m2 = sea.memset %m[%p0], %one, %len inplace : !m
    %p1 = sea.ptr.index %a_ [%cell] strides [16] offset 0 : !sea.ptr<64>, i32
    %m3 = sea.memset %m2[%p1], %one, %len inplace : !m
    %p2 = sea.ptr.index %a_ [%cell] strides [16] offset 12 : !sea.ptr<64>, i32
    %m4 = sea.memset %m3[%p2], %one, %len inplace : !m
    %p3 = sea.ptr.index %a_ [%cell] strides [16] offset 4 : !sea.ptr<64>, i32
    %m5 = sea.memset %m4[%p3], %one, %len inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    %cell1 = sea.add %cell, %c1 : i32
    sea.loop.next %i1, %cell1, %m5 : i32, i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  }
^done(%mf: !m):
  sea.halt
}

// The same loop twice in sequence, the second starting from the first's
// exit memory; offsets through sea.ptr.add of explicit arithmetic.
// CHECK-LABEL: loop-writes.program: twice
// CHECK-NEXT: loop-writes.loop: 1
// CHECK-NEXT: loop-writes.memory: s1
// CHECK-NEXT: loop-writes.base: x1
// CHECK-NEXT: loop-writes.update: memset offset=0+add(mul(sext64(s0), 8), 4) length=4{{$}}
// CHECK-NEXT: loop-writes.update: memset offset=0+mul(sext64(s0), 8) length=4{{$}}
// CHECK-NEXT: loop-writes.updates: 2
// CHECK-NEXT: loop-writes.exits: 0
// CHECK-NEXT: loop-writes.loop: 5
// CHECK-NEXT: loop-writes.memory: s1
// CHECK-NEXT: loop-writes.base: x1
// CHECK-NEXT: loop-writes.update: memset offset=0+add(mul(sext64(s0), 8), 4) length=4{{$}}
// CHECK-NEXT: loop-writes.update: memset offset=0+mul(sext64(s0), 8) length=4{{$}}
// CHECK-NEXT: loop-writes.updates: 2
// CHECK-NEXT: loop-writes.exits: 0
sea.program @twice {
  %n = sea.nondet "n" [1] : i32
  %sz = sea.const 128 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %z8 = sea.const 0 : i8
  %m1 = sea.memset %m0[%a], %z8, %sz inplace : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %m1 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>)
      exits [^mid] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp slt, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %one = sea.const 1 : i8
    %len = sea.const 4 : i64
    %c8 = sea.const 8 : i64
    %c4 = sea.const 4 : i64
    %w = sea.sext %i : i32 to i64
    %base = sea.mul %w, %c8 : i64
    %o1 = sea.add %base, %c4 : i64
    %p1 = sea.ptr.add %a_, %o1 : !sea.ptr<64>, i64
    %m2 = sea.memset %m[%p1], %one, %len inplace : !m
    %p0 = sea.ptr.add %a_, %base : !sea.ptr<64>, i64
    %m3 = sea.memset %m2[%p0], %one, %len inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m3 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  }
^mid(%mm: !m):
  sea.loop iter(%c0, %mm : i32, !m) ins(%n, %a : i32, !sea.ptr<64>)
      exits [^done] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp slt, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %one = sea.const 1 : i8
    %len = sea.const 4 : i64
    %c8 = sea.const 8 : i64
    %c4 = sea.const 4 : i64
    %w = sea.sext %i : i32 to i64
    %base = sea.mul %w, %c8 : i64
    %o1 = sea.add %base, %c4 : i64
    %p1 = sea.ptr.add %a_, %o1 : !sea.ptr<64>, i64
    %m2 = sea.memset %m[%p1], %one, %len inplace : !m
    %p0 = sea.ptr.add %a_, %base : !sea.ptr<64>, i64
    %m3 = sea.memset %m2[%p0], %one, %len inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m3 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  }
^done(%mf: !m):
  sea.halt
}

// Interleaved halves: iteration i of the first loop writes the 8-byte
// half-tile at 16 * i, the second loop the half at 16 * i + 8, each as two
// memsets of 4 bytes, the later one first; a pointer chain of two
// sea.ptr.add.
// CHECK-LABEL: loop-writes.program: halves
// CHECK-NEXT: loop-writes.loop: 1
// CHECK-NEXT: loop-writes.memory: s2
// CHECK-NEXT: loop-writes.base: x1
// CHECK-NEXT: loop-writes.update: memset offset=0+4+sext64(s1) length=4{{$}}
// CHECK-NEXT: loop-writes.update: memset offset=0+sext64(s1) length=4{{$}}
// CHECK-NEXT: loop-writes.updates: 2
// CHECK-NEXT: loop-writes.exits: 0
// CHECK-NEXT: loop-writes.loop: 5
// CHECK-NEXT: loop-writes.memory: s2
// CHECK-NEXT: loop-writes.base: x1
// CHECK-NEXT: loop-writes.update: memset offset=0+4+add(sext64(s1), 8) length=4{{$}}
// CHECK-NEXT: loop-writes.update: memset offset=0+add(sext64(s1), 8) length=4{{$}}
// CHECK-NEXT: loop-writes.updates: 2
// CHECK-NEXT: loop-writes.exits: 0
sea.program @halves {
  %n = sea.nondet "n" [1] : i32
  %sz = sea.const 128 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %z8 = sea.const 0 : i8
  %m1 = sea.memset %m0[%a], %z8, %sz inplace : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %c0, %m1 : i32, i32, !m) ins(%n, %a : i32, !sea.ptr<64>)
      exits [^mid] {
  ^head(%i: i32, %cell: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp slt, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %one = sea.const 1 : i8
    %len = sea.const 4 : i64
    %c4 = sea.const 4 : i64
    %w = sea.sext %cell : i32 to i64
    %q = sea.ptr.add %a_, %w : !sea.ptr<64>, i64
    %q4 = sea.ptr.add %q, %c4 : !sea.ptr<64>, i64
    %m2 = sea.memset %m[%q4], %one, %len inplace : !m
    %m3 = sea.memset %m2[%q], %one, %len inplace : !m
    %c1 = sea.const 1 : i32
    %c16 = sea.const 16 : i32
    %i1 = sea.add %i, %c1 : i32
    %cell1 = sea.add %cell, %c16 : i32
    sea.loop.next %i1, %cell1, %m3 : i32, i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  }
^mid(%mm: !m):
  sea.loop iter(%c0, %c0, %mm : i32, i32, !m) ins(%n, %a : i32, !sea.ptr<64>)
      exits [^done] {
  ^head(%i: i32, %cell: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp slt, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %one = sea.const 1 : i8
    %len = sea.const 4 : i64
    %c4 = sea.const 4 : i64
    %c8 = sea.const 8 : i64
    %w = sea.sext %cell : i32 to i64
    %h = sea.add %w, %c8 : i64
    %q = sea.ptr.add %a_, %h : !sea.ptr<64>, i64
    %q4 = sea.ptr.add %q, %c4 : !sea.ptr<64>, i64
    %m2 = sea.memset %m[%q4], %one, %len inplace : !m
    %m3 = sea.memset %m2[%q], %one, %len inplace : !m
    %c1 = sea.const 1 : i32
    %c16 = sea.const 16 : i32
    %i1 = sea.add %i, %c1 : i32
    %cell1 = sea.add %cell, %c16 : i32
    sea.loop.next %i1, %cell1, %m3 : i32, i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  }
^done(%mf: !m):
  sea.halt
}

// One update of each kind the rules handle, a store and a box.set behind
// a diamond (a block argument of the chain), a memmove reading an input
// memory, a symbolic memset length; the exit passes a written version.
// CHECK-LABEL: loop-writes.program: kinds
// CHECK-NEXT: loop-writes.loop: 1
// CHECK-NEXT: loop-writes.memory: s1
// CHECK-NEXT: loop-writes.base: x0
// CHECK-NEXT: loop-writes.update: store offset=0+s0 length=4{{$}}
// CHECK-NEXT: loop-writes.update: memset offset=0+add(s0, 4) length=x2{{$}}
// CHECK-NEXT: loop-writes.update: memmove offset=-8+2*s0 length=16{{$}}
// CHECK-NEXT: loop-writes.update: memhavoc offset=0 length=s0{{$}}
// CHECK-NEXT: loop-writes.update: mem.fill offset=32 length=3{{$}}
// CHECK-NEXT: loop-writes.update: box.set offset=0+^3.1 length=8{{$}}
// CHECK-NEXT: loop-writes.updates: 6
// CHECK-NEXT: loop-writes.exits: 0
sea.program @kinds {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<64>
  %b = sea.ptr.nondet "b" [2] : !sea.ptr<64>
  %src = sea.mem.nondet "src" [3] : !m
  %m0 = sea.mem.nondet "m" [4] : !m
  %k = sea.nondet "k" [5] : i64
  %c0 = sea.const 0 : i64
  sea.loop iter(%c0, %m0 : i64, !m) ins(%a, %src, %k, %b : !sea.ptr<64>, !m, i64, !sea.ptr<64>)
      exits [^done] {
  ^head(%i: i64, %m: !m, %a_: !sea.ptr<64>, %src_: !m, %k_: i64, %b_: !sea.ptr<64>):
    %v = sea.const 7 : i32
    %p = sea.ptr.add %a_, %i : !sea.ptr<64>, i64
    %m1 = sea.store %m[%p], %v inplace : !m, i32
    %c4 = sea.const 4 : i64
    %i4 = sea.add %i, %c4 : i64
    %q = sea.ptr.add %a_, %i4 : !sea.ptr<64>, i64
    %one = sea.const 1 : i8
    %m2 = sea.memset %m1[%q], %one, %k_ inplace : !m
    %r = sea.ptr.index %a_ [%i] strides [2] offset -8 : !sea.ptr<64>, i64
    %c16 = sea.const 16 : i64
    %m3 = sea.memmove %m2[%r], %src_[%b_], %c16 inplace : !m
    %m4 = sea.memhavoc %m3[%a_], %i [6] inplace : !m
    %f = sea.ptr.index %a_ [] strides [] offset 32 inbounds : !sea.ptr<64>
    %m5 = sea.mem.fill %m4[%f], dense<[1, 2, 3]> : tensor<3xi8> inplace : !m
    %lt = sea.icmp ult, %i, %k_ : i64
    sea.cond_br %lt, ^left, ^right
  ^left:
    sea.br ^join(%m5, %i : !m, i64)
  ^right:
    sea.br ^join(%m5, %k_ : !m, i64)
  ^join(%mj: !m, %o: i64):
    %pj = sea.ptr.add %a_, %o : !sea.ptr<64>, i64
    %c8 = sea.const 8 : i64
    %m6 = sea.box.set %mj[%pj] (%t) = 0 to %c8 {
      %y = sea.const 1 : i8
      sea.yield %y : i8
    } inplace : !m
    %c1 = sea.const 1 : i64
    %i1 = sea.add %i, %c1 : i64
    %e = sea.icmp eq, %i1, %k_ : i64
    sea.cond_br %e, ^out, ^next
  ^next:
    sea.loop.next %i1, %m6 : i64, !m
  ^out:
    sea.loop.exit 0 (%m6 : !m)
  }
^done(%mf: !m):
  sea.halt
}

// No written memory: a memory state that is only read, an input memory
// read, and a loop with integer state only.
// CHECK-LABEL: loop-writes.program: reads
// CHECK-NEXT: loop-writes.loop: 1
// CHECK-NEXT: loop-writes.memory: none
// CHECK-NEXT: loop-writes.updates: 0
// CHECK-NEXT: loop-writes.exits: -
// CHECK-NEXT: loop-writes.loop: 5
// CHECK-NEXT: loop-writes.memory: none
// CHECK-NEXT: loop-writes.updates: 0
// CHECK-NEXT: loop-writes.exits: -
sea.program @reads {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [2] : !m
  %c0 = sea.const 0 : i8
  sea.loop iter(%c0, %m0 : i8, !m) ins(%a : !sea.ptr<64>) exits [^mid] {
  ^head(%s: i8, %m: !m, %a_: !sea.ptr<64>):
    %x = sea.load %m[%a_] : !m -> i8
    %z = sea.icmp eq, %x, %s : i8
    sea.cond_br %z, ^out, ^next
  ^next:
    sea.loop.next %x, %m : i8, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  }
^mid(%mm: !m):
  sea.loop iter(%c0 : i8) ins(%mm, %a : !m, !sea.ptr<64>) exits [^done] {
  ^head(%s: i8, %m: !m, %a_: !sea.ptr<64>):
    %x = sea.load %m[%a_] : !m -> i8
    %z = sea.icmp eq, %x, %s : i8
    sea.cond_br %z, ^out, ^next
  ^next:
    sea.loop.next %x : i8
  ^out:
    sea.loop.exit 0
  }
^done:
  sea.halt
}

// Offsets: a sea.ptr.index with a negative stride and an i32 index, a
// sea.ptr.add of a zext'd i32, an offset loaded from an input memory
// (sources invariant, unwritten-memory); an update on a path that ends only in
// sea.loop.exit; a memmove whose source is a version of the chain.
// CHECK-LABEL: loop-writes.program: offsets
// CHECK-NEXT: loop-writes.loop: 1
// CHECK-NEXT: loop-writes.memory: s1
// CHECK-NEXT: loop-writes.base: x0
// CHECK-NEXT: loop-writes.update: store offset=100+-4*sext64(s0) length=1{{$}}
// CHECK-NEXT: loop-writes.update: store offset=0+zext64(s0) length=1{{$}}
// CHECK-NEXT: loop-writes.update: memmove offset=0+load(mem, x0) length=8 offset-from=invariant,unwritten-memory{{$}}
// CHECK-NEXT: loop-writes.update: store offset=0 length=1{{$}}
// CHECK-NEXT: loop-writes.updates: 4
// CHECK-NEXT: loop-writes.exits: 0
sea.program @offsets {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<64>
  %t = sea.mem.nondet "t" [2] : !m
  %m0 = sea.mem.nondet "m" [3] : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %m0 : i32, !m) ins(%a, %t : !sea.ptr<64>, !m)
      exits [^done] {
  ^head(%j: i32, %m: !m, %a_: !sea.ptr<64>, %t_: !m):
    %v = sea.const 1 : i8
    %p = sea.ptr.index %a_ [%j] strides [-4] offset 100 : !sea.ptr<64>, i32
    %m1 = sea.store %m[%p], %v inplace : !m, i8
    %z = sea.zext %j : i32 to i64
    %q = sea.ptr.add %a_, %z : !sea.ptr<64>, i64
    %m2 = sea.store %m1[%q], %v inplace : !m, i8
    %o = sea.load %t_[%a_] : !m -> i64
    %r = sea.ptr.add %a_, %o : !sea.ptr<64>, i64
    %len = sea.const 8 : i64
    %m3 = sea.memmove %m2[%r], %m2[%a_], %len inplace : !m
    %c9 = sea.const 9 : i32
    %e = sea.icmp eq, %j, %c9 : i32
    sea.cond_br %e, ^ex, ^nx
  ^ex:
    %m4 = sea.store %m3[%a_], %v inplace : !m, i8
    sea.loop.exit 0 (%m4 : !m)
  ^nx:
    %c1 = sea.const 1 : i32
    %j1 = sea.add %j, %c1 : i32
    sea.loop.next %j1, %m3 : i32, !m
  }
^done(%mf: !m):
  sea.halt
}

// An offset from a nondet of the body, and an integer cycle in a block the
// head does not reach (it reaches no source: printed as a constant). The
// exit passes the written chain as its operand 1.
// CHECK-LABEL: loop-writes.program: not_state
// CHECK-NEXT: loop-writes.loop: 1
// CHECK-NEXT: loop-writes.memory: s1
// CHECK-NEXT: loop-writes.base: x0
// CHECK-NEXT: loop-writes.update: store offset=0+nondet() length=1 offset-from=nondet{{$}}
// CHECK-NEXT: loop-writes.update: store offset=0+add({{.*}}, 1) length=1{{$}}
// CHECK-NEXT: loop-writes.updates: 2
// CHECK-NEXT: loop-writes.exits: 1
sea.program @not_state {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [2] : !m
  %c0 = sea.const 0 : i64
  sea.loop iter(%c0, %m0 : i64, !m) ins(%a : !sea.ptr<64>) exits [^done] {
  ^head(%i: i64, %m: !m, %a_: !sea.ptr<64>):
    %o = sea.nondet "o" [3] : i64
    %p = sea.ptr.add %a_, %o : !sea.ptr<64>, i64
    %v = sea.const 1 : i8
    %m1 = sea.store %m[%p], %v inplace : !m, i8
    sea.loop.exit 0 (%i, %m1 : i64, !m)
  ^dead:
    %c1 = sea.const 1 : i64
    %j = sea.add %j, %c1 : i64
    %q = sea.ptr.add %a_, %j : !sea.ptr<64>, i64
    %w = sea.const 2 : i8
    %m2 = sea.store %m[%q], %w inplace : !m, i8
    sea.loop.next %i, %m2 : i64, !m
  }
^done(%k: i64, %mf: !m):
  sea.halt
}

// The sources of offsets and lengths (LoopWrite::offsetSources /
// lengthSources): a load of a memory state component the loop does not
// write (s2), a nondet of a body-made memory read, and a length loaded
// from the written memory (s1).
// CHECK-LABEL: loop-writes.program: sources
// CHECK-NEXT: loop-writes.loop: 1
// CHECK-NEXT: loop-writes.memory: s1
// CHECK-NEXT: loop-writes.base: x0
// CHECK-NEXT: loop-writes.update: store offset={{.*}} length=1 offset-from=invariant,state-memory{{$}}
// CHECK-NEXT: loop-writes.update: store offset={{.*}} length=1 offset-from=invariant,nondet,unwritten-memory{{$}}
// CHECK-NEXT: loop-writes.update: memset offset={{.*}} length={{.*}} length-from=invariant,written-memory{{$}}
// CHECK-NEXT: loop-writes.updates: 3
sea.program @sources {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [2] : !m
  %t0 = sea.mem.nondet "t" [3] : !m
  %c0 = sea.const 0 : i64
  sea.loop iter(%c0, %m0, %t0 : i64, !m, !m) ins(%a : !sea.ptr<64>) exits [^done] {
  ^head(%i: i64, %m: !m, %t: !m, %a_: !sea.ptr<64>):
    %v = sea.const 1 : i8
    %o = sea.load %t[%a_] : !m -> i64
    %p = sea.ptr.add %a_, %o : !sea.ptr<64>, i64
    %m1 = sea.store %m[%p], %v inplace : !m, i8
    %f = sea.mem.nondet "f" [4] : !m
    %c0b = sea.const 0 : i64
    %fp = sea.ptr.add %a_, %c0b : !sea.ptr<64>, i64
    %o2 = sea.load %f[%fp] : !m -> i64
    %q = sea.ptr.add %a_, %o2 : !sea.ptr<64>, i64
    %m2 = sea.store %m1[%q], %v inplace : !m, i8
    %l = sea.load %m2[%a_] : !m -> i64
    %m3 = sea.memset %m2[%a_], %v, %l inplace : !m
    sea.loop.next %i, %m3, %t : i64, !m, !m
  }
^done:
  sea.halt
}

// A pointer-indexed shadow written memory (docs/design/LoopWriteRules.md,
// stage 9): the same analysis as for a data memory.
// CHECK-LABEL: loop-writes.program: shadow
// CHECK-NEXT: loop-writes.loop: 1
// CHECK-NEXT: loop-writes.memory: s1
// CHECK-NEXT: loop-writes.base: x1
// CHECK-NEXT: loop-writes.update: memset offset=0+8*sext64(s0) length=8{{$}}
// CHECK-NEXT: loop-writes.updates: 1
sea.program @shadow {
  %n = sea.nondet "n" [1] : i32
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %z8 = sea.const 0 : i8
  %f0 = sea.mem.const %z8 shadow : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %f0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>)
      exits [^done] {
  ^head(%i: i32, %f: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp slt, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %one = sea.const 1 : i8
    %len = sea.const 8 : i64
    %p = sea.ptr.index %a_ [%i] strides [8] offset 0 : !sea.ptr<64>, i32
    %f1 = sea.memset %f[%p], %one, %len inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %f1 : i32, !m
  ^out:
    sea.loop.exit 0 (%f : !m)
  }
^done(%ff: !m):
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
