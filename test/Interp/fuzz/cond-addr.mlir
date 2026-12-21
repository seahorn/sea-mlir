// The cond= field of fuzz.blocked when the condition reads an address or
// a pointer from a sea.mem.nondet: an address load shows as a load of the
// address's width (its value is the bits of the cells), a pointer load
// stops the walk (a pointer is an object and an offset, not the bits of
// its cells), and so does a pointer field of a struct. Each program
// blocks its one assume on the corpus entry.
// RUN: rm -rf %t && mkdir -p %t/c && mkdir -p %t/p && mkdir -p %t/s
// RUN: printf '2=0\n' > %t/s/a.txt
// RUN: printf '0@4096=0\n0@4097=0\n0@4098=0\n0@4099=0\n' > %t/c/a.txt
// RUN: printf '1@stack.0+0=0\n1@stack.0+1=0\n1@stack.0+2=0\n1@stack.0+3=0\n1@stack.0+4=0\n1@stack.0+5=0\n1@stack.0+6=0\n1@stack.0+7=0\n' > %t/p/a.txt
// RUN: sea-run %s --program=addr_cmp --fuzz=1 --corpus=%t/c | FileCheck %s --check-prefix=CMP
// RUN: sea-run %s --program=addr_to_int --fuzz=1 --corpus=%t/c | FileCheck %s --check-prefix=INT
// RUN: sea-run %s --program=addr_cmp --fuzz=1 --corpus=%t/c --fuzz-gates | FileCheck %s --check-prefix=GATES
// RUN: sea-run %s --program=ptr_cmp --fuzz=1 --corpus=%t/p --addr0-is-null | FileCheck %s --check-prefix=PTR
// RUN: sea-run %s --program=struct_ptr --fuzz=1 --corpus=%t/s | FileCheck %s --check-prefix=SPTR

// CMP: fuzz.blocked: 1 op=sea.assume at={{.*}}cond-addr.mlir:[[@LINE+6]]:3 sites=0 cond=(eq (load:32 s0@4096) 4096)
sea.program @addr_cmp {
  %a = sea.segment "heap.1" base 4096 : i32 size 16 : i32 align 16 kind "heap" : !sea.addr<32>
  %m = sea.mem.nondet "m" [0] : !sea.mem<!sea.addr<32>, i8>
  %p = sea.load %m[%a] : !sea.mem<!sea.addr<32>, i8> -> !sea.addr<32>
  %c = sea.addr.cmp eq, %p, %a : !sea.addr<32>
  sea.assume %c
  sea.halt
}

// INT: fuzz.blocked: 1 op=sea.assume at={{.*}}cond-addr.mlir:[[@LINE+8]]:3 sites=0 cond=(eq (addr.to_int (load:32 s0@4096)) 8192)
sea.program @addr_to_int {
  %a = sea.segment "heap.1" base 4096 : i32 size 16 : i32 align 16 kind "heap" : !sea.addr<32>
  %m = sea.mem.nondet "m" [0] : !sea.mem<!sea.addr<32>, i8>
  %p = sea.load %m[%a] : !sea.mem<!sea.addr<32>, i8> -> !sea.addr<32>
  %i = sea.addr.to_int %p : !sea.addr<32> to i32
  %k = sea.const 8192 : i32
  %c = sea.icmp eq, %i, %k : i32
  sea.assume %c
  sea.halt
}

// the closed gate (printed with --fuzz-gates too) carries the same condition
// GATES: fuzz.gate-closed: 0 blocked=1 distance={{[0-9]+}} at={{.*}}cond-addr.mlir:{{[0-9]+}}:3 sites=0 cond=(eq (load:32 s0@4096) 4096)
// GATES: fuzz.gate: 0 op=sea.assume passed=0 blocked=1

// PTR: fuzz.blocked: 1 op=sea.assume at={{.*}}cond-addr.mlir:[[@LINE+8]]:3 sites=- cond=(ne ? (ptr.null))
sea.program @ptr_cmp {
  %n8 = sea.const 8 : i64
  %m = sea.mem.nondet "m" [1] : !sea.mem<!sea.ptr<64>, i8>
  %o = sea.alloca %n8 align 8 [0] : i64 -> !sea.ptr<64>
  %p = sea.load %m[%o] : !sea.mem<!sea.ptr<64>, i8> -> !sea.ptr<64>
  %null = sea.ptr.null : !sea.ptr<64>
  %c = sea.ptr.cmp ne, %p, %null : !sea.ptr<64>
  sea.assume %c
  sea.halt
}

// a pointer field of a sea.struct.nondet is null, not the site's bits:
// the walk stops there and names no site
// SPTR: fuzz.blocked: 1 op=sea.assume at={{.*}}cond-addr.mlir:[[@LINE+6]]:3 sites=- cond=(ne ? (ptr.null))
sea.program @struct_ptr {
  %s = sea.struct.nondet "undef" [2] : !sea.struct<!sea.ptr<32>, i32>
  %p = sea.struct.extract %s[0] : !sea.struct<!sea.ptr<32>, i32> -> !sea.ptr<32>
  %n = sea.ptr.null : !sea.ptr<32>
  %c = sea.ptr.cmp ne, %p, %n : !sea.ptr<32>
  sea.assume %c
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
