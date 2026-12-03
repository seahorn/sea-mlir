// sea-dump-loops{format=wto}: the weak topological order of each program
// (Bourdoncle's notation; sea/Analysis/Wto.h). Each program is one shape of
// loop. Blocks are named ^bbN in region order; the search visits a
// cond_br's true target first, which fixes the order of the elements. On
// reducible CFGs the pass checks the WTO against CFGLoopInfo
// (wto.loop-info: match). With edges=true each edge says which components
// it exits / enters and whether it is a feedback edge (the edge rule of the
// unroller).
// RUN: sea-opt --sea-dump-loops="format=wto edges=true" %s -o /dev/null 2>&1 | FileCheck %s

// No loop: no component.
// CHECK-LABEL: wto.program: straight
// CHECK-NEXT:  wto.names: printed
// CHECK-NEXT:  wto: ^bb0 ^bb2 ^bb1 ^bb3
// CHECK-NEXT:  wto.cfg: reducible
// CHECK-NEXT:  wto.loop-info: match
// CHECK-NOT:   feedback
// CHECK-NOT:   exits
sea.program @straight {
  %b = sea.nondet "nondet_bool" [0] : i1
  sea.cond_br %b, ^a, ^b
^a:
  sea.br ^join
^b:
  sea.br ^join
^join:
  sea.assert %b
  sea.halt
}

// One loop: the head ^bb1, the body ^bb2, the exit after the component.
// CHECK-LABEL: wto.program: one_loop
// CHECK:       wto: ^bb0 (^bb1 ^bb2) ^bb3
// CHECK-NEXT:  wto.cfg: reducible
// CHECK-NEXT:  wto.loop-info: match
// CHECK-DAG:   wto.edge: ^bb0->^bb1 entries=^bb1{{$}}
// CHECK-DAG:   wto.edge: ^bb1->^bb3 exits=^bb1{{$}}
// CHECK-DAG:   wto.edge: ^bb2->^bb1 feedback=^bb1{{$}}
sea.program @one_loop {
  %z = sea.const 0 : i8
  sea.br ^h(%z : i8)
^h(%i: i8):
  %b = sea.nondet "nondet_bool" [0] : i1
  sea.cond_br %b, ^body, ^exit
^body:
  %one = sea.const 1 : i8
  %n = sea.add %i, %one : i8
  sea.br ^h(%n : i8)
^exit:
  %c = sea.icmp eq, %i, %z : i8
  sea.assert %c
  sea.halt
}

// Nested loops: the inner component inside the outer one.
// CHECK-LABEL: wto.program: nested
// CHECK:       wto: ^bb0 (^bb1 (^bb2 ^bb3) ^bb4) ^bb5
// CHECK-NEXT:  wto.cfg: reducible
// CHECK-NEXT:  wto.loop-info: match
// CHECK-DAG:   wto.edge: ^bb1->^bb2 entries=^bb2{{$}}
// CHECK-DAG:   wto.edge: ^bb2->^bb4 exits=^bb2{{$}}
// CHECK-DAG:   wto.edge: ^bb3->^bb2 feedback=^bb2{{$}}
// CHECK-DAG:   wto.edge: ^bb4->^bb1 feedback=^bb1{{$}}
sea.program @nested {
  sea.br ^h1
^h1:
  %b1 = sea.nondet "nondet_bool" [0] : i1
  sea.cond_br %b1, ^h2, ^exit
^h2:
  %b2 = sea.nondet "nondet_bool" [1] : i1
  sea.cond_br %b2, ^body2, ^latch1
^body2:
  sea.br ^h2
^latch1:
  sea.br ^h1
^exit:
  sea.assert %b1
  sea.halt
}

// break (^bb2 -> exit) and continue (^bb3 -> head) are plain edges; the
// loop is still one component.
// CHECK-LABEL: wto.program: break_continue
// CHECK:       wto: ^bb0 (^bb1 ^bb2 ^bb3 ^bb4) ^bb5
// CHECK-NEXT:  wto.cfg: reducible
// CHECK-NEXT:  wto.loop-info: match
// CHECK-DAG:   wto.edge: ^bb2->^bb5 exits=^bb1{{$}}
// CHECK-DAG:   wto.edge: ^bb3->^bb1 feedback=^bb1{{$}}
// CHECK-DAG:   wto.edge: ^bb4->^bb1 feedback=^bb1{{$}}
sea.program @break_continue {
  sea.br ^h
^h:
  %b = sea.nondet "nondet_bool" [0] : i1
  sea.cond_br %b, ^body, ^exit
^body:
  %brk = sea.nondet "nondet_bool" [1] : i1
  sea.cond_br %brk, ^exit, ^mid
^mid:
  %cont = sea.nondet "nondet_bool" [2] : i1
  sea.cond_br %cont, ^h, ^rest
^rest:
  sea.br ^h
^exit:
  sea.assert %b
  sea.halt
}

// continue of the outer loop from inside the inner one (^bb3 -> ^bb1): a
// feedback edge of the outer component that leaves the inner one.
// CHECK-LABEL: wto.program: outer_continue
// CHECK:       wto: ^bb0 (^bb1 (^bb2 ^bb3 ^bb4) ^bb5) ^bb6
// CHECK-NEXT:  wto.cfg: reducible
// CHECK-NEXT:  wto.loop-info: match
// CHECK-DAG:   wto.edge: ^bb3->^bb1 feedback=^bb1 exits=^bb2{{$}}
// CHECK-DAG:   wto.edge: ^bb4->^bb2 feedback=^bb2{{$}}
sea.program @outer_continue {
  sea.br ^h1
^h1:
  %b1 = sea.nondet "nondet_bool" [0] : i1
  sea.cond_br %b1, ^h2, ^exit
^h2:
  %b2 = sea.nondet "nondet_bool" [1] : i1
  sea.cond_br %b2, ^body2, ^latch1
^body2:
  %c = sea.nondet "nondet_bool" [2] : i1
  sea.cond_br %c, ^h1, ^latch2
^latch2:
  sea.br ^h2
^latch1:
  sea.br ^h1
^exit:
  sea.assert %b1
  sea.halt
}

// Two loops with one header (two back edges into ^bb1): one component.
// CHECK-LABEL: wto.program: shared_header
// CHECK:       wto: ^bb0 (^bb1 ^bb2 ^bb3) ^bb4
// CHECK-NEXT:  wto.cfg: reducible
// CHECK-NEXT:  wto.loop-info: match
// CHECK-DAG:   wto.edge: ^bb2->^bb1 feedback=^bb1{{$}}
// CHECK-DAG:   wto.edge: ^bb3->^bb1 feedback=^bb1{{$}}
sea.program @shared_header {
  sea.br ^h
^h:
  %b = sea.nondet "nondet_bool" [0] : i1
  sea.cond_br %b, ^sel, ^exit
^sel:
  %c = sea.nondet "nondet_bool" [1] : i1
  sea.cond_br %c, ^l1, ^h
^l1:
  sea.br ^h
^exit:
  sea.assert %b
  sea.halt
}

// An exit across two levels: ^bb3 leaves both loops for ^bb5.
// CHECK-LABEL: wto.program: exit_two_levels
// CHECK:       wto: ^bb0 (^bb1 (^bb2 ^bb3) ^bb4) ^bb5
// CHECK-NEXT:  wto.cfg: reducible
// CHECK-NEXT:  wto.loop-info: match
// CHECK-DAG:   wto.edge: ^bb3->^bb5 exits=^bb2,^bb1{{$}}
// CHECK-DAG:   wto.edge: ^bb3->^bb2 feedback=^bb2{{$}}
sea.program @exit_two_levels {
  sea.br ^h1
^h1:
  %b1 = sea.nondet "nondet_bool" [0] : i1
  sea.cond_br %b1, ^h2, ^exit
^h2:
  %b2 = sea.nondet "nondet_bool" [1] : i1
  sea.cond_br %b2, ^body2, ^latch1
^body2:
  %c = sea.nondet "nondet_bool" [2] : i1
  sea.cond_br %c, ^exit, ^h2
^latch1:
  sea.br ^h1
^exit:
  sea.assert %b1
  sea.halt
}

// A self-loop: a component of its head alone.
// CHECK-LABEL: wto.program: self_loop
// CHECK:       wto: ^bb0 (^bb1) ^bb2
// CHECK-NEXT:  wto.cfg: reducible
// CHECK-NEXT:  wto.loop-info: match
// CHECK-DAG:   wto.edge: ^bb1->^bb1 feedback=^bb1{{$}}
// CHECK-DAG:   wto.edge: ^bb1->^bb2 exits=^bb1{{$}}
sea.program @self_loop {
  sea.br ^s
^s:
  %b = sea.nondet "nondet_bool" [0] : i1
  sea.cond_br %b, ^s, ^exit
^exit:
  sea.assert %b
  sea.halt
}

// A loop in seaimp form (variables instead of block arguments): the same
// CFG, the same WTO.
// CHECK-LABEL: wto.program: seaimp_loop
// CHECK:       wto: ^bb0 (^bb1 ^bb2) ^bb3
// CHECK-NEXT:  wto.cfg: reducible
// CHECK-NEXT:  wto.loop-info: match
sea.program @seaimp_loop {
  %i = seaimp.var "i" [1] : !seaimp.var<i32>
  %z = sea.const 0 : i32
  seaimp.set %i, %z : !seaimp.var<i32>
  sea.br ^head
^head:
  %v = seaimp.get %i : !seaimp.var<i32>
  %n = sea.const 10 : i32
  %c = sea.icmp ult, %v, %n : i32
  sea.cond_br %c, ^body, ^exit
^body:
  %one = sea.const 1 : i32
  %w = sea.add %v, %one : i32
  seaimp.set %i, %w : !seaimp.var<i32>
  sea.br ^head
^exit:
  %e = seaimp.get %i : !seaimp.var<i32>
  %ok = sea.icmp eq, %e, %n : i32
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
