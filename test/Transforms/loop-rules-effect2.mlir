// The loop write rule effect over two loops, effect=<h1>+<h2>
// (docs/design/LoopWriteRules.md, section 4.2, "Several loops", Theorem
// E-k): the obligations of each loop, the box.set after the second loop,
// the manifest, and the refusals. Use 3 of section 1.2, reduced: two
// loops write the halves of 8-byte cells.
// RUN: rm -rf %t && split-file --leading-lines %s %t
// DEFINE: %{rules} = sea-opt --mlir-print-debuginfo --sea-stamp-block-ids --sea-summarize-loops

// The summarized form: rank 0 asserted before each loop, tile.lo_1(0)
// before L1, tile.lo_1(trips_1) before L2; in each body within, value,
// the exact rank step without wrap, adjacency (in L1 only), the trip
// count at the exit; after L2 its trip count is L1's, and L2's exit
// memory is one box.set over L1's initial memory.
// RUN: %{rules}='effect=1+5 strip-markers=true manifest=%t/s.json' %t/ok.mlir -o %t/s.mlir
// RUN: sea-opt %t/s.mlir | FileCheck %s --check-prefix=S
// RUN: FileCheck %s --check-prefix=SMAN < %t/s.json
// S-LABEL: sea.program @hv
// S: %[[N:.*]] = sea.and
// S: %[[A:.*]] = sea.alloca
// S: %[[M0:.*]] = sea.mem.nondet "m"
// S: %[[Z:.*]] = sea.const 0 : i32
// S: %[[RK0:.*]] = sea.call @hv.loop.1.rank(%[[Z]], %[[N]])
// S: sea.icmp eq, %[[RK0]]
// S-NEXT: sea.assert
// S: %[[LO0:.*]] = sea.call @hv.loop.1.tile.lo(%{{.*}}, %[[N]])
// first loop's iteration
// S: %[[R:.*]] = sea.call @hv.loop.1.rank(
// S: %[[LO:.*]] = sea.call @hv.loop.1.tile.lo(%[[R]],
// S: %[[LEN:.*]] = sea.call @hv.loop.1.tile.len(%[[R]],
// S: sea.memset
// S: sea.assert
// S: sea.box.all (%{{.*}}) = (0) to (%[[LEN]])
// S: sea.call @hv.loop.1.effect.value(
// S: %[[RK1:.*]] = sea.call @hv.loop.1.rank(
// S: %[[RP:.*]] = sea.add %[[R]], %{{.*}} : i64
// S: sea.icmp eq, %[[RK1]], %[[RP]]
// S: sea.icmp ugt, %[[RP]], %[[R]]
// S: %[[LO2:.*]] = sea.call @hv.loop.5.tile.lo(%[[R]],
// S: %[[LEN2:.*]] = sea.call @hv.loop.5.tile.len(%[[R]],
// S: %[[LON:.*]] = sea.call @hv.loop.1.tile.lo(%[[RP]],
// S: %[[E1:.*]] = sea.add %[[LO]], %[[LEN]]
// S: %[[E2:.*]] = sea.add %[[LO2]], %[[LEN2]]
// S: sea.icmp eq, %[[LO2]], %[[E1]]
// S: sea.icmp uge, %[[E1]], %[[LO]]
// S: sea.icmp eq, %[[LON]], %[[E2]]
// S: sea.icmp uge, %[[E2]], %[[LO2]]
// S: sea.unreachable
// S: %[[T1:.*]] = sea.call @hv.loop.1.trips.0(%[[N]])
// S: sea.icmp eq, %[[R]], %[[T1]]
// between the loops
// S: sea.call @hv.loop.5.rank(%[[Z]], %[[N]])
// S: %[[T:.*]] = sea.call @hv.loop.1.trips.0(%[[N]])
// S: %[[END:.*]] = sea.call @hv.loop.1.tile.lo(%[[T]], %[[N]])
// second loop's iteration: no adjacency
// S: sea.call @hv.loop.5.rank(
// S: sea.box.all
// S: sea.call @hv.loop.1.effect.value(
// S-NOT: sea.call @hv.loop.1.tile.lo(
// S: sea.unreachable
// S: sea.call @hv.loop.5.trips.0(%[[N]])
// S: %[[CNT:.*]] = sea.sub %[[END]], %[[LO0]] : i64
// S: %[[P0:.*]] = sea.ptr.add %[[A]], %[[LO0]]
// S: sea.box.set %[[M0]][%[[P0]]] (%{{.*}}) = 0 to %[[CNT]]
// S: sea.call @hv.loop.1.effect.value(
// S: } inplace
// after the second loop: its trip count is the first's
// S: %[[T2:.*]] = sea.call @hv.loop.5.trips.0(%[[N]])
// S: sea.icmp eq, %[[T2]], %[[T]]
// S-NEXT: sea.assert
// S: sea.func private @hv.loop.1.effect.value(i64, i32) -> i8
// S: sea.func private @hv.loop.1.rank(i32, i32) -> i64
// S: sea.func private @hv.loop.1.trips.0(i32) -> i64 attributes {sea.summary.generated = {exit = 0 : i64, head = "1", program = "hv", role = "trips"}}
// S: sea.func private @hv.loop.5.tile.lo(i64, i32) -> i64
// S: sea.func private @hv.loop.5.rank(i32, i32) -> i64
// SMAN: "role": "within"
// SMAN: "role": "value"
// SMAN: "role": "rank.step"
// SMAN: "role": "adjacent"
// SMAN: "role": "trips"
// SMAN: "role": "rank.init"
// SMAN: "head": "1",
// SMAN: "heads": [
// SMAN-NEXT: "1",
// SMAN-NEXT: "5"
// SMAN-NEXT: ],
// SMAN-NEXT: "rests_on": [
// SMAN-NEXT: {
// SMAN-NEXT: "check": "check-inb",
// SMAN-NEXT: "program": "hv"
// SMAN: "rule": "effect",
// SMAN-NEXT: "status": "applied"
// SMAN: "role": "rank.step"
// SMAN-NOT: "adjacent"
// SMAN: "role": "rank.init"
// SMAN-NEXT: },
// SMAN-NEXT: {
// SMAN: "at_name": "sea.loop.trips",
// SMAN-NEXT: "role": "trips"
// SMAN: "effect_value": 0,
// SMAN: "head": "5",
// SMAN: "rule": "effect",

// instrument-only: the same obligations, the loops stay, no box.set and
// no tile.lo_1 of the range.
// RUN: %{rules}='effect=1+5 instrument-only=true manifest=%t/p.json' %t/ok.mlir -o %t/p.mlir
// RUN: sea-opt %t/p.mlir | FileCheck %s --check-prefix=P
// P: sea.call @hv.loop.1.rank(
// P-NOT: sea.call
// P: sea.loop iter
// P: sea.loop.exit
// P: sea.call @hv.loop.5.rank(
// P-NEXT: sea.const 0
// P-NEXT: sea.icmp
// P-NEXT: sea.assert
// P-NEXT: sea.call @hv.loop.1.trips.0(
// P-NEXT: sea.loop iter
// P-NOT: sea.box.set
// P: sea.call @hv.loop.5.trips.0(
// P-NEXT: sea.icmp eq
// P-NEXT: sea.assert

// A loop whose rank is declared by another rule (the same-loop pair)
// shares it.
// RUN: %{rules}='pair=1 effect=1+5 strip-markers=true manifest=%t/r.json' %t/ok.mlir -o %t/r.mlir
// RUN: sea-opt %t/r.mlir | FileCheck %s --check-prefix=RANK
// RANK-COUNT-1: sea.func private @hv.loop.1.rank(
// RANK-NOT: sea.func private @hv.loop.1.rank(

// Refusals (errors).
// RUN: not %{rules}='effect=1+5 strip-markers=true manifest=%t/x.json' %t/refuse.mlir -o %t/x.mlir 2> %t/x.err
// RUN: FileCheck %s --check-prefix=REF < %t/x.err
// REF-DAG: loops 1+5 of program @chain refused: the second loop's initial written memory is not the first loop's exit memory {{.*}}[summarize.effect-loops-chain]
// REF-DAG: loops 1+5 of program @base refused: the loops' bases are not one SSA value {{.*}}[summarize.effect-loops-base]
// REF-DAG: loops 1+5 of program @inputs refused: the loops' integer and float inputs are not the same values in the same order {{.*}}[summarize.effect-loops-inputs]
// REF-DAG: loops 1+5 of program @operands refused: an input or an initial state value (other than the written memory) of the second loop is defined after the first loop {{.*}}[summarize.pair-operands]
// REF-DAG: loops 1+5 of program @exitw refused: a sea.loop.exit passes a written version of the memory, not the head's argument: the exiting iteration writes {{.*}}[summarize.effect-exit-writes]
// REF-DAG: loops 1+5 of program @havoc2 refused: an update other than a sea.store of an integer or a sea.memset (sea.memhavoc){{.*}}[summarize.effect-write-op]
// RUN: FileCheck %s --check-prefix=REFMAN < %t/x.json
// REFMAN: "chain": {
// REFMAN: "heads": [
// REFMAN: "refusal": "summarize.effect-loops-chain",
// REFMAN-NEXT: "rule": "effect",
// REFMAN-NEXT: "status": "refused"

// The second loop writes its tiles with an i32 store: the effect applies.
// RUN: %{rules}='effect=1+5 strip-markers=true manifest=%t/st.json' %t/store2.mlir -o /dev/null
// RUN: FileCheck %s --check-prefix=STORE2 < %t/st.json
// STORE2: "rule": "effect",
// STORE2-NEXT: "status": "applied"

// More than two loops, a loop in two effects (or also in a one-loop
// effect), one head twice, heads that name no two loops, no summary, and
// a name taken.
// RUN: not %{rules}='effect=1+5+9 strip-markers=true manifest=%t/y.json' %t/ok.mlir -o %t/y.mlir 2>&1 | FileCheck %s --check-prefix=COUNT
// COUNT: '1+5+9' names more than two loops {{.*}}[summarize.effect-loops-count]
// RUN: not %{rules}='effect=1,1+5 strip-markers=true manifest=%t/y.json' %t/ok.mlir -o %t/y.mlir 2>&1 | FileCheck %s --check-prefix=TWICE
// TWICE: loops 1+5 of program @hv refused: loop 1 is in another effect {{.*}}[summarize.rule-head]
// RUN: not %{rules}='effect=1+5,5+1 strip-markers=true manifest=%t/y.json' %t/ok.mlir -o %t/y.mlir 2>&1 | FileCheck %s --check-prefix=TWICE
// RUN: not %{rules}='effect=1+1 strip-markers=true manifest=%t/y.json' %t/ok.mlir -o %t/y.mlir 2>&1 | FileCheck %s --check-prefix=SAME
// SAME: '1+1' is not <h1>+<h2> with two different head ids [summarize.rule-head]
// RUN: not %{rules}='effect=1+7 strip-markers=true manifest=%t/y.json' %t/ok.mlir -o %t/y.mlir 2>&1 | FileCheck %s --check-prefix=NOLOOP
// NOLOOP: head ids '1+7' name no two sea.loop of one program {{.*}}[summarize.rule-head]
// RUN: not %{rules}='effect=1+5 strip-markers=true manifest=%t/y.json' %t/nosum.mlir -o %t/y.mlir 2>&1 | FileCheck %s --check-prefix=NOSUM
// NOSUM: loop 5 has no summary and generate= is not given {{.*}}[summarize.rule-head]
// RUN: cat %t/ok.mlir %t/clash.mlir > %t/okc.mlir
// RUN: not %{rules}='effect=1+5 strip-markers=true manifest=%t/y.json' %t/okc.mlir -o %t/y.mlir 2>&1 | FileCheck %s --check-prefix=CLASH
// CLASH: the module has a symbol @hv.loop.5.rank already {{.*}}[summarize.rule-name-clash]

//--- ok.mlir
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @hv {
  %nn = sea.nondet "n" [1] : i32
  %seven = sea.const 7 : i32
  %n = sea.and %nn, %seven : i32
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %m0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^mid] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [8] offset 0 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  } inv {
  ^bb0(%si: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^mid(%mm: !m):
  sea.loop iter(%c0, %mm : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^done] {
  ^head(%j: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %j, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%j] strides [8] offset 4 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %j1 = sea.add %j, %c1 : i32
    sea.loop.next %j1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  } inv {
  ^bb0(%sj: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %sj, %sn : i32
    sea.yield %ok
  }
^done(%rm: !m):
  %k = sea.nondet "k" [4] : i64
  %lim = sea.const 64 : i64
  %kin = sea.icmp ult, %k, %lim : i64
  sea.assume %kin
  %n64 = sea.zext %n : i32 to i64
  %c8 = sea.const 8 : i64
  %end = sea.mul %n64, %c8 : i64
  %pk = sea.ptr.add %a, %k : !sea.ptr<64>, i64
  %vk = sea.load %rm[%pk] : !m -> i8
  %old = sea.load %m0[%pk] : !m -> i8
  %one = sea.const 1 : i8
  %w1 = sea.icmp eq, %vk, %one : i8
  %w0 = sea.icmp eq, %vk, %old : i8
  %below = sea.icmp ult, %k, %end : i64
  %ok = sea.select %below, %w1, %w0 : i1
  sea.assert %ok
  sea.halt
}

//--- refuse.mlir
!m = !sea.mem<!sea.ptr<64>, i8>
// a load of the first loop's exit memory between the loops: effect-loops-chain
sea.program @chain {
  %nn = sea.nondet "n" [1] : i32
  %seven = sea.const 7 : i32
  %n = sea.and %nn, %seven : i32
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %m0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^mid] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [8] offset 0 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  } inv {
  ^bb0(%si: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^mid(%mm: !m):
  %peek = sea.load %mm[%a] : !m -> i8
  sea.loop iter(%c0, %mm : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^done] {
  ^head(%j: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %j, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%j] strides [8] offset 4 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %j1 = sea.add %j, %c1 : i32
    sea.loop.next %j1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  } inv {
  ^bb0(%sj: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %sj, %sn : i32
    sea.yield %ok
  }
^done(%rm: !m):
  sea.halt
}

// the second loop's base is a + 65536: effect-loops-base
sea.program @base {
  %nn = sea.nondet "n" [1] : i32
  %seven = sea.const 7 : i32
  %n = sea.and %nn, %seven : i32
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %far = sea.const 65536 : i64
  %af = sea.ptr.add %a, %far : !sea.ptr<64>, i64
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %m0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^mid] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [8] offset 0 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  } inv {
  ^bb0(%si: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^mid(%mm: !m):
  sea.loop iter(%c0, %mm : i32, !m) ins(%n, %af : i32, !sea.ptr<64>) exits [^done] {
  ^head(%j: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %j, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%j] strides [8] offset 4 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %j1 = sea.add %j, %c1 : i32
    sea.loop.next %j1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  } inv {
  ^bb0(%sj: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %sj, %sn : i32
    sea.yield %ok
  }
^done(%rm: !m):
  sea.halt
}

// the second loop's input is another SSA value (equal to n): effect-loops-inputs
sea.program @inputs {
  %nn = sea.nondet "n" [1] : i32
  %seven = sea.const 7 : i32
  %n = sea.and %nn, %seven : i32
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %c0 = sea.const 0 : i32
  %n2 = sea.or %n, %c0 : i32
  sea.loop iter(%c0, %m0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^mid] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [8] offset 0 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  } inv {
  ^bb0(%si: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^mid(%mm: !m):
  sea.loop iter(%c0, %mm : i32, !m) ins(%n2, %a : i32, !sea.ptr<64>) exits [^done] {
  ^head(%j: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %j, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%j] strides [8] offset 4 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %j1 = sea.add %j, %c1 : i32
    sea.loop.next %j1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  } inv {
  ^bb0(%sj: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %sj, %sn : i32
    sea.yield %ok
  }
^done(%rm: !m):
  sea.halt
}

// the second loop's counter starts at the first loop's exit value: pair-operands
sea.program @operands {
  %nn = sea.nondet "n" [1] : i32
  %seven = sea.const 7 : i32
  %n = sea.and %nn, %seven : i32
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %m0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^mid] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [8] offset 0 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%i, %m : i32, !m)
  } inv {
  ^bb0(%si: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^mid(%ie: i32, %mm: !m):
  sea.loop iter(%ie, %mm : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^done] {
  ^head(%j: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %j, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%j] strides [8] offset 4 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %j1 = sea.add %j, %c1 : i32
    sea.loop.next %j1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  } inv {
  ^bb0(%sj: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %sj, %sn : i32
    sea.yield %ok
  }
^done(%rm: !m):
  sea.halt
}

// the second loop's exiting iteration writes (in its head): effect-exit-writes
sea.program @exitw {
  %nn = sea.nondet "n" [1] : i32
  %seven = sea.const 7 : i32
  %n = sea.and %nn, %seven : i32
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %m0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^mid] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [8] offset 0 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  } inv {
  ^bb0(%si: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^mid(%mm: !m):
  sea.loop iter(%c0, %mm : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^done] {
  ^head(%j: i32, %m0h: !m, %n_: i32, %a_: !sea.ptr<64>):
    %vh = sea.const 1 : i8
    %lenh = sea.const 4 : i64
    %ph = sea.ptr.index %a_ [%j] strides [8] offset 4 : !sea.ptr<64>, i32
    %m = sea.memset %m0h[%ph], %vh, %lenh inplace : !m
    %lt = sea.icmp ult, %j, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %c1 = sea.const 1 : i32
    %j1 = sea.add %j, %c1 : i32
    sea.loop.next %j1, %m : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  } inv {
  ^bb0(%sj: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %sj, %sn : i32
    sea.yield %ok
  }
^done(%rm: !m):
  sea.halt
}

sea.program @havoc2 {
  %nn = sea.nondet "n" [1] : i32
  %seven = sea.const 7 : i32
  %n = sea.and %nn, %seven : i32
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %m0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^mid] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [8] offset 0 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  } inv {
  ^bb0(%si: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^mid(%mm: !m):
  sea.loop iter(%c0, %mm : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^done] {
  ^head(%j: i32, %m0h: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %j, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %ph = sea.ptr.index %a_ [%j] strides [8] offset 4 : !sea.ptr<64>, i32
    %lenh = sea.const 4 : i64
    %m1 = sea.memhavoc %m0h[%ph], %lenh [4] inplace : !m
    %c1 = sea.const 1 : i32
    %j1 = sea.add %j, %c1 : i32
    sea.loop.next %j1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m0h : !m)
  } inv {
  ^bb0(%sj: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %sj, %sn : i32
    sea.yield %ok
  }
^done(%rm: !m):
  sea.halt
}

//--- nosum.mlir
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @hv {
  %nn = sea.nondet "n" [1] : i32
  %seven = sea.const 7 : i32
  %n = sea.and %nn, %seven : i32
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %m0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^mid] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [8] offset 0 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  } inv {
  ^bb0(%si: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^mid(%mm: !m):
  sea.loop iter(%c0, %mm : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^done] {
  ^head(%j: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %j, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%j] strides [8] offset 4 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %j1 = sea.add %j, %c1 : i32
    sea.loop.next %j1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  }
^done(%rm: !m):
  sea.halt
}

//--- store2.mlir
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @store2 {
  %nn = sea.nondet "n" [1] : i32
  %seven = sea.const 7 : i32
  %n = sea.and %nn, %seven : i32
  %sz = sea.const 64 : i64
  %a = sea.alloca %sz align 1 [2] : i64 -> !sea.ptr<64>
  %m0 = sea.mem.nondet "m" [3] : !m
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %m0 : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^mid] {
  ^head(%i: i32, %m: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %v = sea.const 1 : i8
    %len = sea.const 4 : i64
    %p = sea.ptr.index %a_ [%i] strides [8] offset 0 : !sea.ptr<64>, i32
    %m1 = sea.memset %m[%p], %v, %len inplace : !m
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m : !m)
  } inv {
  ^bb0(%si: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %si, %sn : i32
    sea.yield %ok
  }
^mid(%mm: !m):
  sea.loop iter(%c0, %mm : i32, !m) ins(%n, %a : i32, !sea.ptr<64>) exits [^done] {
  ^head(%j: i32, %m0h: !m, %n_: i32, %a_: !sea.ptr<64>):
    %lt = sea.icmp ult, %j, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %ph = sea.ptr.index %a_ [%j] strides [8] offset 4 : !sea.ptr<64>, i32
    %w = sea.const 16843009 : i32
    %m1 = sea.store %m0h[%ph], %w inplace : !m, i32
    %c1 = sea.const 1 : i32
    %j1 = sea.add %j, %c1 : i32
    sea.loop.next %j1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%m0h : !m)
  } inv {
  ^bb0(%sj: i32, %sm: !m, %sn: i32, %sb: !sea.ptr<64>):
    %ok = sea.icmp ule, %sj, %sn : i32
    sea.yield %ok
  }
^done(%rm: !m):
  sea.halt
}

//--- clash.mlir
sea.func private @hv.loop.5.rank(i32, i32) -> i64

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
