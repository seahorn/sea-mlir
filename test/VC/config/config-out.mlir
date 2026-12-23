// --config-out: the record of a run, which --config reads.
// RUN: rm -rf %t && mkdir -p %t
// RUN: cd %t && sea-vc %s --config=seam-wide --solver=z3 --print-lowered=low.mlir --config-out=rec > out.txt
// RUN: FileCheck %s --match-full-lines < %t/rec
// CHECK:      # The options of a sea-vc run, for --config (docs/agents/sea-vc/config.md).
// CHECK:      # replay: sea-vc --config=./rec {{.*}}/config-out.mlir
// CHECK-NEXT: # the replay leaves out the options that write files (`not replayed` below), and may end otherwise without them: to have them, add them to the replay command, with new names
// CHECK-NEXT: # command line: sea-vc {{.*}}/config-out.mlir --config=seam-wide --solver=z3 --print-lowered=low.mlir --config-out=rec
// CHECK-NEXT: # version: sea-mlir {{.*}}
// CHECK-NEXT: # version: z3 {{.*}}
// CHECK:      # input: {{.*}}/config-out.mlir sha256={{[0-9a-f]+}}
// CHECK-NEXT: # from --config=seam-wide ({{.*}})
// CHECK-NEXT: --lower
// CHECK-NEXT: --seam
// CHECK-NEXT: --seam-wide
// CHECK-NEXT: # from the command line
// CHECK-NEXT: --solver=z3
// CHECK-NEXT: # not replayed (writes files): --print-lowered=low.mlir
// CHECK-NEXT: # chosen: vc.simplify: on
// CHECK-NEXT: # chosen: vc.fold-top-eqs-status: on
// CHECK-NEXT: # chosen: vc.ptr-mode: opaque
// CHECK-NEXT: # chosen: vc.ackermann: on
// CHECK-NEXT: # chosen: seam.premises: assumed {{.*}}
// CHECK-NOT:  {{.}}
// The replay does not write the files of the run.
// RUN: rm %t/low.mlir
// RUN: cd %t && sea-vc --config=./rec %s > out2.txt
// RUN: not ls %t/low.mlir

// The same output again: a counterexample, jsonl, a query, a job with parts,
// which do not write the record, reach, a run that stops at a budget.
// RUN: %python %S/Inputs/replay.py %sea_src_root/utils %sea_bin/sea-vc %t %s --config=seam | FileCheck %s --check-prefix=SAME0
// RUN: %python %S/Inputs/replay.py %sea_src_root/utils %sea_bin/sea-vc %t %s --lower --format=jsonl | FileCheck %s --check-prefix=SAME0
// RUN: %python %S/Inputs/replay.py %sea_src_root/utils %sea_bin/sea-vc %t %s --lower --smt2 | FileCheck %s --check-prefix=SAME0
// RUN: %python %S/Inputs/replay.py %sea_src_root/utils %sea_bin/sea-vc %t %s --lower --reach | FileCheck %s --check-prefix=SAME0
// RUN: %python %S/Inputs/replay.py %sea_src_root/utils %sea_bin/sea-vc %t %s --lower --max-nodes=1 | FileCheck %s --check-prefix=SAME8
// SAME0: replay: same status=0
// SAME8: replay: same status=8
// RUN: %python %S/Inputs/replay.py %sea_src_root/utils %sea_bin/sea-vc %t %s --check-inb --config=seam --ackermannize=off --solver=z3 | FileCheck %s --check-prefix=SAME0
// RUN: FileCheck %s --check-prefix=JOB --match-full-lines < %t/first.cfg
// JOB-NOT: # the replay leaves out{{.*}}
// JOB: --check-inb
// JOB: # chosen: check-inb.solver: z3 (--solver) ro-arrays=uf (default)
// RUN: sea-vc %s --split-asserts --lower --split-asserts-dir=%t/parts --config-out=%t/split.cfg
// RUN: not grep config-out %t/parts/parts.cfg
// RUN: grep -x -e --split-asserts %t/split.cfg

// Of a choice made again by a retry, the last is recorded.
// RUN: sea-vc %S/../seam/inb-ptrmem-static.mlir --lower --seam --seam-out-of-object=fallback --ptr-companion=assume --config-out=%t/retry.cfg
// RUN: FileCheck %s --check-prefix=RETRY --match-full-lines < %t/retry.cfg
// RETRY: # chosen: seam.premises: off (fallback: an access leaves its object; sat under A-PTRINT)
// RETRY-NOT: # chosen: seam.premises: {{.*}}

// The record is there when the run ends in an error: a missing input, rules
// that the options break.
// RUN: not sea-vc %t/none.mlir --lower --config-out=%t/none.cfg
// RUN: FileCheck %s --check-prefix=NONE < %t/none.cfg
// NONE: # input: {{.*}}none.mlir (not hashed: not a regular file)
// NONE: {{^}}--lower{{$}}
// RUN: not sea-vc %s --ack-own --config-out=%t/bad.cfg
// RUN: grep -x -e --ack-own %t/bad.cfg
// Refused for an option that writes a file: the replay is refused too.
// RUN: %python %S/Inputs/replay.py %sea_src_root/utils %sea_bin/sea-vc %t %s --lower --split-asserts --print-lowered=low.mlir | FileCheck %s --check-prefix=SAME1
// SAME1: replay: same status=1

// Side files are hashed.
// RUN: not sea-vc %s --link=%s,%S/none.mlir --reach-corpus=%s,%t/no --config-out=%t/files.cfg
// RUN: FileCheck %s --check-prefix=FILES < %t/files.cfg
// FILES: # --link: {{.*}}config-out.mlir,{{.*}}none.mlir (not hashed: not a regular file)
// FILES: # --reach-corpus: {{.*}}config-out.mlir sha256=
// FILES: # --reach-corpus: {{.*}}/no (not hashed: not a regular file)

// Refused: a file the run reads (which stays as it is), stdout, a directory
// that is not there, a value without a form in a config file.
// RUN: cp %s %t/in.mlir
// RUN: not sea-vc %t/in.mlir --lower --config-out=%t/in.mlir 2>&1 | FileCheck %s --check-prefix=READS
// RUN: diff %s %t/in.mlir
// READS: Error: --config-out={{.*}}: the run reads this file; give another name [vc.config-out]
// Also a record read by --config, or by a config file (@file, --config=file),
// and a response file.
// RUN: cp %t/rec %t/rec.copy
// RUN: not sea-vc %s --config=%t/rec --config-out=%t/rec 2>&1 | FileCheck %s --check-prefix=READS
// RUN: echo "@rec" > %t/include.cfg
// RUN: not sea-vc %s --config=%t/include.cfg --config-out=%t/rec 2>&1 | FileCheck %s --check-prefix=READS
// RUN: echo "--config=./rec" > %t/nested.cfg
// RUN: not sea-vc %s --config=%t/nested.cfg --config-out=%t/rec 2>&1 | FileCheck %s --check-prefix=READS
// RUN: echo "--lower" > %t/lower.rsp
// RUN: not sea-vc %s @%t/lower.rsp --config-out=%t/lower.rsp 2>&1 | FileCheck %s --check-prefix=READS
// RUN: diff %t/rec %t/rec.copy
// A record is replaced, another file is not.
// RUN: sea-vc %s --lower --config-out=%t/rec
// RUN: not diff %t/rec %t/rec.copy
// An empty file, as mktemp makes it, is taken.
// RUN: touch %t/empty.cfg
// RUN: sea-vc %s --lower --config-out=%t/empty.cfg
// RUN: grep -x -e --lower %t/empty.cfg
// RUN: echo "--lower" > %t/user.cfg
// RUN: not sea-vc %s --lower --config-out=%t/user.cfg 2>&1 | FileCheck %s --check-prefix=THERE
// THERE: Error: --config-out={{.*}}user.cfg: the file is there and is not a record of --config-out; give another name [vc.config-out]
// RUN: grep -x -e --lower %t/user.cfg
// The file of another option.
// RUN: cd %t && not sea-vc %s --lower --print-lowered=same --config-out=./same 2>&1 | FileCheck %s --check-prefix=WRITES
// WRITES: Error: --config-out=./same: --print-lowered writes this file; give another name [vc.config-out]
// RUN: cd %t && not sea-vc %s --lower --log-file=%t/same --config-out=same 2>&1 | FileCheck %s --check-prefix=WRITESLOG
// WRITESLOG: Error: --config-out=same: --log-file writes this file; give another name [vc.config-out]
// RUN: not sea-vc %s --lower --config-out=- 2>&1 | FileCheck %s --check-prefix=STDOUT
// STDOUT: --config-out needs the name of a file
// RUN: not sea-vc %s --lower --config-out=%t/no/rec.cfg 2>&1 | FileCheck %s --check-prefix=NODIR
// NODIR: Error: --config-out: cannot write {{.*}}[vc.config-out]
// RUN: not sea-vc %s '--z3-tactic=<CFGDIR>' --config-out=%t/value.cfg 2>&1 | FileCheck %s --check-prefix=VALUE
// VALUE: Error: --config-out: --z3-tactic=<CFGDIR>: {{.*}}[vc.config-value]
// RUN: not ls %t/value.cfg

!m = !sea.mem<!sea.ptr<64>, i8>
sea.program @p {
  %m0 = sea.mem.nondet "m" [0] : !m
  %c16 = sea.const 16 : i64
  %a = sea.malloc %c16 align 8 [1] : i64 -> !sea.ptr<64>
  %n = sea.nondet "n" [2] : i64
  %lt = sea.icmp ult, %n, %c16 : i64
  sea.assume %lt
  %p = sea.ptr.add %a, %n : !sea.ptr<64>, i64
  %v = sea.const 7 : i8
  %w = sea.load %m0[%p] : !m -> i8
  %ok = sea.icmp eq, %w, %v : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
