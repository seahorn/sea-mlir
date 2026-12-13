// RUN: sea-vc --lower --summarize-loops --program=count %s | FileCheck %s --check-prefix=PROVE
// RUN: bash -c 'sea-vc --lower --unroll=2 --unroll-check-cuts --program=count %s > %t.unr 2>&1; test $? -eq 9'
// RUN: FileCheck %s --check-prefix=UNROLL < %t.unr
// RUN: bash -c 'sea-vc --lower --summarize-loops --program=bad_init %s > %t.init 2>&1; test $? -eq 10'
// RUN: FileCheck %s --check-prefix=INIT < %t.init
// RUN: bash -c 'sea-vc --lower --summarize-loops --program=bad_init --format=jsonl %s > %t.init.jsonl 2>/dev/null; test $? -eq 10'
// RUN: bash -c 'sea-vc --lower --summarize-loops --program=bad_init %s > %t.init.txt 2>/dev/null; test $? -eq 10'
// RUN: %python %sea_src_root/utils/jsonl-check.py --text %t.init.txt --jsonl %t.init.jsonl --require summary-cex
// RUN: not sea-vc --lower --summarize-loops --seam --program=count %s 2>&1 | FileCheck %s --check-prefix=SEAM
// RUN: bash -c 'sea-vc --lower --summarize-loops --program=bad_step %s > %t.step 2>&1; test $? -eq 10'
// RUN: FileCheck %s --check-prefix=STEP < %t.step
// RUN: bash -c 'sea-vc --lower --summarize-loops --program=bad_post %s > %t.post 2>&1; test $? -eq 10'
// RUN: FileCheck %s --check-prefix=POST < %t.post
// RUN: sea-vc --lower --summarize-loops --program=body_ok %s | FileCheck %s --check-prefix=PROVE
// RUN: bash -c 'sea-vc --lower --summarize-loops --program=body_bad %s > %t.body 2>&1; test $? -eq 10'
// RUN: FileCheck %s --check-prefix=BODY < %t.body
// RUN: sea-vc --lower --summarize-loops --program=mem %s | FileCheck %s --check-prefix=PROVE
// RUN: sea-vc --lower --unroll=1 --program=count %s 2>&1 | FileCheck %s --check-prefix=IGNORED
// RUN: not sea-vc --summarize-loops --program=count %s 2>&1 | FileCheck %s --check-prefix=FLAGS
// RUN: not sea-vc --lower --summarize-loops --replay-original --program=count %s 2>&1 | FileCheck %s --check-prefix=FLAGS2
// RUN: not sea-vc --lower --summarize-loops --check-inb --program=count %s 2>&1 | FileCheck %s --check-prefix=FLAGS3
// RUN: not sea-vc --lower --summarize-loops --split-asserts --program=count %s 2>&1 | FileCheck %s --check-prefix=FLAGS4
// RUN: not sea-vc --lower --summarize-loops --reach --program=count %s 2>&1 | FileCheck %s --check-prefix=FLAGS5

// Loop summaries in the VC (docs/design/PureLoops.md, "Formal semantics
// and summaries"). @count counts to a nondet n: no unroll bound covers
// it (a cut stays reachable, exit 9), and the invariant i <= n with the
// post v == n proves the assert after the loop. A summary obligation that
// does not hold is a sat of the summarized program, replayed on it and
// named by its assert (sea.summary.init / .step / .exit), reported as
// summary-cex: unconfirmed with result unknown and exit status 10: it
// reads fresh values at [*] or fails an obligation, so it is no run of
// the original. A body assert stays in the summarized iteration (Body
// safety). Without --summarize-loops the summary is ignored.
// PROVE: summarize: loops=1 refused=0
// PROVE: result: unsat
// UNROLL: unroll-bound-reached: head=1
// INIT: name=sea.summary.init
// INIT: summary-cex: unconfirmed loops=1
// INIT: result: unknown
// STEP: name=sea.summary.step
// STEP: summary-cex: unconfirmed loops=1
// POST: name=sea.summary.exit
// POST: summary-cex: unconfirmed loops=1
// BODY: nondet: site={{[0-9]+}} ctx=[*] callee=sea.summary.state
// BODY: replay: assert-failed
// BODY-NOT: name=sea.summary
// BODY: summary-cex: unconfirmed loops=1
// IGNORED: assume.unroll-bound: cuts=1
// IGNORED-NOT: summarize:
// The refused combinations, each by its kind.
// FLAGS: --summarize-loops needs --lower {{.*}}[vc.summarize-loops-config]
// FLAGS2: --summarize-loops is not with --replay-original {{.*}}[vc.summarize-loops-job]
// FLAGS3: --summarize-loops is not with --check-inb {{.*}}[vc.summarize-loops-job]
// FLAGS4: --summarize-loops is not with --split-asserts {{.*}}[vc.summarize-loops-job]
// FLAGS5: --summarize-loops is not with --reach {{.*}}[vc.summarize-loops-job]
// SEAM: [summarize.seam]

sea.program @count {
  %n = sea.nondet "n" [1] : i32
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) ins(%n : i32) exits [^done] {
  ^head(%i: i32, %n_: i32):  // sea.block_ids ["1"]
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %c1 = sea.const 1 : i32
    %i1 = sea.add %i, %c1 : i32
    sea.loop.next %i1 : i32
  ^out:
    sea.loop.exit 0 (%i : i32)
  } inv {
  ^bb0(%i: i32, %n_: i32):
    %ok = sea.icmp ule, %i, %n_ : i32
    sea.yield %ok
  } post 0 {
  ^bb0(%n_: i32, %i0: i32, %v: i32):
    %ok = sea.icmp eq, %v, %n_ : i32
    sea.yield %ok
  }
^done(%r: i32):
  %e = sea.icmp eq, %r, %n : i32
  sea.assert %e
  sea.halt
}

// Init: i0 = 1 is above n = 0.
sea.program @bad_init {
  %n = sea.nondet "n" [1] : i32
  %c1 = sea.const 1 : i32
  sea.loop iter(%c1 : i32) ins(%n : i32) exits [^done] {
  ^head(%i: i32, %n_: i32):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %one = sea.const 1 : i32
    %i1 = sea.add %i, %one : i32
    sea.loop.next %i1 : i32
  ^out:
    sea.loop.exit 0 (%i : i32)
  } inv {
  ^bb0(%i: i32, %n_: i32):
    %ok = sea.icmp ule, %i, %n_ : i32
    sea.yield %ok
  }
^done(%r: i32):
  sea.halt
}

// Step: i += 2 leaves i <= n at i = n - 1.
sea.program @bad_step {
  %n = sea.nondet "n" [1] : i32
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) ins(%n : i32) exits [^done] {
  ^head(%i: i32, %n_: i32):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %two = sea.const 2 : i32
    %i1 = sea.add %i, %two : i32
    sea.loop.next %i1 : i32
  ^out:
    sea.loop.exit 0 (%i : i32)
  } inv {
  ^bb0(%i: i32, %n_: i32):
    %ok = sea.icmp ule, %i, %n_ : i32
    sea.yield %ok
  }
^done(%r: i32):
  sea.halt
}

// Exit: v < n is not implied (v = n at the exit).
sea.program @bad_post {
  %n = sea.nondet "n" [1] : i32
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) ins(%n : i32) exits [^done] {
  ^head(%i: i32, %n_: i32):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %one = sea.const 1 : i32
    %i1 = sea.add %i, %one : i32
    sea.loop.next %i1 : i32
  ^out:
    sea.loop.exit 0 (%i : i32)
  } inv {
  ^bb0(%i: i32, %n_: i32):
    %ok = sea.icmp ule, %i, %n_ : i32
    sea.yield %ok
  } post 0 {
  ^bb0(%n_: i32, %i0: i32, %v: i32):
    %ok = sea.icmp ult, %v, %n_ : i32
    sea.yield %ok
  }
^done(%r: i32):
  sea.halt
}

// Body safety: an assert in the body, implied by the invariant and the
// guard (i + 1 <= n), and one that is not (i != 5).
sea.program @body_ok {
  %n = sea.nondet "n" [1] : i32
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) ins(%n : i32) exits [^done] {
  ^head(%i: i32, %n_: i32):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %one = sea.const 1 : i32
    %i1 = sea.add %i, %one : i32
    %ok = sea.icmp ule, %i1, %n_ : i32
    sea.assert %ok
    sea.loop.next %i1 : i32
  ^out:
    sea.loop.exit 0 (%i : i32)
  } inv {
  ^bb0(%i: i32, %n_: i32):
    %ok = sea.icmp ule, %i, %n_ : i32
    sea.yield %ok
  }
^done(%r: i32):
  sea.halt
}

sea.program @body_bad {
  %n = sea.nondet "n" [1] : i32
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0 : i32) ins(%n : i32) exits [^done] {
  ^head(%i: i32, %n_: i32):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %five = sea.const 5 : i32
    %ok = sea.icmp ne, %i, %five : i32
    sea.assert %ok
    %one = sea.const 1 : i32
    %i1 = sea.add %i, %one : i32
    sea.loop.next %i1 : i32
  ^out:
    sea.loop.exit 0 (%i : i32)
  } inv {
  ^bb0(%i: i32, %n_: i32):
    %ok = sea.icmp ule, %i, %n_ : i32
    sea.yield %ok
  }
^done(%r: i32):
  sea.halt
}

// A memory state (integer cells): havocked whole by the summary; the
// counter's invariant proves the exit value.
!m = !sea.mem<!sea.addr<64>, i8>
sea.program @mem {
  %m0 = sea.mem.nondet "m" [1] : !m
  %n = sea.nondet "n" [2] : i32
  %c0 = sea.const 0 : i32
  sea.loop iter(%c0, %m0 : i32, !m) ins(%n : i32) exits [^done] {
  ^head(%i: i32, %m: !m, %n_: i32):
    %lt = sea.icmp ult, %i, %n_ : i32
    sea.cond_br %lt, ^body, ^out
  ^body:
    %i64 = sea.zext %i : i32 to i64
    %p = sea.addr.from_int %i64 : i64 to !sea.addr<64>
    %b = sea.trunc %i : i32 to i8
    %m1 = sea.store %m[%p], %b inplace : !m, i8
    %one = sea.const 1 : i32
    %i1 = sea.add %i, %one : i32
    sea.loop.next %i1, %m1 : i32, !m
  ^out:
    sea.loop.exit 0 (%i, %m : i32, !m)
  } inv {
  ^bb0(%i: i32, %m: !m, %n_: i32):
    %ok = sea.icmp ule, %i, %n_ : i32
    sea.yield %ok
  } post 0 {
  ^bb0(%n_: i32, %i0: i32, %m0_: !m, %v: i32, %vm: !m):
    %ok = sea.icmp eq, %v, %n_ : i32
    sea.yield %ok
  }
^done(%r: i32, %mr: !m):
  %e = sea.icmp eq, %r, %n : i32
  sea.assert %e
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
