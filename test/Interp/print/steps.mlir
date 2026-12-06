// RUN: sea-run %s --program=plain --max-steps=7 | FileCheck %s --check-prefix=FITS
// RUN: sea-run %s --program=printed --max-steps=7 | FileCheck %s --check-prefix=FITS
// RUN: sea-run %s --program=printed --max-steps=7 --print=off | FileCheck %s --check-prefix=FITS
// RUN: sea-run %s --program=plain --max-steps=6 | FileCheck %s --check-prefix=CUT
// RUN: sea-run %s --program=printed --max-steps=6 | FileCheck %s --check-prefix=CUT
// RUN: sea-run %s --program=printed --max-steps=6 --print=off | FileCheck %s --check-prefix=CUT
// Print ops change nothing (docs/design/Print.md), the step count
// included: a program with prints reaches --max-steps where its
// print-free twin does, with or without --print=off.
// FITS: status: halted
// FITS: steps: 7
// CUT: status: step-limit

sea.program @plain {
  %a = sea.const 1 : i8 loc("a")
  %b = sea.const 2 : i8 loc("b")
  %c = sea.add %a, %b : i8 loc("c")
  %e = sea.const 3 : i8
  %ok = sea.icmp eq, %c, %e : i8
  sea.assert %ok
  sea.halt
}

sea.program @printed {
  sea.print.scope "s"
  %a = sea.const 1 : i8 loc("a")
  sea.print "a" = "a" : i8
  %b = sea.const 2 : i8 loc("b")
  sea.print "b" = "b" : i8
  %c = sea.add %a, %b : i8 loc("c")
  sea.print "c" = "c" : i8
  %e = sea.const 3 : i8
  %ok = sea.icmp eq, %c, %e : i8
  sea.print.end "s"
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
