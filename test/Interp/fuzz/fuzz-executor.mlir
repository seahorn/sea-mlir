// fuzzWith (include/sea/Interp/FuzzExecutor.h; docs/design/FuzzGuidance.md,
// sections 6 and 8) with the test executors of unittests/FuzzExecutor.
//
// An honest executor (the interpreter behind the public interface only):
// fuzzWith replays its trials and its report is sea-run's on the same seed,
// but for the fuzz.executor line and the ledger (fuzz.assumptions: the
// replays only), and the times.
// RUN: rm -rf %t && mkdir -p %t
// RUN: sea-run %s --program=main --fuzz=300 --seed=1 --fuzz-gates --keep-going > %t/run.txt
// RUN: sea-fuzz-executor-test %s --program=main --fuzz=300 --seed=1 --keep-going > %t/with.txt
// RUN: FileCheck %s --check-prefix=WITH < %t/with.txt
// RUN: grep '^fuzz\.' %t/run.txt | grep -v '^fuzz\.assumptions' | sed -E 's/(time|execs\/s|steps\/s)=[0-9.]+//g' > %t/run.cmp
// RUN: grep -v '^fuzz\.executor\|^fuzz\.assumptions' %t/with.txt | sed -E 's/(time|execs\/s|steps\/s)=[0-9.]+//g' > %t/with.cmp
// RUN: diff %t/run.cmp %t/with.cmp
// The same with the mcmc chain and every keep reason.
// RUN: sea-run %s --program=main --fuzz=300 --seed=3 --fuzz-strategy=mcmc --fuzz-mcmc-share=0.5 --fuzz-keep=all --fuzz-gates --keep-going > %t/run2.txt
// RUN: sea-fuzz-executor-test %s --program=main --fuzz=300 --seed=3 --fuzz-strategy=mcmc --fuzz-mcmc-share=0.5 --fuzz-keep=all --keep-going > %t/with2.txt
// RUN: grep '^fuzz\.' %t/run2.txt | grep -v '^fuzz\.assumptions' | sed -E 's/(time|execs\/s|steps\/s)=[0-9.]+//g' > %t/run2.cmp
// RUN: grep -v '^fuzz\.executor\|^fuzz\.assumptions' %t/with2.txt | sed -E 's/(time|execs\/s|steps\/s)=[0-9.]+//g' > %t/with2.cmp
// RUN: diff %t/run2.cmp %t/with2.cmp
// WITH: fuzz.failure: {{[0-9]+}} trial={{[0-9]+}}
// WITH: fuzz.trials: 300
// WITH-NEXT: fuzz.executor: name=test replays={{[1-9][0-9]*}} ledger=replays executor-counts=steps,status,paths,gate-counts,blocked,frontier-mean,cmp-counts,blocked-before-assert-false,failure-counts,mcmc
// WITH: fuzz.status: halted={{[1-9][0-9]*}} assert-failed={{[1-9][0-9]*}}
//
// Wrong executors: each stops the run with fuzz.executor-mismatch and the
// first difference.
// RUN: not sea-fuzz-executor-test %s --program=main --seed=1 --executor=lie-status 2>&1 | FileCheck %s --check-prefix=STATUS
// STATUS: error: fuzz.executor-mismatch: trial {{[0-9]+}} of executor test: end: the executor's is halted sea.assert at {{.*}}, the interpreter's assert-failed sea.assert at
// RUN: not sea-fuzz-executor-test %s --program=main --seed=1 --executor=skip-compare 2>&1 | FileCheck %s --check-prefix=CMP
// CMP: error: fuzz.executor-mismatch: trial 1 of executor test: trace: comparison 0 bucket {{.*}} evaluations for the interpreter, 0 for the executor
// RUN: not sea-fuzz-executor-test %s --program=gates --seed=1 --executor=skip-assume 2>&1 | FileCheck %s --check-prefix=SKIPA
// SKIPA: error: fuzz.executor-mismatch: trial {{[0-9]+}} of executor test: trace: assume passed
// RUN: not sea-fuzz-executor-test %s --program=gates --seed=1 --executor=lie-gate 2>&1 | FileCheck %s --check-prefix=GATE
// GATE: error: fuzz.executor-mismatch: trial 1 of executor test: end: the executor's is assume-blocked sea.assume at {{.*}} gate=0 steps={{[0-9]+}}, the interpreter's assume-blocked sea.assume at {{.*}} gate=1 steps=
// RUN: not sea-fuzz-executor-test %s --program=main --seed=1 --executor=extra-read 2>&1 | FileCheck %s --check-prefix=EXTRA
// EXTRA: error: fuzz.executor-mismatch: trial 1 of executor test: inputs: the executor read site 1, which the interpreter did not read
// RUN: not sea-fuzz-executor-test %s --program=main --seed=1 --executor=wrong-key 2>&1 | FileCheck %s --check-prefix=KEY
// KEY: error: fuzz.executor-mismatch: trial 1 of executor test: inputs: the interpreter read site 0 (i8), which the executor did not read
// RUN: not sea-fuzz-executor-test %s --program=main --seed=1 --executor=miscount-steps 2>&1 | FileCheck %s --check-prefix=STEPS
// STEPS: error: fuzz.executor-mismatch: trial 1 of executor test: end: the executor's is {{.*}} steps=[[N:[0-9]+]], the interpreter's {{.*}} steps=
// RUN: not sea-fuzz-executor-test %s --program=main --seed=1 --executor=no-at 2>&1 | FileCheck %s --check-prefix=NOAT
// NOAT: error: fuzz.trace-invalid: at: an error end without the op it stopped at
//
// A seed value that does not fit its site: the error is the lookup's, not
// the executor's message (no-at ends every trial with message "no-at").
// RUN: printf '0=300\n' > %t/wide.txt
// RUN: not sea-fuzz-executor-test %s --program=main --executor=no-at --corpus=%t/wide.txt 2>&1 | FileCheck %s --check-prefix=WIDE
// WIDE: error: {{.*}}wide.txt: corpus value '300' for site 0 is not an i8 value
//
// A failing trial with no first hit (the assert is in the entry block,
// comparisons are off): replayed as the first failing trial at its op,
// next to the first trial, and no other.
// RUN: sea-fuzz-executor-test %s --program=hide --fuzz=2000 --seed=1 --fuzz-cmp=false --keep-going | FileCheck %s --check-prefix=HIDE
// HIDE: fuzz.failure: {{[0-9]+}} trial={{[0-9]+}}
// HIDE: fuzz.executor: name=test replays=2 ledger=replays
//
// A wrong value: the input that reproduces the reference run is written to
// --fuzz-out, and sea-run replays it.
// RUN: not sea-fuzz-executor-test %s --program=main --seed=1 --executor=lie-value --fuzz-out=%t/out 2>&1 | FileCheck %s --check-prefix=VALUE
// VALUE: error: fuzz.executor-mismatch: trial 1 of executor test: trace: edge 1 (first-hit order) is {{[0-9]+}} for the executor, {{[0-9]+}} for the interpreter; {{.*}}; input: {{.*}}mismatch-1.txt
// RUN: sea-run %s --program=main --input-file=%t/out/mismatch-1.txt | FileCheck %s --check-prefix=REPRO
// REPRO: status:
//
// Refusals, before any trial: the executor's prepare(), and what only the
// interpreter path serves.
// RUN: not sea-fuzz-executor-test %s --program=mem --executor=refuse-memory 2>&1 | FileCheck %s --check-prefix=REFUSE
// REFUSE: error: fuzz.executor-refused: executor test: memory site 1: this executor reads no memory
// RUN: not sea-fuzz-executor-test %s --program=main --defer-memory-errors 2>&1 | FileCheck %s --check-prefix=DEFER
// DEFER: error: fuzz.executor-refused: deferred memory errors are interpreter-only
// RUN: not sea-fuzz-executor-test %S/Inputs/fuzz-executor-seaimp.mlir 2>&1 | FileCheck %s --check-prefix=IMP
// IMP: error: fuzz.executor-refused: the module has seaimp ops (seaimp.var)
// RUN: not sea-fuzz-executor-test %s --program=main --reach-targets 2>&1 | FileCheck %s --check-prefix=REACH
// REACH: error: fuzz.executor-refused: reach targets are interpreter-only
//
// The strategy ceiling (docs/design/FuzzGuidance.md, section 10): a null
// executor on the library's internal entry point without replays
// (fuzz_detail::fuzzUnreplayed), nothing replayed; a measurement.
// RUN: sea-fuzz-executor-test %s --program=main --ceiling=200 | FileCheck %s --check-prefix=CEIL
// CEIL: ceiling: @main trials=200 null-trials/s={{[0-9]+}} interpreter-trials/s={{[0-9]+}} interpreter-steps={{[0-9]+}}

// x's low bit picks one of two blocks of the same length; x == 6 reaches a
// failing assert in a block of its own (a first hit, so replayed).
sea.program @main {
  %x = sea.nondet "x" [0] : i8
  %c1 = sea.const 1 : i8
  %c0 = sea.const 0 : i8
  %c6 = sea.const 6 : i8
  %b = sea.and %x, %c1 : i8
  %even = sea.icmp eq, %b, %c0 : i8
  sea.cond_br %even, ^e, ^o
^e:
  sea.br ^j
^o:
  sea.br ^j
^j:
  %six = sea.icmp eq, %x, %c6 : i8
  sea.cond_br %six, ^bad, ^ok
^bad:
  %f = sea.const 0 : i1
  sea.assert %f
  sea.halt
^ok:
  sea.halt
}

// Two assumes (gates 0 and 1) that x can pass or be blocked by.
sea.program @gates {
  %x = sea.nondet "x" [0] : i8
  %c100 = sea.const 100 : i8
  %c3 = sea.const 3 : i8
  %lt = sea.icmp ult, %x, %c100 : i8
  sea.assume %lt
  %gt = sea.icmp ugt, %x, %c3 : i8
  sea.assume %gt
  sea.halt
}

// A failing assert in the entry block: no trial with x == 6 has a first
// hit when comparisons are off.
sea.program @hide {
  %x = sea.nondet "x" [0] : i8
  %c6 = sea.const 6 : i8
  %ne = sea.icmp ne, %x, %c6 : i8
  sea.assert %ne
  sea.halt
}

// A memory site (site 1).
sea.program @mem {
  %x = sea.nondet "x" [0] : i8
  %m = sea.mem.nondet "heap" [1] : !sea.mem<!sea.addr<64>, i8>
  %c16 = sea.const 16 : i64
  %a16 = sea.addr.from_int %c16 : i64 to !sea.addr<64>
  %v = sea.load %m[%a16] : !sea.mem<!sea.addr<64>, i8> -> i8
  %lt = sea.icmp ult, %v, %x : i8
  sea.assume %lt
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
