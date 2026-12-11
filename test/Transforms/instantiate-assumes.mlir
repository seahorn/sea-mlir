// RUN: sea-opt --mlir-print-debuginfo --log=warn.instances.load-in-loop:2 --sea-instantiate-assumes='manifest=%t.json' %s -o %t.mlir 2>%t.err
// RUN: sea-opt %t.mlir | FileCheck %s
// RUN: FileCheck %s --check-prefix=MAN < %t.json
// RUN: FileCheck %s --check-prefix=WARN < %t.err
// RUN: not sea-opt --sea-instantiate-assumes %s 2>&1 | FileCheck %s --check-prefix=NOMAN
// RUN: not sea-opt --sea-instantiate-assumes='manifest=%t.2.json' %s 2>&1 | FileCheck %s --check-prefix=NODBG
// RUN: not sea-vc %t.mlir --program=cfg_loop --lower 2>&1 | FileCheck %s --check-prefix=STAYS
// RUN: not sea-opt --mlir-print-debuginfo --sea-instantiate-assumes='manifest=%t.nodir/m.json' %s -o /dev/null 2>&1 | FileCheck %s --check-prefix=OUT

// sea-instantiate-assumes (docs/design/LoopWriteRules.md, section 5): the
// rewrite of a precondition on a root input memory into prophecy indices,
// branch instances and pins at the loads, and the assumptions it does not
// take (each stays, with a warning; sea-vc refuses it as before).

// Keyed cells: one prophecy index per load, the instance in a branch at
// the assumption, the pin right before the load.
// CHECK-LABEL: sea.program @keyed {
// CHECK: %[[T:.*]] = sea.mem.nondet "T" [0]
// CHECK: %[[N:.*]] = sea.nondet "N" [1]
// CHECK: %[[E:.*]] = sea.nondet "instances.b0.0" [3] : i64
// CHECK: %[[IN:.*]] = sea.icmp ult, %[[E]], %[[N]] : i64
// CHECK: sea.cond_br %[[IN]], ^[[INST:.*]], ^[[JOIN:.*]]
// CHECK: ^[[INST]]:
// CHECK: %[[A:.*]] = sea.addr.from_int %[[E]]
// CHECK: sea.load %[[T]][%[[A]]]
// CHECK: sea.assume
// CHECK: sea.br ^[[JOIN]]
// CHECK: ^[[JOIN]]:
// CHECK: %[[J:.*]] = sea.nondet "j" [2]
// CHECK: %[[PIN:.*]] = sea.icmp eq, %[[E]], %[[J]] : i64
// CHECK-NEXT: sea.assume %[[PIN]]
// CHECK-NEXT: sea.load %[[T]]
// CHECK-NOT: sea.box.all
// CHECK: sea.halt

// Byte entries of 4 bytes: the domain assert, and a load at 4j + 2 that
// straddles two entries: two terms, (tau + 0) / 4 and (tau + 3) / 4.
// CHECK-LABEL: sea.program @bytes {
// CHECK: %[[Z:.*]] = sea.icmp eq, %[[NB:.*]], %{{.*}} : i64
// CHECK: %[[L:.*]] = sea.mul %[[NB]], %{{.*}} : i64
// CHECK: %[[D:.*]] = sea.ptr.dereferenceable %{{.*}}, %[[L]]
// CHECK: %[[F:.*]] = sea.icmp ule, %[[NB]], %{{.*}} : i64
// CHECK: %[[FD:.*]] = sea.and %[[F]], %[[D]] : i1
// CHECK: %[[OK:.*]] = sea.or %[[Z]], %[[FD]] : i1
// CHECK: sea.assert %[[OK]]
// CHECK: sea.nondet "instances.b0.0"
// CHECK: sea.nondet "instances.b0.1"
// CHECK-COUNT-2: sea.cond_br
// CHECK: sea.udiv
// CHECK: sea.assume
// CHECK: sea.udiv
// CHECK: sea.assume
// CHECK: sea.load %{{.*}} -> i32
// CHECK: sea.halt

// MAN: "format": "sea-instances-manifest"
// MAN: "aligned": {
// MAN: "refusal": "instances.memory-form",
// MAN: "assume_cycle": {
// MAN: "refusal": "instances.assume-in-loop",
// MAN: "bytes": {
// MAN: "asserts": [
// MAN: "at_name": "sea.instances.domain",
// MAN-NEXT: "role": "domain"
// MAN: "basis": "sea-bed",
// MAN: "entry_bytes": 4,
// MAN: "form": "byte-entries",
// MAN: "instance_sites": [
// MAN-NEXT: 4,
// MAN-NEXT: 5
// MAN: "reasons": [
// MAN-NEXT: "no-witness"
// MAN: "status": "incomplete",
// MAN: "terms": [
// MAN: "part": 0,
// MAN: "part": 3,
// MAN: "witness": {
// MAN-NEXT: "args": [
// MAN-NEXT: "i64"
// MAN-NEXT: ],
// MAN-NEXT: "name": "bytes.pre.b0.witness",
// MAN-NEXT: "present": false,
// MAN-NEXT: "result": "i32"
// MAN: "cfg_loop": {
// MAN: "refusal": "instances.load-in-loop",
// MAN-NEXT: "status": "refused",
// MAN: "claim": {
// MAN: "refusal": "instances.claim-uses",
// MAN: "keyed": {
// MAN: "basis": "analogy",
// MAN: "form": "keyed-cells",
// MAN: "not_root": {
// MAN: "refusal": "instances.memory-root",
// MAN: "other_ptr": {
// MAN: "pointer-not-chained"
// MAN: "status": "incomplete",
// MAN: "sea_loop": {
// MAN: "refusal": "instances.load-in-loop",
// MAN: "shape": {
// MAN: "refusal": "instances.box-shape",
// MAN: "two_mems": {
// MAN: "refusal": "instances.body-form",
// MAN: "undominated": {
// MAN: "read-not-dominated"
// MAN: "status": "incomplete",
// MAN: "written": {
// MAN: "refusal": "instances.written-memory",
// MAN: "version": 1

// WARN-DAG: a load of the memory may run more than once (a CFG cycle){{.*}}[instances.load-in-loop]
// WARN-DAG: the memory is passed to a sea.loop that is not summarized{{.*}}[instances.load-in-loop]
// WARN-DAG: the box does not start at 0{{.*}}[instances.box-shape]
// WARN-DAG: the body reads more than one memory version{{.*}}[instances.body-form]
// WARN-DAG: an update of the memory's chain runs before the assumption{{.*}}[instances.written-memory]
// WARN-DAG: [instances.claim-uses]
// WARN-DAG: [instances.memory-root]

// WARN-DAG: [instances.assume-in-loop]
// WARN-DAG: [instances.memory-form]

// NOMAN: [instances.manifest-missing]
// OUT: [instances.manifest-out]
// NODBG: [instances.manifest-no-debuginfo]
// The refused assumption stays, and sea-vc refuses it.
// STAYS: [box-all.use-assume]

!k = !sea.mem<!sea.addr<64>, i64, keyed>
!m = !sea.mem<!sea.ptr<64>, i8>

sea.program @keyed {
  %T = sea.mem.nondet "T" [0] : !k
  %N = sea.nondet "N" [1] : i64
  %c4 = sea.const 4 : i64
  %all = sea.box.all (%e) = (0) to (%N) {
    %a = sea.addr.from_int %e : i64 to !sea.addr<64>
    %v = sea.load %T[%a] : !k -> i64
    %f = sea.udiv %e, %c4 : i64
    %eq = sea.icmp eq, %v, %f : i64
    sea.yield %eq
  }
  sea.assume %all
  %j = sea.nondet "j" [2] : i64
  %aj = sea.addr.from_int %j : i64 to !sea.addr<64>
  %x = sea.load %T[%aj] : !k -> i64
  %fj = sea.udiv %j, %c4 : i64
  %ok = sea.icmp eq, %x, %fj : i64
  sea.assert %ok
  sea.halt
}

sea.program @bytes {
  %T = sea.mem.nondet "T" [0] : !m
  %c4 = sea.const 4 : i64
  %c16 = sea.const 16 : i64
  %c = sea.alloca %c16 align 4 [1] : i64 -> !sea.ptr<64>
  %N = sea.nondet "N" [2] : i64
  %all = sea.box.all (%t) = (0) to (%N) {
    %o = sea.mul %t, %c4 : i64
    %p = sea.ptr.add %c, %o : !sea.ptr<64>, i64
    %v = sea.load %T[%p] : !m -> i32
    %b = sea.const 64 : i32
    %lt = sea.icmp ult, %v, %b : i32
    sea.yield %lt
  }
  sea.assume %all
  %j = sea.nondet "j" [3] : i64
  %oj = sea.mul %j, %c4 : i64
  %c2 = sea.const 2 : i64
  %oj2 = sea.add %oj, %c2 : i64
  %pj = sea.ptr.add %c, %oj2 : !sea.ptr<64>, i64
  %x = sea.load %T[%pj] : !m -> i32
  %lim = sea.const 4194304 : i32
  %ok = sea.icmp ult, %x, %lim : i32
  sea.assert %ok
  sea.halt
}

// The load runs twice (i = 0, 1): one prophecy index cannot pin both, so
// the assumption is refused (instantiated, the unrolled program would be
// unsat: a false proof of `assert 0`).
sea.program @cfg_loop {
  %T = sea.mem.nondet "T" [0] : !k
  %c2 = sea.const 2 : i64
  %all = sea.box.all (%t) = (0) to (%c2) {
    %a = sea.addr.from_int %t : i64 to !sea.addr<64>
    %v = sea.load %T[%a] : !k -> i64
    %b = sea.const 10 : i64
    %lt = sea.icmp ult, %v, %b : i64
    sea.yield %lt
  }
  sea.assume %all
  %c0 = sea.const 0 : i64
  sea.br ^head(%c0 : i64)
^head(%i: i64):
  %more = sea.icmp ult, %i, %c2 : i64
  sea.cond_br %more, ^body, ^exit
^body:
  %ai = sea.addr.from_int %i : i64 to !sea.addr<64>
  %x = sea.load %T[%ai] : !k -> i64
  %c1 = sea.const 1 : i64
  %i1 = sea.add %i, %c1 : i64
  sea.br ^head(%i1 : i64)
^exit:
  %f = sea.const false
  sea.assert %f
  sea.halt
}

// The memory is an input of a sea.loop that is not summarized.
sea.program @sea_loop {
  %T = sea.mem.nondet "T" [0] : !k
  %c2 = sea.const 2 : i64
  %all = sea.box.all (%t) = (0) to (%c2) {
    %a = sea.addr.from_int %t : i64 to !sea.addr<64>
    %v = sea.load %T[%a] : !k -> i64
    %b = sea.const 10 : i64
    %lt = sea.icmp ult, %v, %b : i64
    sea.yield %lt
  }
  sea.assume %all
  %c0 = sea.const 0 : i64
  sea.loop iter(%c0 : i64) ins(%T : !k) exits [^done] {
  ^h(%i: i64, %T_: !k):
    %ai = sea.addr.from_int %i : i64 to !sea.addr<64>
    %x = sea.load %T_[%ai] : !k -> i64
    sea.loop.exit 0
  }
^done:
  sea.halt
}

// A box from 1 with step 2.
sea.program @shape {
  %T = sea.mem.nondet "T" [0] : !k
  %N = sea.nondet "N" [1] : i64
  %all = sea.box.all (%t) = (1) to (%N) step (2) {
    %a = sea.addr.from_int %t : i64 to !sea.addr<64>
    %v = sea.load %T[%a] : !k -> i64
    %b = sea.const 10 : i64
    %lt = sea.icmp ult, %v, %b : i64
    sea.yield %lt
  }
  sea.assume %all
  sea.halt
}

// The body reads two memories.
sea.program @two_mems {
  %T = sea.mem.nondet "T" [0] : !k
  %U = sea.mem.nondet "U" [1] : !k
  %N = sea.nondet "N" [2] : i64
  %all = sea.box.all (%t) = (0) to (%N) {
    %a = sea.addr.from_int %t : i64 to !sea.addr<64>
    %v = sea.load %T[%a] : !k -> i64
    %w = sea.load %U[%a] : !k -> i64
    %lt = sea.icmp ult, %v, %w : i64
    sea.yield %lt
  }
  sea.assume %all
  sea.halt
}

// A store to T before the assumption (Q14).
sea.program @written {
  %T = sea.mem.nondet "T" [0] : !k
  %N = sea.nondet "N" [1] : i64
  %z = sea.const 0 : i64
  %a0 = sea.addr.from_int %z : i64 to !sea.addr<64>
  %T1 = sea.store %T[%a0], %z : !k, i64
  %all = sea.box.all (%t) = (0) to (%N) {
    %a = sea.addr.from_int %t : i64 to !sea.addr<64>
    %v = sea.load %T[%a] : !k -> i64
    %b = sea.const 10 : i64
    %lt = sea.icmp ult, %v, %b : i64
    sea.yield %lt
  }
  sea.assume %all
  sea.halt
}

// The claim is also asserted.
sea.program @claim {
  %T = sea.mem.nondet "T" [0] : !k
  %N = sea.nondet "N" [1] : i64
  %all = sea.box.all (%t) = (0) to (%N) {
    %a = sea.addr.from_int %t : i64 to !sea.addr<64>
    %v = sea.load %T[%a] : !k -> i64
    %b = sea.const 10 : i64
    %lt = sea.icmp ult, %v, %b : i64
    sea.yield %lt
  }
  sea.assume %all
  sea.assert %all
  sea.halt
}

// A constant memory, not a free root.
sea.program @not_root {
  %z = sea.const 0 : i64
  %T = sea.mem.const %z : !k
  %N = sea.nondet "N" [1] : i64
  %all = sea.box.all (%t) = (0) to (%N) {
    %a = sea.addr.from_int %t : i64 to !sea.addr<64>
    %v = sea.load %T[%a] : !k -> i64
    %b = sea.const 10 : i64
    %lt = sea.icmp ult, %v, %b : i64
    sea.yield %lt
  }
  sea.assume %all
  sea.halt
}

// A load through a pointer that is not chained from the table's base:
// no term (it may alias an entry), incomplete.
sea.program @other_ptr {
  %T = sea.mem.nondet "T" [0] : !m
  %c4 = sea.const 4 : i64
  %c16 = sea.const 16 : i64
  %c = sea.alloca %c16 align 4 [1] : i64 -> !sea.ptr<64>
  %d = sea.alloca %c16 align 4 [2] : i64 -> !sea.ptr<64>
  %all = sea.box.all (%t) = (0) to (%c4) {
    %o = sea.mul %t, %c4 : i64
    %p = sea.ptr.add %c, %o : !sea.ptr<64>, i64
    %v = sea.load %T[%p] : !m -> i32
    %b = sea.const 64 : i32
    %lt = sea.icmp ult, %v, %b : i32
    sea.yield %lt
  }
  sea.assume %all
  %x = sea.load %T[%d] : !m -> i32
  sea.halt
}

// The assumption in one branch, the load after the join: no term,
// incomplete.
sea.program @undominated {
  %T = sea.mem.nondet "T" [0] : !k
  %N = sea.nondet "N" [1] : i64
  %c = sea.nondet "c" [2] : i1
  sea.cond_br %c, ^a, ^b
^a:
  %all = sea.box.all (%t) = (0) to (%N) {
    %a = sea.addr.from_int %t : i64 to !sea.addr<64>
    %v = sea.load %T[%a] : !k -> i64
    %b = sea.const 10 : i64
    %lt = sea.icmp ult, %v, %b : i64
    sea.yield %lt
  }
  sea.assume %all
  sea.br ^b
^b:
  %z = sea.const 0 : i64
  %a0 = sea.addr.from_int %z : i64 to !sea.addr<64>
  %x = sea.load %T[%a0] : !k -> i64
  sea.halt
}

// The assumption in a cycle of the CFG: it may run more than once.
sea.program @assume_cycle {
  %T = sea.mem.nondet "T" [0] : !k
  %N = sea.nondet "N" [1] : i64
  sea.br ^h
^h:
  %all = sea.box.all (%t) = (0) to (%N) {
    %a = sea.addr.from_int %t : i64 to !sea.addr<64>
    %v = sea.load %T[%a] : !k -> i64
    %b = sea.const 10 : i64
    %lt = sea.icmp ult, %v, %b : i64
    sea.yield %lt
  }
  sea.assume %all
  %c = sea.nondet "c" [2] : i1
  sea.cond_br %c, ^h, ^x
^x:
  sea.halt
}

// A memory of aligned 4-byte words: not a form the pass takes.
sea.program @aligned {
  %T = sea.mem.nondet "T" [0] : !sea.mem<!sea.ptr<64>, i32, aligned>
  %c16 = sea.const 16 : i64
  %c4 = sea.const 4 : i64
  %c = sea.alloca %c16 align 4 [1] : i64 -> !sea.ptr<64>
  %all = sea.box.all (%t) = (0) to (%c4) {
    %o = sea.mul %t, %c4 : i64
    %p = sea.ptr.add %c, %o : !sea.ptr<64>, i64
    %v = sea.load %T[%p] : !sea.mem<!sea.ptr<64>, i32, aligned> -> i32
    %b = sea.const 64 : i32
    %lt = sea.icmp ult, %v, %b : i32
    sea.yield %lt
  }
  sea.assume %all
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
