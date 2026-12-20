// Procedures in sea-vc and sea-run (docs/design/Procedures.md): both inline
// every call right after parsing (one function: the copies' sites are
// numbered alike), so a sea-vc counterexample runs in sea-run.
// RUN: sea-vc %s --lower --program=safe | FileCheck %s --check-prefix=UNSAT
// RUN: sea-vc %s --lower --program=bug > %t.cex
// RUN: FileCheck %s --check-prefix=SAT < %t.cex
// RUN: sea-vc %s --lower --program=bug --replay-original | FileCheck %s --check-prefix=ORIG
// RUN: sea-run %s --program=bug --input-file=%t.cex > %t.run
// RUN: cat %t.cex %t.run | FileCheck %s --check-prefix=AGREE
// A procedure with a loop: unrolled as a loop of the program.
// RUN: sea-vc %s --lower --unroll=4 --program=looped | FileCheck %s --check-prefix=UNSAT
// RUN: sea-run %s --program=looped --fuzz=200 | FileCheck %s --check-prefix=FUZZ

// UNSAT: result: unsat
// The failing assert is in the procedure: assert-at names its position
// (line 60), inlined at the second call (line 82), whose copy's nondet
// has the fresh site 3 (the program's sites are 0 and 1, the first copy's
// is 2).
// SAT: nondet: site=3 callee=nd_int width=32 value=42
// SAT: replay: assert-failed
// SAT: replay: assert-at: {{.*}}seaimp-procs.mlir:60:9 inlined-at={{.*}}seaimp-procs.mlir:82:8
// SAT: mismatches=0
// SAT: result: sat
// --replay-original runs the inlined program (the copy is taken after the
// inlining).
// ORIG: replay.original: status=assert-failed {{.*}}match=yes
// sea-run, given the counterexample's nondet: lines (the copies' sites),
// fails at the same assert.
// AGREE: replay: assert-at: [[AT:.*]]
// AGREE: result: sat
// AGREE: program: @bug
// AGREE: status: assert-failed
// AGREE: assert-at: [[AT]]
// FUZZ: fuzz.status: {{.*}}assert-failed=0

// x clamped to hi from above; asserts that the result is at most hi and,
// when the bound is small, that it is below 100.
seaimp.proc @clamp(%x: i32, %hi: i32) -> i32 {
  %r = seaimp.var "r" [0] : !seaimp.var<i32>
  seaimp.set %r, %x : !seaimp.var<i32>
  %gt = sea.icmp sgt, %x, %hi : i32
  sea.cond_br %gt, ^big, ^done
^big:
  seaimp.set %r, %hi : !seaimp.var<i32>
  sea.br ^done
^done:
  %v = seaimp.get %r : !seaimp.var<i32>
  %le = sea.icmp sle, %v, %hi : i32
  sea.assert %le
  seaimp.return %v : i32
}

// a nondet value below x (blocks when x is the minimum), which must not
// be 42
seaimp.proc @below(%x: i32) -> i32 {
  %n = sea.nondet "nd_int" [0] : i32
  %lt = sea.icmp slt, %n, %x : i32
  sea.assume %lt
  %c = sea.const 42 : i32
  %ok = sea.icmp ne, %n, %c : i32
  sea.assert %ok
  seaimp.return %n : i32
}

sea.program @safe {
  %a = sea.nondet "nd_int" [0] : i32
  %b = sea.nondet "nd_int" [1] : i32
  %r = seaimp.call @clamp(%a, %b) : (i32, i32) -> i32
  %le = sea.icmp sle, %r, %b : i32
  sea.assert %le
  sea.halt
}

// Fails in @below at its second call only: at the first, x <= 10, so its
// value is below 42.
sea.program @bug {
  %a = sea.nondet "nd_int" [0] : i32
  %c10 = sea.const 10 : i32
  %r = seaimp.call @clamp(%a, %c10) : (i32, i32) -> i32
  %n = seaimp.call @below(%r) : (i32) -> i32
  %b = sea.nondet "nd_int" [1] : i32
  %q = seaimp.call @below(%b) : (i32) -> i32
  sea.halt
}

// A procedure with a CFG loop: sum of 1..n for n <= 3 is at most 6.
seaimp.proc @sum(%n: i8) -> i8 {
  %z = sea.const 0 : i8
  sea.br ^head(%z, %z : i8, i8)
^head(%i: i8, %s: i8):
  %lt = sea.icmp ult, %i, %n : i8
  sea.cond_br %lt, ^body, ^done
^body:
  %one = sea.const 1 : i8
  %j = sea.add %i, %one : i8
  %t = sea.add %s, %j : i8
  sea.br ^head(%j, %t : i8, i8)
^done:
  seaimp.return %s : i8
}

sea.program @looped {
  %n = sea.nondet "nd_char" [0] : i8
  %three = sea.const 3 : i8
  %le = sea.icmp ule, %n, %three : i8
  sea.assume %le
  %s = seaimp.call @sum(%n) : (i8) -> i8
  %six = sea.const 6 : i8
  %ok = sea.icmp ule, %s, %six : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
