// RUN: sea-run --program=iter '--input=7=5,7@[1]=9' %s | FileCheck %s --check-prefix=ITER
// RUN: sea-run --program=nested '--input=7=5,7@[1,0]=9' %s | FileCheck %s --check-prefix=NESTED
// RUN: sea-run --program=brk --input=7=0 '--input=7@[1,1]=1' %s | FileCheck %s --check-prefix=BRK
// RUN: sea-run --program=fail --missing=zero %s | FileCheck %s --check-prefix=FAIL
// RUN: sea-run --program=forever --max-steps=1000 %s | FileCheck %s --check-prefix=FOREVER
// RUN: sea-run --program=mem --input=2@0=0 --input=2@1=10 --input=2@2=0 %s | FileCheck %s --check-prefix=MEM
// RUN: sea-run --program=incfg '--input=7=5,7@[1,1]=9' %s | FileCheck %s --check-prefix=INCFG
// RUN: not sea-run --program=stale_input %s 2>&1 | FileCheck %s --check-prefix=STALE
// RUN: sea-run --program=nested '--input=7=5,7@[1,0]=9' %s > %t.txt
// RUN: sea-run --program=nested '--input=7=5,7@[1,0]=9' --format=jsonl %s > %t.jsonl
// RUN: %python %sea_src_root/utils/jsonl-check.py --text %t.txt --jsonl %t.jsonl

// sea.loop in the interpreter (docs/design/PureLoops.md, "Semantics"): a
// site in iteration n of a loop in context c reads the input (site, c·[n]).

// One read per iteration, with its context; 7@[1] wins in iteration 1.
// ITER: nondet: site=7 ctx=[0] {{.*}}value=5
// ITER: nondet: site=7 ctx=[1] {{.*}}value=9
// ITER: nondet: site=7 ctx=[2] {{.*}}value=5
// ITER-NOT: nondet:
// ITER: print: i = 3
// ITER: status: halted
sea.program @iter {
  %z = sea.const 0 : i32
  sea.loop iter(%z : i32) exits [^done] {
  ^h(%i: i32):
    %three = sea.const 3 : i32
    %lt = sea.icmp ult, %i, %three : i32
    sea.cond_br %lt, ^b, ^o
  ^b:
    %v = sea.nondet "v" [7] : i32
    %one = sea.const 1 : i32
    %i1 = sea.add %i, %one : i32
    sea.loop.next %i1 : i32
  ^o:
    sea.loop.exit 0 (%i : i32)
  }
^done(%r: i32):
  sea.print "i" %r : i32
  sea.halt
}

// Nested loops: the inner site's context is [i, j].
// NESTED: nondet: site=7 ctx=[0,0] {{.*}}value=5
// NESTED: nondet: site=7 ctx=[0,1] {{.*}}value=5
// NESTED: nondet: site=7 ctx=[1,0] {{.*}}value=9
// NESTED: nondet: site=7 ctx=[1,1] {{.*}}value=5
// NESTED-NOT: nondet:
// NESTED: status: halted
sea.program @nested {
  %z = sea.const 0 : i32
  sea.loop iter(%z : i32) exits [^done] {
  ^h(%i: i32):
    %two = sea.const 2 : i32
    %lt = sea.icmp ult, %i, %two : i32
    sea.cond_br %lt, ^b, ^o
  ^b:
    %z2 = sea.const 0 : i32
    sea.loop iter(%z2 : i32) exits [^inner_done] {
    ^h2(%j: i32):
      %two2 = sea.const 2 : i32
      %l2 = sea.icmp ult, %j, %two2 : i32
      sea.cond_br %l2, ^b2, ^o2
    ^b2:
      %v = sea.nondet "v" [7] : i32
      %one = sea.const 1 : i32
      %j1 = sea.add %j, %one : i32
      sea.loop.next %j1 : i32
    ^o2:
      sea.loop.exit 0
    }
  ^inner_done:
    %one = sea.const 1 : i32
    %i1 = sea.add %i, %one : i32
    sea.loop.next %i1 : i32
  ^o:
    sea.loop.exit 0
  }
^done:
  sea.halt
}

// Break of the outer loop from the inner one: the read at [1, 1] is 1,
// the inner loop exits to a block of the outer body that exits the outer
// loop with the indices (i, j) = (1, 1).
// BRK: nondet: site=7 ctx=[1,1] {{.*}}value=1
// BRK-NOT: nondet:
// BRK: print: i = 1
// BRK: print: j = 1
// BRK: status: halted
sea.program @brk {
  %z = sea.const 0 : i32
  sea.loop iter(%z : i32) exits [^done] {
  ^h(%i: i32):
    %z2 = sea.const 0 : i32
    sea.loop iter(%z2 : i32) ins(%i : i32) exits [^next, ^out] {
    ^h2(%j: i32, %i_: i32):
      %v = sea.nondet "v" [7] : i32
      %one = sea.const 1 : i32
      %hit = sea.icmp eq, %v, %one : i32
      sea.cond_br %hit, ^x, ^c
    ^x:
      sea.loop.exit 1 (%i_, %j : i32, i32)
    ^c:
      %j1 = sea.add %j, %one : i32
      %two = sea.const 2 : i32
      %more = sea.icmp ult, %j1, %two : i32
      sea.cond_br %more, ^n, ^e
    ^n:
      sea.loop.next %j1 : i32
    ^e:
      sea.loop.exit 0
    }
  ^next:
    %one = sea.const 1 : i32
    %i1 = sea.add %i, %one : i32
    sea.loop.next %i1 : i32
  ^out(%a: i32, %b: i32):
    sea.loop.exit 0 (%a, %b : i32, i32)
  }
^done(%ri: i32, %rj: i32):
  sea.print "i" %ri : i32
  sea.print "j" %rj : i32
  sea.halt
}

// A failing assert in iteration 2 ends the run there.
// FAIL: nondet: site=7 ctx=[2]
// FAIL-NOT: nondet:
// FAIL: status: assert-failed
sea.program @fail {
  %z = sea.const 0 : i32
  sea.loop iter(%z : i32) exits [^done] {
  ^h(%i: i32):
    %v = sea.nondet "v" [7] : i32
    %two = sea.const 2 : i32
    %ne = sea.icmp ne, %i, %two : i32
    sea.assert %ne
    %one = sea.const 1 : i32
    %i1 = sea.add %i, %one : i32
    sea.loop.next %i1 : i32
  }
^done:
  sea.halt
}

// A loop that does not terminate stops at --max-steps: the interpreter's
// cut-off, no assert failure.
// FOREVER-NOT: assert-failed
// FOREVER: status: step-limit
sea.program @forever {
  %z = sea.const 0 : i32
  sea.loop iter(%z : i32) exits [^done] {
  ^h(%i: i32):
    %one = sea.const 1 : i32
    %i1 = sea.add %i, %one : i32
    %z2 = sea.const 0 : i32
    %ok = sea.icmp ne, %i1, %z2 : i32
    sea.assert %ok
    sea.loop.next %i1 : i32
  }
^done:
  sea.halt
}

// Memory state: the loop writes cell i := (i + 1) + c[i] for i < 3 (in
// place), c an input memory; the exit passes the last version out.
// MEM: print: sum = 16
// MEM: status: halted
!m = !sea.mem<!sea.addr<64>, i8>
sea.program @mem {
  %m0 = sea.mem.nondet "m" [1] : !m
  %c = sea.mem.nondet "c" [2] : !m
  %z = sea.const 0 : i64
  sea.loop iter(%z, %m0 : i64, !m) ins(%c : !m) exits [^done] {
  ^h(%i: i64, %m: !m, %c_: !m):
    %three = sea.const 3 : i64
    %lt = sea.icmp ult, %i, %three : i64
    sea.cond_br %lt, ^b, ^o
  ^b:
    %a = sea.addr.from_int %i : i64 to !sea.addr<64>
    %old = sea.load %c_[%a] : !m -> i8
    %one = sea.const 1 : i64
    %i1 = sea.add %i, %one : i64
    %t = sea.trunc %i1 : i64 to i8
    %v = sea.add %t, %old : i8
    %m1 = sea.store %m[%a], %v inplace : !m, i8
    sea.loop.next %i1, %m1 : i64, !m
  ^o:
    sea.loop.exit 0 (%m : !m)
  }
^done(%mf: !m):
  %a0 = sea.addr.from_int %z : i64 to !sea.addr<64>
  %k1 = sea.const 1 : i64
  %k2 = sea.const 2 : i64
  %a1 = sea.addr.from_int %k1 : i64 to !sea.addr<64>
  %a2 = sea.addr.from_int %k2 : i64 to !sea.addr<64>
  %x0 = sea.load %mf[%a0] : !m -> i8
  %x1 = sea.load %mf[%a1] : !m -> i8
  %x2 = sea.load %mf[%a2] : !m -> i8
  %s1 = sea.add %x0, %x1 : i8
  %s = sea.add %s1, %x2 : i8
  sea.print "sum" %s : i8
  sea.halt
}

// A sea.loop in a CFG loop: the context is the CFG loop's iteration
// followed by the sea.loop's, and the exit edge is the CFG loop's back
// edge.
// INCFG: nondet: site=7 ctx=[0,0] {{.*}}value=5
// INCFG: nondet: site=7 ctx=[0,1] {{.*}}value=5
// INCFG: nondet: site=7 ctx=[1,0] {{.*}}value=5
// INCFG: nondet: site=7 ctx=[1,1] {{.*}}value=9
// INCFG-NOT: nondet:
// INCFG: status: halted
sea.program @incfg {
  %z = sea.const 0 : i32
  sea.br ^h(%z : i32)
^h(%i: i32):
  %two = sea.const 2 : i32
  %lt = sea.icmp ult, %i, %two : i32
  sea.cond_br %lt, ^b, ^done
^b:
  %one = sea.const 1 : i32
  %i1 = sea.add %i, %one : i32
  %z2 = sea.const 0 : i32
  sea.loop iter(%z2 : i32) ins(%i1 : i32) exits [^h] {
  ^h2(%j: i32, %i1_: i32):
    %two2 = sea.const 2 : i32
    %l2 = sea.icmp ult, %j, %two2 : i32
    sea.cond_br %l2, ^b2, ^o2
  ^b2:
    %v = sea.nondet "v" [7] : i32
    %one2 = sea.const 1 : i32
    %j1 = sea.add %j, %one2 : i32
    sea.loop.next %j1 : i32
  ^o2:
    sea.loop.exit 0 (%i1_ : i32)
  }
^done:
  sea.halt
}

// A memory input must be the current version of its chain: here it is an
// earlier version of the state's chain, which the in-place run would see
// updated (an error, not a silent divergence).
// STALE: interp.loop-input-version
sea.program @stale_input {
  %m0 = sea.mem.nondet "m" [1] : !m
  %z = sea.const 0 : i64
  %a = sea.addr.from_int %z : i64 to !sea.addr<64>
  %v = sea.const 1 : i8
  %m1 = sea.store %m0[%a], %v inplace : !m, i8
  sea.loop iter(%m1 : !m) ins(%m0 : !m) exits [^done] {
  ^h(%m: !m, %c: !m):
    sea.loop.exit 0 (%m : !m)
  }
^done(%mf: !m):
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
