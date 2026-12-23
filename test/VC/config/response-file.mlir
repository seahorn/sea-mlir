// Response files (@file) are read once, before the options: from a pipe too.
// RUN: rm -f %t.fifo && mkfifo %t.fifo
// RUN: bash -c '(echo --lower --program=p > %t.fifo) & sea-vc %s @%t.fifo' | FileCheck %s
// CHECK: result: unsat

// A --config in one is read like that of the command line, in its place.
// RUN: echo "--config=seam --timeout=3" > %t.rsp
// RUN: sea-vc %s @%t.rsp | FileCheck %s --check-prefix=CONFIG
// CONFIG: vc.config: {{.*}}seam.cfg
// CONFIG: seam.premises:
// CONFIG: result: unsat

// Read by a job for its parts and cut query as well.
// RUN: rm -f %t.fifo && mkfifo %t.fifo
// RUN: bash -c '(echo --lower --split-asserts > %t.fifo) & sea-vc %s @%t.fifo' | FileCheck %s

// One that includes itself is cl's error.
// RUN: echo "@%t.loop" > %t.loop
// RUN: not sea-vc %s @%t.loop 2>&1 | FileCheck %s --check-prefix=LOOP
// LOOP: recursive expansion of: '{{.*}}.loop'

sea.program @p {
  %x = sea.nondet "nondet_u8" [0] : i8
  %c1 = sea.const 1 : i8
  %y = sea.or %x, %c1 : i8
  %c0 = sea.const 0 : i8
  %ok = sea.icmp ne, %y, %c0 : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
