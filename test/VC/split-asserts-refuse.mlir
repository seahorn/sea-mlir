// RUN: not sea-vc %s --split-asserts 2>&1 | FileCheck %s --check-prefix=NOLOWER
// RUN: not sea-vc %s --lower --split-asserts --check-inb 2>&1 | FileCheck %s --check-prefix=INB
// RUN: not sea-vc %s --lower --split-asserts --reach 2>&1 | FileCheck %s --check-prefix=REACH
// RUN: not sea-vc %s --lower --split-asserts --replay-original 2>&1 | FileCheck %s --check-prefix=REPLAY
// RUN: not sea-vc %s --lower --split-asserts --check-inb-dir=%t.d 2>&1 | FileCheck %s --check-prefix=INBDIR
// RUN: not sea-vc %s --lower --split-asserts --check-inb-keep 2>&1 | FileCheck %s --check-prefix=INBKEEP
// RUN: not sea-vc %s --lower --split-asserts --check-inb-static=false 2>&1 | FileCheck %s --check-prefix=INBSTATIC
// RUN: not sea-vc %s --lower --split-asserts --check-inb-max-time=5 2>&1 | FileCheck %s --check-prefix=INBTIME
// RUN: not sea-vc %s --recover-asserts 2>&1 | FileCheck %s --check-prefix=RNOLOWER
// RUN: not sea-vc %s --lower --recover-asserts --check-align 2>&1 | FileCheck %s --check-prefix=RJOB
// RUN: not sea-vc %s --lower --split-asserts --terms 2>&1 | FileCheck %s --check-prefix=TERMS --implicit-check-not=split-asserts. --implicit-check-not=result:
// RUN: not sea-vc %s --lower --seam --split-asserts --vcgen-only --split-candidates 2>&1 | FileCheck %s --check-prefix=CAND --implicit-check-not=split-asserts.
// RUN: not sea-vc %s --lower --seam --split-asserts --split-candidates 2>&1 | FileCheck %s --check-prefix=CAND --implicit-check-not=split-asserts. --implicit-check-not=result:

// The combinations --split-asserts and --recover-asserts refuse, by name.
// NOLOWER: --split-asserts needs --lower {{.*}}[vc.split-asserts-config]
// INB: --split-asserts is not with --check-inb{{.*}}[vc.split-asserts-job]
// REACH: --split-asserts is not with --reach{{.*}}[vc.split-asserts-job]
// REPLAY: --split-asserts is not with --replay-original{{.*}}[vc.split-asserts-job]
// The --check-inb job's own options are not read by the split: refused.
// INBDIR: --split-asserts is not with --check-inb-dir{{.*}}[vc.split-asserts-job]
// INBKEEP: --split-asserts is not with --check-inb-keep{{.*}}[vc.split-asserts-job]
// INBSTATIC: --split-asserts is not with --check-inb-static{{.*}}[vc.split-asserts-job]
// INBTIME: --split-asserts is not with --check-inb-max-time{{.*}}[vc.split-asserts-job]
// A part would print its query or its candidates and give no answer.
// TERMS: --split-asserts: not with --terms
// CAND: --split-asserts: not with --split-candidates
// RNOLOWER: --recover-asserts needs --lower
// RJOB: --recover-asserts is not with --check-inb, --check-align, --check-ptr-index or --check-shadow-start{{.*}}[vc.recover-asserts-job]
sea.program @main {
  %x = sea.nondet "x" [0] : i1
  sea.cond_br %x, ^ok, ^err
^ok:
  sea.halt
^err:
  %f = sea.const 0 : i1
  sea.assert %f
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
