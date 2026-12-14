// The loop write rules footprint and distinct of sea-summarize-loops
// (docs/design/LoopWriteRules.md, sections 4.1, 4.3 and 4.4): the
// declarations, the asserts in the loop body, the manifest (version 2:
// rules, writes, functions, the roles `within` and `distinct`), and each
// refusal, an error per loop and rule with the manifest still written.
// RUN: rm -rf %t && split-file --leading-lines %s %t
// DEFINE: %{rules} = sea-opt --mlir-print-debuginfo --sea-stamp-block-ids --sea-summarize-loops

// instrument-only: P', the loop with its asserts and nothing summarized.
// RUN: %{rules}='footprint=1 distinct=1 instrument-only=true manifest=%t/p.json' %t/rw.mlir -o %t/p.mlir
// RUN: sea-opt %t/p.mlir | FileCheck %s --check-prefix=P
// RUN: FileCheck %s --check-prefix=LOC < %t/p.mlir
// RUN: FileCheck %s --check-prefix=PMAN < %t/p.json
// The calls of the footprint functions at the top of the head block, over
// the integer state components and the integer inputs.
// P: sea.loop iter
// P: ^bb0(%[[I:[^:]+]]: i32, %{{[^:]+}}: !sea.mem<!sea.ptr<64>, i8>, %[[N:[^:]+]]: i32, %[[L:[^:]+]]: i64, %{{[^:]+}}: !sea.ptr<64>):
// P-NEXT: %[[LO:[0-9]+]] = sea.call @rw.loop.1.fp.lo(%[[I]], %[[N]], %[[L]]) : (i32, i32, i64) -> i64
// P-NEXT: %[[LEN:[0-9]+]] = sea.call @rw.loop.1.fp.len(%[[I]], %[[N]], %[[L]]) : (i32, i32, i64) -> i64
// The ghost of distinct at the top of the block of the updates.
// P: %[[Z:[0-9]+]] = sea.const 0 : i8
// P-NEXT: %[[ONE:[0-9]+]] = sea.const 1 : i8
// P-NEXT: %[[D0:[0-9]+]] = sea.mem.const %[[Z]] shadow : !sea.mem<!sea.ptr<64>, i8>
// The store (4 bytes): first the distinct check and mark, then the store,
// then the within test at offset 4 + 8 * sext(i).
// P: %[[P0:[0-9]+]] = sea.ptr.index %{{.*}}[%[[I]]] strides [8] offset 4
// P-NEXT: %[[L0:[0-9]+]] = sea.const 4 : i64
// P-NEXT: %[[B0:[0-9]+]] = sea.box.all (%[[T:[^)]+]]) = (0) to (%[[L0]]) {
// P-NEXT: %[[Q:[0-9]+]] = sea.ptr.add %[[P0]], %[[T]] : !sea.ptr<64>, i64
// P-NEXT: %[[X:[0-9]+]] = sea.load %[[D0]][%[[Q]]] : !sea.mem<!sea.ptr<64>, i8> -> i8
// P-NEXT: %[[E:[0-9]+]] = sea.icmp eq, %[[X]], %[[Z]] : i8
// P-NEXT: sea.yield %[[E]]
// P: sea.assert %[[B0]]
// P-NEXT: %[[D1:[0-9]+]] = sea.memset %[[D0]][%[[P0]]], %[[ONE]], %[[L0]] inplace
// P-NEXT: sea.store %{{.*}}[%[[P0]]], %{{.*}} inplace : !sea.mem<!sea.ptr<64>, i8>, i32
// P-NEXT: %[[W:[0-9]+]] = sea.sext %[[I]] : i32 to i64
// P-NEXT: %[[S:[0-9]+]] = sea.const 8 : i64
// P-NEXT: %[[M:[0-9]+]] = sea.mul %[[W]], %[[S]] : i64
// P-NEXT: %[[C:[0-9]+]] = sea.const 4 : i64
// P-NEXT: %[[O:[0-9]+]] = sea.add %[[M]], %[[C]] : i64
// P-NEXT: %[[LL:[0-9]+]] = sea.const 4 : i64
// P-NEXT: %[[DD:[0-9]+]] = sea.sub %[[O]], %[[LO]] : i64
// P-NEXT: %[[Z64:[0-9]+]] = sea.const 0 : i64
// P-NEXT: %[[ISZ:[0-9]+]] = sea.icmp eq, %[[LL]], %[[Z64]] : i64
// P-NEXT: %[[ST:[0-9]+]] = sea.icmp ule, %[[DD]], %[[LEN]] : i64
// P-NEXT: %[[R:[0-9]+]] = sea.sub %[[LEN]], %[[DD]] : i64
// P-NEXT: %[[FIT:[0-9]+]] = sea.icmp ule, %[[LL]], %[[R]] : i64
// P-NEXT: %[[AND:[0-9]+]] = sea.and %[[ST]], %[[FIT]] : i1
// P-NEXT: %[[OK:[0-9]+]] = sea.or %[[ISZ]], %[[AND]] : i1
// P-NEXT: sea.assert %[[OK]]
// The memset of symbolic length: the ghost's memset and the box take it.
// P: sea.box.all (%{{[^)]+}}) = (0) to (%[[L]]) {
// P: sea.load %[[D1]]
// P: sea.memset %[[D1]][%{{[0-9]+}}], %[[ONE]], %[[L]] inplace
// P: sea.icmp eq, %[[L]], %{{[0-9]+}} : i64
// The summary stays (nothing is summarized); the declarations at the end.
// P: } inv {
// P: sea.func private @rw.loop.1.fp.lo(i32, i32, i64) -> i64 attributes {sea.summary.generated = {head = "1", program = "rw", role = "fp.lo"}}
// P-NEXT: sea.func private @rw.loop.1.fp.len(i32, i32, i64) -> i64 attributes {sea.summary.generated = {head = "1", program = "rw", role = "fp.len"}}
// The asserts are named, around the update's location (LOC, at the
// store in rw.mlir).

// PMAN: "asserts": [
// PMAN-NEXT: {
// PMAN-NEXT: "at": "{{.*}}rw.mlir:[[#STORE:]]:11",
// PMAN-NEXT: "at_name": "sea.loop.distinct",
// PMAN-NEXT: "role": "distinct"
// PMAN: "at": "{{.*}}rw.mlir:[[#STORE]]:11",
// PMAN-NEXT: "at_name": "sea.loop.within",
// PMAN-NEXT: "role": "within"
// PMAN: "functions": [
// PMAN: "name": "rw.loop.1.fp.lo",
// PMAN: "role": "fp.lo"
// PMAN: "name": "rw.loop.1.fp.len",
// PMAN: "role": "fp.len"
// PMAN: "rules": [
// PMAN-NEXT: {
// PMAN-NEXT: "rests_on": [
// PMAN-NEXT: {
// PMAN-NEXT: "check": "check-inb",
// PMAN-NEXT: "program": "rw"
// PMAN-NEXT: }
// PMAN-NEXT: ],
// PMAN-NEXT: "rule": "footprint",
// PMAN-NEXT: "status": "applied"
// PMAN-NEXT: },
// PMAN-NEXT: {
// PMAN-NEXT: "rests_on": [
// PMAN-NEXT: {
// PMAN-NEXT: "check": "check-inb",
// PMAN-NEXT: "program": "rw"
// PMAN-NEXT: }
// PMAN-NEXT: ],
// PMAN-NEXT: "rule": "distinct",
// PMAN-NEXT: "status": "applied"
// PMAN: "status": "instrumented",
// PMAN-NEXT: "writes": {
// PMAN-NEXT: "base": 2,
// PMAN-NEXT: "memory": 1,
// PMAN-NEXT: "memory_by": "writes",
// PMAN-NEXT: "other_written": [],
// PMAN-NEXT: "updates": [
// PMAN-NEXT: {
// PMAN-NEXT: "at": "{{.*}}rw.mlir:[[#STORE]]:11",
// PMAN-NEXT: "length_sources": [],
// PMAN-NEXT: "offset_sources": [
// PMAN-NEXT: "state"
// PMAN-NEXT: ],
// PMAN-NEXT: "op": "sea.store"
// PMAN-NEXT: },
// PMAN-NEXT: {
// PMAN-NEXT: "at": "{{.*}}rw.mlir:[[#STORE+3]]:11",
// PMAN-NEXT: "length_sources": [
// PMAN-NEXT: "invariant"
// PMAN-NEXT: ],
// PMAN-NEXT: "offset_sources": [
// PMAN-NEXT: "state"
// PMAN-NEXT: ],
// PMAN-NEXT: "op": "sea.memset"
// PMAN: "stripped": false,
// PMAN-NEXT: "version": 2

// Summarized: the rule asserts are the summarized iteration's, with their
// roles; the body's own assert keeps `body`.
// RUN: %{rules}='footprint=1 distinct=1 strip-markers=true manifest=%t/s.json' %t/rw.mlir -o %t/s.mlir
// RUN: FileCheck %s --check-prefix=SUMP < %t/s.mlir
// RUN: FileCheck %s --check-prefix=SMAN < %t/s.json
// SUMP-NOT: sea.loop iter
// SUMP: sea.call @rw.loop.1.fp.lo
// SUMP: sea.mem.const %{{[0-9]+}} shadow
// SUMP-NOT: {{ ctx \[}}
// SMAN: "role": "init"
// SMAN: "role": "distinct"
// SMAN: "role": "within"
// SMAN: "role": "distinct"
// SMAN: "role": "within"
// SMAN: "role": "body"
// SMAN: "role": "step"
// SMAN: "status": "summarized",
// SMAN: "summary": "given",
// SMAN: "stripped": true,
// SMAN-NEXT: "version": 2

// A loop that writes nothing: the rules apply, no assert, no writes.
// RUN: %{rules}='footprint=1 distinct=1 instrument-only=true manifest=%t/n.json' %t/nowrite.mlir -o %t/n.mlir
// RUN: FileCheck %s --check-prefix=NOWRITE < %t/n.mlir
// RUN: FileCheck %s --check-prefix=NOWRITEMAN < %t/n.json
// NOWRITE-NOT: sea.assert
// NOWRITE-NOT: {{sea\.mem\.const .* shadow|sea\.shadow\.}}
// NOWRITE: sea.func private @nowrite.loop.1.fp.lo(i32) -> i64
// NOWRITEMAN: "asserts": [],
// NOWRITEMAN-NOT: "writes"

// Refusals: one error per loop and rule (the loopWrites kinds, the summary
// refusals, summarize.pair-cfg for distinct); the manifest lists each
// loop as refused, a rule not refused itself as skipped; the pass fails.
// RUN: not %{rules}='generate=inv footprint=1 distinct=1 strip-markers=true manifest=%t/r.json' %t/refuse.mlir -o %t/r.mlir 2> %t/r.err
// RUN: FileCheck %s --check-prefix=REF < %t/r.err
// RUN: not grep "@loaded refused" %t/r.err
// RUN: FileCheck %s --check-prefix=REFMAN < %t/r.json
// REF: {footprint}: loop 1 of program @two_memories refused: memory state components 0 and 1 are both written{{.*}}[summarize.write-memories]
// REF-NEXT: {distinct}: loop 1 of program @two_memories refused{{.*}}[summarize.write-memories]
// REF-NEXT: {footprint}: loop 1 of program @addr_memory refused{{.*}}[summarize.write-memory-kind]
// REF-NEXT: {distinct}: loop 1 of program @addr_memory refused{{.*}}[summarize.write-memory-kind]
// REF-NEXT: {footprint}: loop 1 of program @reset refused: an update the rules do not handle (sea.mem.reset_modified){{.*}}[summarize.write-op]
// REF-NEXT: {distinct}: loop 1 of program @reset refused{{.*}}[summarize.write-op]
// REF-NEXT: {footprint}: loop 1 of program @select_ptr refused{{.*}}it starts at a sea.select{{.*}}[summarize.write-base]
// REF-NEXT: {distinct}: loop 1 of program @select_ptr refused{{.*}}[summarize.write-base]
// REF-NEXT: {distinct}: loop 1 of program @two_blocks refused: the updates are in more than one block{{.*}}[summarize.pair-cfg]
// REF-NEXT: [summarize.state-type]
// REF-NEXT: {footprint}: loop 1 of program @ptr_state refused: generate= refused its summary{{.*}}[summarize.state-type]
// REF-NEXT: {distinct}: loop 1 of program @ptr_state refused{{.*}}[summarize.state-type]
// REF: Warning: sea-summarize-loops: loop 1 of program @loaded: writes with an offset or length read from a memory state component of the loop (1 from the written memory, 0 from another one){{.*}}[summarize.write-from-state-memory]
// REFMAN: "loaded": {
// REFMAN: "rule": "footprint",
// REFMAN-NEXT: "status": "applied"
// REFMAN: "rule": "distinct",
// REFMAN-NEXT: "status": "applied"
// REFMAN: "offset_sources": [
// REFMAN-NEXT: "invariant",
// REFMAN-NEXT: "written-memory"
// REFMAN: "two_blocks": {
// REFMAN: "refusal": "summarize.pair-cfg",
// REFMAN-NEXT: "rules": [
// REFMAN-NEXT: {
// REFMAN-NEXT: "refusal": "summarize.pair-cfg",
// REFMAN-NEXT: "rule": "distinct",
// REFMAN-NEXT: "status": "refused"
// REFMAN-NEXT: },
// REFMAN-NEXT: {
// REFMAN-NEXT: "rule": "footprint",
// REFMAN-NEXT: "status": "skipped"
// REFMAN: "status": "refused"
// REFMAN: "two_memories": {
// REFMAN: "refusal": "summarize.write-memories",
// REFMAN: "status": "refused"

// The other kinds: a rule without the two-stage form, a head id that
// names no loop, a loop without a summary and without generate=, a
// function name the module has already.
// RUN: not %{rules}='footprint=1 manifest=%t/x.json' %t/rw.mlir -o /dev/null 2>&1 | FileCheck %s --check-prefix=TWO
// RUN: not %{rules}='distinct=1 instrument-only=true' %t/rw.mlir -o /dev/null 2>&1 | FileCheck %s --check-prefix=TWO
// TWO: [summarize.rules-two-stage]
// RUN: not %{rules}='footprint=7 strip-markers=true manifest=%t/x.json' %t/rw.mlir -o /dev/null 2>&1 | FileCheck %s --check-prefix=NOLOOP
// NOLOOP: head id '7' names no sea.loop of the module{{.*}}[summarize.rule-head]
// RUN: not %{rules}='footprint=1 strip-markers=true manifest=%t/x.json' %t/nosum.mlir -o /dev/null 2>&1 | FileCheck %s --check-prefix=NOSUM
// NOSUM: loop 1 of program @nosum refused: the loop has no summary and generate= is not given{{.*}}[summarize.rule-head]
// RUN: not %{rules}='footprint=1 strip-markers=true manifest=%t/x.json' %t/clash.mlir -o /dev/null 2>&1 | FileCheck %s --check-prefix=CLASH
// CLASH: the module has a symbol @clash.loop.1.fp.len already{{.*}}[summarize.rule-name-clash]

//--- rw.mlir
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @rw {
  %n = sea.nondet "n" [1] : i32
  %l = sea.nondet "l" [2] : i64
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [3] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [4] : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %m0 : i32, !m) ins(%n, %l, %a : i32, i64, !sea.ptr<64>) exits [^done] {
  ^head(%i: i32, %m: !m, %n_: i32, %l_: i64, %a_: !sea.ptr<64>):
    %lt = sea.icmp slt, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 7 : i32
    %p = sea.ptr.index %a_ [%i] strides [8] offset 4 : !sea.ptr<64>, i32
    // LOC: #[[STORE:loc[0-9]+]] = loc("{{.*}}rw.mlir":[[@LINE+3]]:11)
    // LOC-DAG: loc("sea.loop.distinct"(#[[STORE]]))
    // LOC-DAG: loc("sea.loop.within"(#[[STORE]]))
    %m1 = sea.store %m[%p], %v inplace : !m, i32
    %one = sea.const 1 : i8
    %q = sea.ptr.index %a_ [%i] strides [8] offset 0 : !sea.ptr<64>, i32
    %m2 = sea.memset %m1[%q], %one, %l_ inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    %ok = sea.icmp sle, %i, %i1 : i32
    sea.assert %ok
    sea.loop.next %i1, %m2 : i32, !m
  ^out:
    sea.loop.exit 0
  } inv {
  ^bb0(%i: i32, %m: !m, %n_: i32, %l_: i64, %a_: !sea.ptr<64>):
    %t = sea.const 1 : i1
    sea.yield %t
  }
^done:
  sea.halt
}

//--- nowrite.mlir
sea.program @nowrite {
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) exits [^done] {
  ^h(%i: i32):
    sea.loop.exit 0
  } inv {
  ^bb0(%i: i32):
    %t = sea.const 1 : i1
    sea.yield %t
  }
^done:
  sea.halt
}

//--- nosum.mlir
sea.program @nosum {
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) exits [^done] {
  ^h(%i: i32):
    sea.loop.exit 0
  }
^done:
  sea.halt
}

//--- clash.mlir
!m = !sea.mem<!sea.ptr<64>, i8>
sea.func private @clash.loop.1.fp.len(i32) -> i64
sea.program @clash {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [2] : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %m0 : i32, !m) ins(%a : !sea.ptr<64>) exits [^done] {
  ^h(%i: i32, %m: !m, %a_: !sea.ptr<64>):
    %v = sea.const 1 : i8
    %m1 = sea.store %m[%a_], %v inplace : !m, i8
    sea.loop.next %i, %m1 : i32, !m
  } inv {
  ^bb0(%i: i32, %m: !m, %a_: !sea.ptr<64>):
    %t = sea.const 1 : i1
    sea.yield %t
  }
^done:
  sea.halt
}

//--- refuse.mlir
!m = !sea.mem<!sea.ptr<64>, i8>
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
sea.program @addr_memory {
  %a = sea.nondet "a" [1] : i64
  %pa = sea.addr.from_int %a : i64 to !sea.addr<64>
  %m0 = sea.mem.nondet "m" [2] : !sea.mem<!sea.addr<64>, i8>
  sea.loop iter(%m0 : !sea.mem<!sea.addr<64>, i8>) ins(%pa : !sea.addr<64>) exits [^done] {
  ^head(%m: !sea.mem<!sea.addr<64>, i8>, %a_: !sea.addr<64>):
    %v = sea.const 1 : i8
    %m1 = sea.store %m[%a_], %v inplace : !sea.mem<!sea.addr<64>, i8>, i8
    sea.loop.next %m1 : !sea.mem<!sea.addr<64>, i8>
  }
^done:
  sea.halt
}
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
sea.program @select_ptr {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<64>
  %b = sea.ptr.nondet "b" [2] : !sea.ptr<64>
  %c = sea.nondet "c" [3] : i1
  %m0 = sea.mem.nondet "m" [4] : !m
  sea.loop iter(%m0 : !m) ins(%a, %b, %c : !sea.ptr<64>, !sea.ptr<64>, i1) exits [^done] {
  ^head(%m: !m, %a_: !sea.ptr<64>, %b_: !sea.ptr<64>, %c_: i1):
    %p = sea.select %c_, %a_, %b_ : !sea.ptr<64>
    %v = sea.const 1 : i8
    %m1 = sea.store %m[%p], %v inplace : !m, i8
    sea.loop.next %m1 : !m
  }
^done:
  sea.halt
}
sea.program @two_blocks {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<64>
  %c = sea.nondet "c" [2] : i1
  %m0 = sea.mem.nondet "m" [3] : !m
  sea.loop iter(%m0 : !m) ins(%a, %c : !sea.ptr<64>, i1) exits [^done] {
  ^head(%m: !m, %a_: !sea.ptr<64>, %c_: i1):
    %v = sea.const 1 : i8
    %m1 = sea.store %m[%a_], %v inplace : !m, i8
    sea.cond_br %c_, ^write, ^skip(%m1 : !m)
  ^write:
    %m2 = sea.store %m1[%a_], %v inplace : !m, i8
    sea.br ^skip(%m2 : !m)
  ^skip(%mj: !m):
    sea.loop.next %mj : !m
  }
^done:
  sea.halt
}
sea.program @ptr_state {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [2] : !m
  sea.loop iter(%a, %m0 : !sea.ptr<64>, !m) exits [^done] {
  ^head(%p: !sea.ptr<64>, %m: !m):
    %v = sea.const 1 : i8
    %m1 = sea.store %m[%p], %v inplace : !m, i8
    sea.loop.next %p, %m1 : !sea.ptr<64>, !m
  }
^done:
  sea.halt
}
// The offset is loaded from the written memory: footprint and distinct
// take it, with the warning summarize.write-from-state-memory.
sea.program @loaded {
  %a = sea.ptr.nondet "a" [1] : !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [2] : !m
  sea.loop iter(%m0 : !m) ins(%a : !sea.ptr<64>) exits [^done] {
  ^head(%m: !m, %a_: !sea.ptr<64>):
    %c = sea.load %m[%a_] : !m -> i8
    %p = sea.ptr.index %a_ [%c] strides [1] offset 0 : !sea.ptr<64>, i8
    %v = sea.const 1 : i8
    %m1 = sea.store %m[%p], %v inplace : !m, i8
    sea.loop.next %m1 : !m
  }
^done:
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
