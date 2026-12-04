// Inputs by name: --input=<callee>=<v> (a memory cell: <mem.nondet
// name>@<addr>=<v>) when the name is the callee of exactly one site; an
// unknown or ambiguous name is an error naming the candidates. A site of
// decimal digits is a site number, also when a callee is spelled that way.
// RUN: rm -rf %t && mkdir %t
// RUN: sea-run %s --program=named --input=pick=5,f1.j=7 --missing=zero | FileCheck %s --check-prefix=NAME
// NAME-DAG: nondet: site=0 callee=pick width=64 value=5 origin=input
// NAME-DAG: nondet: site=2 callee=f1.j width=64 value=7 origin=input
// NAME-DAG: nondet: site=1 callee=f0.i width=64 value=0 origin=zero
// A context and a cell key take a name too.
// RUN: sea-run %s --program=named --input=pick@[]=6 --input=m@5=9 --missing=zero | FileCheck %s --check-prefix=CTX
// CTX-DAG: nondet: site=0 callee=pick width=64 value=6 origin=input
// CTX-DAG: memread: site=5 addr=5 width=8 value=9 origin=input
// RUN: not sea-run %s --program=named --input=nd=1 2>&1 | FileCheck %s --check-prefix=AMBIG
// AMBIG: bad --input 'nd=1', 'nd' is the callee of 2 value sites: 3, 4; give the site number
// RUN: not sea-run %s --program=named --input=nosuch=1 2>&1 | FileCheck %s --check-prefix=UNKNOWN
// The names listed leave out "7": a key of digits is a site number.
// UNKNOWN: bad --input 'nosuch=1', 'nosuch' is the callee of no value sites of the program; names: f0.i, f1.j, nd, pick{{$}}
// A memory name is not a value site, and a callee not a memory.
// RUN: not sea-run %s --program=named --input=m=1 2>&1 | FileCheck %s --check-prefix=NOTVAL
// NOTVAL: 'm' is the callee of no value sites of the program
// RUN: not sea-run %s --program=named --input=pick@5=1 2>&1 | FileCheck %s --check-prefix=NOTMEM
// NOTMEM: 'pick' is the sea.mem.nondet name of no memory sites of the program; names: m
// Digits are a site number: `7=1` is site 7 (none here), not the callee "7"
// at site 6.
// RUN: sea-run %s --program=named --input=7=1 --missing=zero | FileCheck %s --check-prefix=DIGITS
// DIGITS: nondet: site=6 callee=7 width=64 value=0 origin=zero
// Names in --input-file lines, and a name and a number for one site.
// RUN: printf 'pick=3\n' > %t/names.txt
// RUN: sea-run %s --program=named --input-file=%t/names.txt --missing=zero | FileCheck %s --check-prefix=FILE
// FILE: nondet: site=0 callee=pick width=64 value=3 origin=input
// RUN: not sea-run %s --program=named --input-file=%t/names.txt --input=0=1 2>&1 | FileCheck %s --check-prefix=DUP
// DUP: '0' is given in --input-file and in --input
// --fuzz-serve request keys take names too; a site given by name and number
// is an error.
// RUN: printf '{"inputs": {"pick": 4}, "missing": "zero", "trace_sites": true}\n{"inputs": {"pick": 4, "0": 5}}\n' | sea-run %s --program=named --fuzz-serve > %t/serve.jsonl
// RUN: FileCheck %s --check-prefix=SERVE < %t/serve.jsonl
// SERVE: "request":1,"status":"halted",{{.*}}"input":["0=4",
// SERVE: "request":2,"error":"input \"pick\": its site is given twice (by name and number)"
sea.program @named {
  %p = sea.nondet "pick" [0] : i64
  %i = sea.nondet "f0.i" [1] : i64
  %j = sea.nondet "f1.j" [2] : i64
  %a = sea.nondet "nd" [3] : i64
  %b = sea.nondet "nd" [4] : i64
  %s = sea.nondet "7" [6] : i64
  %m0 = sea.mem.nondet "m" [5] : !sea.mem<!sea.addr<8>, i8>
  %c5 = sea.const 5 : i8
  %ad = sea.addr.from_int %c5 : i8 to !sea.addr<8>
  %x = sea.load %m0[%ad] : !sea.mem<!sea.addr<8>, i8> -> i8
  sea.halt
}

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
