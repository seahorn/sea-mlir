// sea::loopWrites refusals (docs/design/LoopWriteRules.md, sections 3 and
// 4.4): one loop per program, each refused with the kind the rules report;
// the test pass reports every loop, then fails.
// RUN: not sea-opt --sea-test-loop-writes %s -o /dev/null 2>&1 | FileCheck %s

!m = !sea.mem<!sea.ptr<64>, i8>

// Two memory state components, both written.
// CHECK-LABEL: loop-writes.program: two_memories
// CHECK-NEXT: loop-writes.loop: #0
// CHECK-NEXT: loop-writes.refused: summarize.write-memories
// CHECK: memory state components 0 and 1 are both written{{.*}}[summarize.write-memories]
sea.program @two_memories {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [2] : !m
  %g0 = sea.mem.nondet "g" [3] : !m
  sea.loop iter(%m0, %g0 : !m, !m) ins(%a : !sea.ptr<64>) exits [^done] {
  ^head(%m: !m, %g: !m, %a_: !sea.ptr<64>):
    %v = sea.const 1 : i8
    %m1 = sea.store %m[%a_], %v inplace : !m, i8
    %g1 = sea.store %g[%a_], %v inplace : !m, i8
    sea.loop.next %m1, %g1 : !m, !m
  }
^done:
  sea.halt
}

// A tracked store: it also writes its object's modified mark.
// CHECK-LABEL: loop-writes.program: tracked
// CHECK-NEXT: loop-writes.loop: #0
// CHECK-NEXT: loop-writes.refused: summarize.write-op
// CHECK: a tracked update (sea.store){{.*}}[summarize.write-op]
sea.program @tracked {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [2] : !m
  sea.loop iter(%m0 : !m) ins(%a : !sea.ptr<64>) exits [^done] {
  ^head(%m: !m, %a_: !sea.ptr<64>):
    %v = sea.const 1 : i8
    %m1 = sea.store %m[%a_], %v inplace tracked : !m, i8
    sea.loop.next %m1 : !m
  }
^done:
  sea.halt
}

// sea.mem.reset_modified is an update of the chain the rules do not handle.
// CHECK-LABEL: loop-writes.program: reset
// CHECK-NEXT: loop-writes.loop: #0
// CHECK-NEXT: loop-writes.refused: summarize.write-op
// CHECK: (sea.mem.reset_modified){{.*}}[summarize.write-op]
sea.program @reset {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [2] : !m
  sea.loop iter(%m0 : !m) ins(%a : !sea.ptr<64>) exits [^done] {
  ^head(%m: !m, %a_: !sea.ptr<64>):
    %m1 = sea.mem.reset_modified %m[%a_] inplace : !m
    sea.loop.next %m1 : !m
  }
^done:
  sea.halt
}

// A strided sea.box.set.
// CHECK-LABEL: loop-writes.program: strided_set
// CHECK-NEXT: loop-writes.loop: #0
// CHECK-NEXT: loop-writes.refused: summarize.write-op
// CHECK: a sea.box.set of stride 2 (only stride 1){{.*}}[summarize.write-op]
sea.program @strided_set {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [2] : !m
  sea.loop iter(%m0 : !m) ins(%a : !sea.ptr<64>) exits [^done] {
  ^head(%m: !m, %a_: !sea.ptr<64>):
    %c4 = sea.const 4 : i64
    %m1 = sea.box.set %m[%a_] (%t) = 0 to %c4 stride 2 {
      %y = sea.const 1 : i8
      sea.yield %y : i8
    } inplace : !m
    sea.loop.next %m1 : !m
  }
^done:
  sea.halt
}

// A nested sea.loop carries the written memory.
// CHECK-LABEL: loop-writes.program: inner
// CHECK-NEXT: loop-writes.loop: #0
// CHECK-NEXT: loop-writes.refused: summarize.write-op
// CHECK: a nested sea.loop carries the written memory{{.*}}[summarize.write-op]
// CHECK-NEXT: loop-writes.loop: #1
// CHECK-NEXT: loop-writes.memory: s0
// CHECK-NEXT: loop-writes.base: x0
// CHECK-NEXT: loop-writes.update: store offset=0 length=1
sea.program @inner {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [2] : !m
  sea.loop iter(%m0 : !m) ins(%a : !sea.ptr<64>) exits [^done] {
  ^head(%m: !m, %a_: !sea.ptr<64>):
    sea.loop iter(%m : !m) ins(%a_ : !sea.ptr<64>) exits [^back] {
    ^ihead(%im: !m, %ia: !sea.ptr<64>):
      %v = sea.const 1 : i8
      %im1 = sea.store %im[%ia], %v inplace : !m, i8
      sea.loop.exit 0 (%im1 : !m)
    }
  ^back(%m1: !m):
    sea.loop.next %m1 : !m
  }
^done:
  sea.halt
}

// The next state is a memory made in the body, not a version of the chain.
// CHECK-LABEL: loop-writes.program: replaced
// CHECK-NEXT: loop-writes.loop: #0
// CHECK-NEXT: loop-writes.refused: summarize.write-op
// CHECK: sea.loop.next passes, as memory state component 0, a memory that is not a version of its chain{{.*}}[summarize.write-op]
sea.program @replaced {
  %m0 = sea.mem.nondet "m" [1] : !m
  sea.loop iter(%m0 : !m) exits [^done] {
  ^head(%m: !m):
    %f = sea.mem.nondet "f" [2] : !m
    sea.loop.next %f : !m
  }
^done:
  sea.halt
}

// A block argument joins the chain with a memory made in the body.
// CHECK-LABEL: loop-writes.program: joined
// CHECK-NEXT: loop-writes.loop: #0
// CHECK-NEXT: loop-writes.refused: summarize.write-op
// CHECK: a block argument of the body receives a memory that is not a version of a memory state component's chain{{.*}}[summarize.write-op]
sea.program @joined {
  %m0 = sea.mem.nondet "m" [1] : !m
  %c = sea.nondet "c" [2] : i1
  sea.loop iter(%m0 : !m) ins(%c : i1) exits [^done] {
  ^head(%m: !m, %c_: i1):
    sea.cond_br %c_, ^l, ^r
  ^l:
    sea.br ^j(%m : !m)
  ^r:
    %f = sea.mem.nondet "f" [3] : !m
    sea.br ^j(%f : !m)
  ^j(%mj: !m):
    sea.loop.next %mj : !m
  }
^done:
  sea.halt
}

// The update pointer goes through a sea.select of two inputs.
// CHECK-LABEL: loop-writes.program: select_ptr
// CHECK-NEXT: loop-writes.loop: #0
// CHECK-NEXT: loop-writes.refused: summarize.write-base
// CHECK: it starts at a sea.select{{.*}}[summarize.write-base]
sea.program @select_ptr {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<64>
  %b = sea.ptr.nondet "b" [2] : !sea.ptr<64>
  %c = sea.nondet "c" [3] : i1
  %m0 = sea.mem.nondet "m" [4] : !m
  sea.loop iter(%m0 : !m) ins(%a, %b, %c : !sea.ptr<64>, !sea.ptr<64>, i1)
      exits [^done] {
  ^head(%m: !m, %a_: !sea.ptr<64>, %b_: !sea.ptr<64>, %c_: i1):
    %p = sea.select %c_, %a_, %b_ : !sea.ptr<64>
    %c1 = sea.const 1 : i64
    %q = sea.ptr.add %p, %c1 : !sea.ptr<64>, i64
    %v = sea.const 1 : i8
    %m1 = sea.store %m[%q], %v inplace : !m, i8
    sea.loop.next %m1 : !m
  }
^done:
  sea.halt
}

// The update pointer is a pointer of the loop's state.
// CHECK-LABEL: loop-writes.program: state_ptr
// CHECK-NEXT: loop-writes.loop: #0
// CHECK-NEXT: loop-writes.refused: summarize.write-base
// CHECK: it starts at a state pointer of the loop (not an `ins` pointer){{.*}}[summarize.write-base]
sea.program @state_ptr {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [2] : !m
  sea.loop iter(%a, %m0 : !sea.ptr<64>, !m) exits [^done] {
  ^head(%p: !sea.ptr<64>, %m: !m):
    %v = sea.const 1 : i8
    %m1 = sea.store %m[%p], %v inplace : !m, i8
    %c1 = sea.const 1 : i64
    %p1 = sea.ptr.add %p, %c1 : !sea.ptr<64>, i64
    sea.loop.next %p1, %m1 : !sea.ptr<64>, !m
  }
^done:
  sea.halt
}

// Two `ins` pointers as bases, even of one object.
// CHECK-LABEL: loop-writes.program: two_bases
// CHECK-NEXT: loop-writes.loop: #0
// CHECK-NEXT: loop-writes.refused: summarize.write-base
// CHECK: two updates have different `ins` pointers as base (0 and 1){{.*}}[summarize.write-base]
sea.program @two_bases {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [2] : !m
  sea.loop iter(%m0 : !m) ins(%a, %a : !sea.ptr<64>, !sea.ptr<64>)
      exits [^done] {
  ^head(%m: !m, %a_: !sea.ptr<64>, %a2: !sea.ptr<64>):
    %v = sea.const 1 : i8
    %m1 = sea.store %m[%a_], %v inplace : !m, i8
    %m2 = sea.store %m1[%a2], %v inplace : !m, i8
    sea.loop.next %m2 : !m
  }
^done:
  sea.halt
}

// The offset counter in a memory cell of a second object, loaded at the
// top of the body and stored back at its end; tiles of 8 bytes made of
// four 2-byte memsets of the flag object: two bases.
// CHECK-LABEL: loop-writes.program: counter_cell
// CHECK-NEXT: loop-writes.loop: #0
// CHECK-NEXT: loop-writes.refused: summarize.write-base
// CHECK: two updates have different `ins` pointers as base (1 and 2){{.*}}[summarize.write-base]
sea.program @counter_cell {
  %n = sea.nondet "n" [1] : i32
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %c4 = sea.const 4 : i64
  %cnt = sea.alloca %c4 align 4 [3] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [4] : !m
  %z8 = sea.const 0 : i8
  %m1 = sea.memset %m0[%a], %z8, %sz inplace : !m
  %z32 = sea.const 0 : i32
  %m2 = sea.store %m1[%cnt], %z32 inplace : !m, i32
  sea.loop iter(%z32, %m2 : i32, !m) ins(%n, %a, %cnt : i32, !sea.ptr<64>, !sea.ptr<64>)
      exits [^done] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>, %cnt_: !sea.ptr<64>):
    %lt = sea.icmp slt, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %off = sea.load %m[%cnt_] : !m -> i32
    %one = sea.const 1 : i8
    %len = sea.const 2 : i64
    %p0 = sea.ptr.index %a_ [%off] strides [1] offset 2 : !sea.ptr<64>, i32
    %m3 = sea.memset %m[%p0], %one, %len inplace : !m
    %p1 = sea.ptr.index %a_ [%off] strides [1] offset 0 : !sea.ptr<64>, i32
    %m4 = sea.memset %m3[%p1], %one, %len inplace : !m
    %p2 = sea.ptr.index %a_ [%off] strides [1] offset 6 : !sea.ptr<64>, i32
    %m5 = sea.memset %m4[%p2], %one, %len inplace : !m
    %p3 = sea.ptr.index %a_ [%off] strides [1] offset 4 : !sea.ptr<64>, i32
    %m6 = sea.memset %m5[%p3], %one, %len inplace : !m
    %c8 = sea.const 8 : i32
    %off1 = sea.add %off, %c8 : i32
    %m7 = sea.store %m6[%cnt_], %off1 inplace : !m, i32
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m7 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  }
^done(%mf: !m):
  sea.halt
}

// A shadow written memory indexed by addresses (the rules take a
// pointer-indexed shadow memory only).
// CHECK-LABEL: loop-writes.program: shadow
// CHECK-NEXT: loop-writes.loop: #0
// CHECK-NEXT: loop-writes.refused: summarize.write-memory-kind
// CHECK: the written memory (state component 0) is not a data or shadow memory of the exact byte layout indexed by !sea.ptr<64>{{.*}}[summarize.write-memory-kind]
sea.program @shadow {
  %a = sea.nondet "a" [1] : i64
  %z = sea.const 0 : i8
  %m0 = sea.mem.const %z shadow : !sea.mem<!sea.addr<64>, i8>
  sea.loop iter(%m0 : !sea.mem<!sea.addr<64>, i8>) ins(%a : i64) exits [^done] {
  ^head(%m: !sea.mem<!sea.addr<64>, i8>, %a_: i64):
    %v = sea.const 1 : i8
    %p = sea.addr.from_int %a_ : i64 to !sea.addr<64>
    %m1 = sea.store %m[%p], %v inplace : !sea.mem<!sea.addr<64>, i8>, i8
    sea.loop.next %m1 : !sea.mem<!sea.addr<64>, i8>
  }
^done:
  sea.halt
}

// A keyed shadow written memory (a cell of any width at every byte):
// the rules take the exact byte layout only.
// CHECK-LABEL: loop-writes.program: shadow_keyed
// CHECK-NEXT: loop-writes.loop: #0
// CHECK-NEXT: loop-writes.refused: summarize.write-memory-kind
// CHECK: the written memory (state component 0) is not a data or shadow memory of the exact byte layout indexed by !sea.ptr<64>{{.*}}[summarize.write-memory-kind]
sea.program @shadow_keyed {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<64>
  %z = sea.const 0 : i8
  %m0 = sea.mem.const %z shadow : !sea.mem<!sea.ptr<64>, i8, keyed>
  sea.loop iter(%m0 : !sea.mem<!sea.ptr<64>, i8, keyed>) ins(%a : !sea.ptr<64>)
      exits [^done] {
  ^head(%m: !sea.mem<!sea.ptr<64>, i8, keyed>, %a_: !sea.ptr<64>):
    %v = sea.const 1 : i8
    %m1 = sea.store %m[%a_], %v inplace : !sea.mem<!sea.ptr<64>, i8, keyed>, i8
    sea.loop.next %m1 : !sea.mem<!sea.ptr<64>, i8, keyed>
  }
^done:
  sea.halt
}

// A written memory that is a shadow memory on one path and a data memory
// on the other (MemoryRoles: Mixed; sea-verify-shadow refuses it too,
// shadow.mixed-chain).
// CHECK-LABEL: loop-writes.program: shadow_mixed
// CHECK-NEXT: loop-writes.loop: #0
// CHECK-NEXT: loop-writes.refused: summarize.write-memory-kind
// CHECK: the written memory (state component 0) is not a data or shadow memory of the exact byte layout indexed by !sea.ptr<64>{{.*}}[summarize.write-memory-kind]
sea.program @shadow_mixed {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<64>
  %c = sea.nondet "c" [2] : i1
  %z = sea.const 0 : i8
  %s0 = sea.mem.const %z shadow : !m
  %d0 = sea.mem.nondet "d" [3] : !m
  sea.cond_br %c, ^l(%s0 : !m), ^l(%d0 : !m)
^l(%m0: !m):
  sea.loop iter(%m0 : !m) ins(%a : !sea.ptr<64>) exits [^done] {
  ^head(%m: !m, %a_: !sea.ptr<64>):
    %v = sea.const 1 : i8
    %m1 = sea.store %m[%a_], %v inplace : !m, i8
    sea.loop.next %m1 : !m
  }
^done:
  sea.halt
}

// A word layout.
// CHECK-LABEL: loop-writes.program: words
// CHECK-NEXT: loop-writes.loop: #0
// CHECK-NEXT: loop-writes.refused: summarize.write-memory-kind
sea.program @words {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [2] : !sea.mem<!sea.ptr<64>, i32, aligned>
  sea.loop iter(%m0 : !sea.mem<!sea.ptr<64>, i32, aligned>) ins(%a : !sea.ptr<64>)
      exits [^done] {
  ^head(%m: !sea.mem<!sea.ptr<64>, i32, aligned>, %a_: !sea.ptr<64>):
    %v = sea.const 1 : i32
    %m1 = sea.store %m[%a_], %v inplace : !sea.mem<!sea.ptr<64>, i32, aligned>, i32
    sea.loop.next %m1 : !sea.mem<!sea.ptr<64>, i32, aligned>
  }
^done:
  sea.halt
}

// Two memory state components whose chains meet at a block argument.
// CHECK-LABEL: loop-writes.program: chains_meet
// CHECK-NEXT: loop-writes.loop: #0
// CHECK-NEXT: loop-writes.refused: summarize.write-memories
// CHECK: the chains of memory state components 0 and 1 meet at a block argument{{.*}}[summarize.write-memories]
sea.program @chains_meet {
  %c = sea.nondet "c" [1] : i1
  %m0 = sea.mem.nondet "m" [2] : !m
  %g0 = sea.mem.nondet "g" [3] : !m
  sea.loop iter(%m0, %g0 : !m, !m) ins(%c : i1) exits [^done] {
  ^head(%m: !m, %g: !m, %c_: i1):
    sea.cond_br %c_, ^l, ^r
  ^l:
    sea.br ^j(%m, %g : !m, !m)
  ^r:
    sea.br ^j(%g, %m : !m, !m)
  ^j(%x: !m, %y: !m):
    sea.loop.next %x, %y : !m, !m
  }
^done:
  sea.halt
}

// A memory over 32-bit pointers.
// CHECK-LABEL: loop-writes.program: ptr32
// CHECK-NEXT: loop-writes.loop: #0
// CHECK-NEXT: loop-writes.refused: summarize.write-memory-kind
sea.program @ptr32 {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<32>
  %m0 = sea.mem.nondet "m" [2] : !sea.mem<!sea.ptr<32>, i8>
  sea.loop iter(%m0 : !sea.mem<!sea.ptr<32>, i8>) ins(%a : !sea.ptr<32>)
      exits [^done] {
  ^head(%m: !sea.mem<!sea.ptr<32>, i8>, %a_: !sea.ptr<32>):
    %v = sea.const 1 : i8
    %m1 = sea.store %m[%a_], %v inplace : !sea.mem<!sea.ptr<32>, i8>, i8
    sea.loop.next %m1 : !sea.mem<!sea.ptr<32>, i8>
  }
^done:
  sea.halt
}

// The update pointer is a block argument of the body.
// CHECK-LABEL: loop-writes.program: arg_ptr
// CHECK-NEXT: loop-writes.loop: #0
// CHECK-NEXT: loop-writes.refused: summarize.write-base
// CHECK: it starts at a block argument of the body{{.*}}[summarize.write-base]
sea.program @arg_ptr {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<64>
  %b = sea.ptr.nondet "b" [2] : !sea.ptr<64>
  %c = sea.nondet "c" [3] : i1
  %m0 = sea.mem.nondet "m" [4] : !m
  sea.loop iter(%m0 : !m) ins(%a, %b, %c : !sea.ptr<64>, !sea.ptr<64>, i1)
      exits [^done] {
  ^head(%m: !m, %a_: !sea.ptr<64>, %b_: !sea.ptr<64>, %c_: i1):
    sea.cond_br %c_, ^l, ^r
  ^l:
    sea.br ^j(%a_ : !sea.ptr<64>)
  ^r:
    sea.br ^j(%b_ : !sea.ptr<64>)
  ^j(%p: !sea.ptr<64>):
    %v = sea.const 1 : i8
    %m1 = sea.store %m[%p], %v inplace : !m, i8
    sea.loop.next %m1 : !m
  }
^done:
  sea.halt
}

// The update pointer is loaded from an input memory.
// CHECK-LABEL: loop-writes.program: loaded_ptr
// CHECK-NEXT: loop-writes.loop: #0
// CHECK-NEXT: loop-writes.refused: summarize.write-base
// CHECK: it starts at a sea.load{{.*}}[summarize.write-base]
sea.program @loaded_ptr {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<64>
  %t = sea.mem.nondet "t" [2] : !m
  %m0 = sea.mem.nondet "m" [3] : !m
  sea.loop iter(%m0 : !m) ins(%a, %t : !sea.ptr<64>, !m) exits [^done] {
  ^head(%m: !m, %a_: !sea.ptr<64>, %t_: !m):
    %p = sea.load %t_[%a_] : !m -> !sea.ptr<64>
    %v = sea.const 1 : i8
    %m1 = sea.store %m[%p], %v inplace : !m, i8
    sea.loop.next %m1 : !m
  }
^done:
  sea.halt
}

// The next state swaps two memory components.
// CHECK-LABEL: loop-writes.program: next_swapped
// CHECK-NEXT: loop-writes.loop: #0
// CHECK-NEXT: loop-writes.refused: summarize.write-op
// CHECK: sea.loop.next passes, as memory state component 0, a memory that is not a version of its chain{{.*}}[summarize.write-op]
sea.program @next_swapped {
  %m0 = sea.mem.nondet "m" [1] : !m
  %g0 = sea.mem.nondet "g" [2] : !m
  sea.loop iter(%m0, %g0 : !m, !m) exits [^done] {
  ^head(%m: !m, %g: !m):
    sea.loop.next %g, %m : !m, !m
  }
^done:
  sea.halt
}

// One exit passes two versions of the written chain (a fork): the rules
// model an exit's memory as one value. The stores are persistent (no
// `inplace`): two in-place updates of one version do not verify.
// CHECK-LABEL: loop-writes.program: fork
// CHECK-NEXT: loop-writes.loop: #0
// CHECK-NEXT: loop-writes.refused: summarize.write-op
// CHECK: sea.loop.exit passes two versions of the written memory's chain (operands 0 and 1; one per exit){{.*}}[summarize.write-op]
sea.program @fork {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [2] : !m
  sea.loop iter(%m0 : !m) ins(%a : !sea.ptr<64>) exits [^done] {
  ^head(%m: !m, %a_: !sea.ptr<64>):
    %v = sea.const 1 : i8
    %m1 = sea.store %m[%a_], %v : !m, i8
    %m2 = sea.store %m[%a_], %v : !m, i8
    sea.loop.exit 0 (%m1, %m2 : !m, !m)
  }
^done(%x: !m, %y: !m):
  sea.halt
}

// A pointer chain that is a cycle, in a block the head does not reach.
// CHECK-LABEL: loop-writes.program: unreach_ptr
// CHECK-NEXT: loop-writes.loop: #0
// CHECK-NEXT: loop-writes.refused: summarize.write-base
// CHECK: it starts at a sea.ptr.add{{.*}}[summarize.write-base]
sea.program @unreach_ptr {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [2] : !m
  sea.loop iter(%m0 : !m) ins(%a : !sea.ptr<64>) exits [^done] {
  ^head(%m: !m, %a_: !sea.ptr<64>):
    sea.loop.next %m : !m
  ^dead:
    %c1 = sea.const 1 : i64
    %p = sea.ptr.add %p, %c1 : !sea.ptr<64>, i64
    %v = sea.const 1 : i8
    %m1 = sea.store %m[%p], %v inplace : !m, i8
    sea.loop.next %m1 : !m
  }
^done:
  sea.halt
}

// A memory block argument of a block without predecessors.
// CHECK-LABEL: loop-writes.program: predless
// CHECK-NEXT: loop-writes.loop: #0
// CHECK-NEXT: loop-writes.refused: summarize.write-op
// CHECK: a memory block argument of a body block without predecessors{{.*}}[summarize.write-op]
sea.program @predless {
  %m0 = sea.mem.nondet "m" [1] : !m
  sea.loop iter(%m0 : !m) exits [^done] {
  ^head(%m: !m):
    sea.loop.next %m : !m
  ^dead(%x: !m):
    sea.loop.next %m : !m
  }
^done:
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
