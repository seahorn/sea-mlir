// The options of a job (--check-inb, --split-asserts) that its parts get.
// Inputs/job-options.cfg gives an option of each group of sea-vc's options
// (tools/sea-vc/*Options.h); parts.cfg holds those that are passed on, in the
// order given, and no other. partArguments (tools/sea-vc/CheckInbJob.h) drops
// the job's own options, --program, --link*, --format, --vcgen-only, what a
// part has behind it (--lower and the options that act in the lowering or the
// unrolling only) and the log and dump files. --ptr-mode is dropped and given
// again as the mode the job resolved.
// --mem-limit sets RLIMIT_AS, which ASan does not survive.
// UNSUPPORTED: asan
// RUN: rm -rf %t.inb %t.split
// RUN: sea-vc %s --check-inb --config=%S/Inputs/job-options.cfg --ackermannize=off --check-inb-dir=%t.inb
// RUN: grep -v '^#' %t.inb/parts.cfg > %t.inb.txt
// RUN: FileCheck %s --check-prefixes=PARTS,INB --match-full-lines --implicit-check-not=-- < %t.inb.txt
// RUN: sea-vc %s --split-asserts --config=%S/Inputs/job-options.cfg --split-asserts-dir=%t.split
// RUN: grep -v '^#' %t.split/parts.cfg > %t.split.txt
// RUN: FileCheck %s --check-prefixes=PARTS,SPLIT --match-full-lines --implicit-check-not=-- < %t.split.txt

// PARTS: --seam
// PARTS-NEXT: --brunch-stats
// PARTS-NEXT: --timeout=30
// PARTS-NEXT: --z3-param=smt.random_seed=1
// PARTS-NEXT: --mem-limit=4000
// PARTS-NEXT: --max-nodes=9000000
// PARTS-NEXT: --uf-pairs-warn=7
// PARTS-NEXT: --smt2-dialect=z3
// PARTS-NEXT: --ite-stats
// PARTS-NEXT: --x-diag-kind-prefix=p.
// PARTS-NEXT: --addr0-is-null
// PARTS-NEXT: --sink-assumes
// PARTS-NEXT: --lambda-simplify-every=7
// PARTS-NEXT: --vc-defs=nest
// PARTS-NEXT: --print-limit=7
// PARTS-NEXT: --seam-stride
// PARTS-NEXT: --seam-rule-limit=7
// PARTS-NEXT: --seam-stats
// PARTS-NEXT: --check-align=false
// PARTS-NEXT: --split-auto=false
// PARTS-NEXT: --reach=off
// PARTS-NEXT: --ack-decider-leaves=7
// PARTS-NEXT: --narrow-check-rlimit=7
// INB-NEXT: --ackermannize=off
// INB-NEXT: --solver=z3
// INB-NEXT: --ro-arrays=uf
// INB-NEXT: --ptr-mode=opaque
// SPLIT-NEXT: --ptr-mode=opaque
!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @p {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c16 = sea.const 16 : i64
  %a = sea.malloc %c16 align 8 [1] : i64 -> !sea.ptr<64>
  %n = sea.nondet "n" [2] : i64
  %p = sea.ptr.add %a, %n : !sea.ptr<64>, i64
  %v = sea.const 7 : i8
  %m1 = sea.store %m0[%p], %v inplace : !m, i8
  %w = sea.load %m1[%p] : !m -> i8
  %ok = sea.icmp eq, %w, %v : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
