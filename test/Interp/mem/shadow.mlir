// RUN: sea-run %s --program=outside --input=1=10 | FileCheck %s --check-prefix=OUT
// RUN: sea-run %s --program=keys | FileCheck %s --check-prefix=KEYS
// RUN: sea-run %s --program=wrap 2>&1 | FileCheck %s --check-prefix=WRAP
// RUN: sea-run %s --program=loop | FileCheck %s --check-prefix=LOOP
// RUN: sea-run %s --program=print --input=1=0 | FileCheck %s --check-prefix=PRINT
// RUN: sea-vc %s --program=print --lower --seam | FileCheck %s --check-prefix=PRINT
// RUN: sea-run %s --program=weakprint --input=1=0 | FileCheck %s --check-prefix=PRINT
// RUN: sea-vc %s --program=weakprint --lower --seam | FileCheck %s --check-prefix=PRINT
// A shadow access (a memory started at `sea.mem.const ... shadow`) is no
// program access (docs/design/ShadowMemories.md): no bounds, null or
// liveness check. Keys are (object, offset), as for any abstract memory;
// accesses with a cell outside their object are counted.

!m = !sea.mem<!sea.ptr<64>, i8>
!m8 = !sea.mem<!sea.ptr<8>, i8>

// A load at offset 10 of an 8-byte object reads 0 (nothing wrote it): the
// claim x != 10 fails there, as sea-vc finds; one access outside.
// OUT: status: assert-failed
// OUT: interp.shadow-outside: 1
sea.program @outside {
  %c8 = sea.const 8 : i64
  %c10 = sea.const 10 : i64
  %c16 = sea.const 16 : i64
  %z = sea.const 0 : i8
  %p = sea.alloca %c8 align 1 [0] : i64 -> !sea.ptr<64>
  %S0 = sea.mem.const %z shadow : !m
  %x = sea.nondet "x" [1] : i64
  %r = sea.icmp ult, %x, %c16 : i64
  sea.assume %r
  %q = sea.ptr.add %p, %x : !sea.ptr<64>, i64
  %t = sea.load %S0[%q] : !m -> i8
  %tz = sea.icmp eq, %t, %z : i8
  %ne = sea.icmp ne, %x, %c10 : i64
  %ok = sea.and %tz, %ne : i1
  sea.assert %ok
  sea.halt
}

// Null, a freed object and a past-the-end offset are keys: each holds what
// was stored there, and distinct keys are distinct cells.
// KEYS: status: halted
// KEYS: interp.shadow-outside: 6
sea.program @keys {
  %c4 = sea.const 4 : i64
  %c9 = sea.const 9 : i64
  %one = sea.const 1 : i8
  %two = sea.const 2 : i8
  %three = sea.const 3 : i8
  %z = sea.const 0 : i8
  %n = sea.ptr.null : !sea.ptr<64>
  %p = sea.malloc %c4 align 1 [0] : i64 -> !sea.ptr<64>
  %p9 = sea.ptr.add %p, %c9 : !sea.ptr<64>, i64
  %S0 = sea.mem.const %z shadow : !m
  %S1 = sea.store %S0[%n], %one inplace : !m, i8
  %S2 = sea.store %S1[%p9], %two inplace : !m, i8
  sea.free %p : !sea.ptr<64>
  %S3 = sea.store %S2[%p], %three inplace : !m, i8
  %a = sea.load %S3[%n] : !m -> i8
  %b = sea.load %S3[%p9] : !m -> i8
  %c = sea.load %S3[%p] : !m -> i8
  %ea = sea.icmp eq, %a, %one : i8
  %eb = sea.icmp eq, %b, %two : i8
  %ec = sea.icmp eq, %c, %three : i8
  %ab = sea.and %ea, %eb : i1
  %ok = sea.and %ab, %ec : i1
  sea.assert %ok
  sea.halt
}

// A cell past offset 2^w - 1 of its object: offsets do not wrap, the cell
// (p, 256) is its own (the VC's pair keys hold it in their spare bit). The
// two bytes written at offset 255 read back whole, and (p, 0) is untouched.
// WRAP: status: halted
sea.program @wrap {
  %c4 = sea.const 4 : i8
  %c255 = sea.const 255 : i8
  %z = sea.const 0 : i8
  %v = sea.const 772 : i16
  %p = sea.alloca %c4 align 1 [0] : i8 -> !sea.ptr<8>
  %q = sea.ptr.add %p, %c255 : !sea.ptr<8>, i8
  %S0 = sea.mem.const %z shadow : !m8
  %S1 = sea.store %S0[%q], %v inplace : !m8, i16
  %t = sea.load %S1[%q] : !m8 -> i16
  %u = sea.load %S1[%p] : !m8 -> i8
  %e1 = sea.icmp eq, %t, %v : i16
  %e2 = sea.icmp eq, %u, %z : i8
  %ok = sea.and %e1, %e2 : i1
  sea.assert %ok
  sea.halt
}

// The count is per executed access: one store outside its object, run
// three times.
// LOOP: status: halted
// LOOP: interp.shadow-outside: 3
sea.program @loop {
  %c4 = sea.const 4 : i64
  %c8 = sea.const 8 : i64
  %c0 = sea.const 0 : i64
  %c1 = sea.const 1 : i64
  %c3 = sea.const 3 : i64
  %z = sea.const 0 : i8
  %v = sea.const 1 : i8
  %p = sea.alloca %c4 align 1 [0] : i64 -> !sea.ptr<64>
  %q = sea.ptr.add %p, %c8 : !sea.ptr<64>, i64
  %S0 = sea.mem.const %z shadow : !m
  sea.br ^h(%c0, %S0 : i64, !m)
^h(%i: i64, %S: !m):
  %S1 = sea.store %S[%q], %v inplace : !m, i8
  %i1 = sea.add %i, %c1 : i64
  %d = sea.icmp ult, %i1, %c3 : i64
  sea.cond_br %d, ^h(%i1, %S1 : i64, !m), ^e
^e:
  sea.halt
}

// A print of a shadow memory reads its (object, offset) cells (sea-run), or
// the pair-keyed cells of the lowered program (sea-vc's replay).
// PRINT: print: tags[0] = 5
// PRINT: print: tags[1] = 0
sea.program @print {
  %c8 = sea.const 8 : i64
  %z = sea.const 0 : i8
  %five = sea.const 5 : i8
  %p = sea.alloca %c8 align 1 [0] : i64 -> !sea.ptr<64>
  %x = sea.nondet "x" [1] : i64
  %r = sea.icmp ult, %x, %c8 : i64
  sea.assume %r
  %q = sea.ptr.add %p, %x : !sea.ptr<64>, i64
  %S0 = sea.mem.const %z shadow : !m
  %S1 = sea.store %S0[%q], %five inplace : !m, i8
  sea.print.mem "tags" %S1[%p] : !m -> i8 {count = 2}
  %t = sea.load %S1[%p] : !m -> i8
  %ok = sea.icmp eq, %t, %z : i8
  sea.assert %ok
  sea.halt
}

// A weak print (names) of a shadow memory with pair keys in the lowered
// program: the named address's object gives the key.
sea.program @weakprint {
  %c8 = sea.const 8 : i64
  %z = sea.const 0 : i8
  %five = sea.const 5 : i8
  %p = sea.alloca %c8 align 1 [0] : i64 -> !sea.ptr<64> loc("p")
  %x = sea.nondet "x" [1] : i64
  %r = sea.icmp ult, %x, %c8 : i64
  sea.assume %r
  %q = sea.ptr.add %p, %x : !sea.ptr<64>, i64
  %S0 = sea.mem.const %z shadow : !m loc("tags")
  %S1 = sea.store %S0[%q], %five inplace : !m, i8 loc("tags")
  sea.print.mem "tags" = "tags"["p"] : i8 {count = 2}
  %t = sea.load %S1[%p] : !m -> i8
  %ok = sea.icmp eq, %t, %z : i8
  sea.assert %ok
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
