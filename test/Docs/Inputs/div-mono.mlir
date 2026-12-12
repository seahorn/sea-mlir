// x <= y implies x / 3 <= y / 3 (unsigned, 16 bits)
sea.lemma @div_mono z3_params ["sat.smt=true", "smt.bv.solver=2"] requires {
^bb0(%x: i16, %y: i16):
  %ok = sea.icmp ule, %x, %y : i16
  sea.yield %ok
} body {
^bb0(%x: i16, %y: i16):
  %c3 = sea.const 3 : i16
  %qx = sea.udiv %x, %c3 : i16
  %fx = sea.mul %qx, %c3 : i16
  %g = sea.icmp ule, %fx, %x : i16
  sea.assert %g loc("floor")
  sea.lemma.end
} ensures {
^bb0(%x: i16, %y: i16):
  %c3 = sea.const 3 : i16
  %qx = sea.udiv %x, %c3 : i16
  %qy = sea.udiv %y, %c3 : i16
  %ok = sea.icmp ule, %qx, %qy : i16
  sea.yield %ok
}

sea.program @main {
  %a = sea.nondet "a" [0] : i16
  %b = sea.nondet "b" [1] : i16
  %c = sea.nondet "c" [2] : i16
  %ab = sea.icmp ule, %a, %b : i16
  %bc = sea.icmp ule, %b, %c : i16
  sea.assume %ab
  sea.assume %bc
  sea.apply @div_mono(%a, %b : i16, i16)
  sea.apply @div_mono(%b, %c : i16, i16)
  %c3 = sea.const 3 : i16
  %qa = sea.udiv %a, %c3 : i16
  %qc = sea.udiv %c, %c3 : i16
  %ok = sea.icmp ule, %qa, %qc : i16
  sea.assert %ok loc("claim")
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
