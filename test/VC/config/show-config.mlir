// --show-config: the options given, in the order they are read, by where they
// come from, as lines --config reads back; then what they decide. The input is
// not read.
// RUN: sea-vc /no/such/file.mlir --config=seam-wide --seam-wide=false --z3-param 'a b=c#"d' --z3-param=x=1 --print-lowered=low.mlir --ack-own --show-config > %t.cfg
// RUN: FileCheck %s --match-full-lines < %t.cfg
// CHECK:      # sea-vc configuration, sea-mlir {{.*}}
// CHECK-NEXT: # given: 8, at the default: {{[0-9]+}} (--show-config=all prints them)
// CHECK-NEXT: # from --config=seam-wide ({{.*}}/profiles/seam-wide.cfg)
// CHECK-NEXT: --lower
// CHECK-NEXT: --seam
// CHECK-NEXT: --seam-wide  # overridden below
// CHECK-NEXT: # from the command line
// CHECK-NEXT: --seam-wide=false
// CHECK-NEXT: "--z3-param=a b=c#\"d"
// CHECK-NEXT: --z3-param=x=1
// CHECK-NEXT: --print-lowered=low.mlir
// CHECK-NEXT: --ack-own
// CHECK-NEXT: # chosen: vc.simplify: on
// CHECK-NEXT: # chosen: vc.fold-top-eqs-status: on
// CHECK-NEXT: # chosen: vc.ack-own: on
// CHECK-NOT:  {{.}}
// RUN: sea-vc --config=%t.cfg --show-config | grep -v '^# from' > %t.again
// RUN: grep -v '^# from' %t.cfg | diff - %t.again

// Two config files and the command line: in the order they are read.
// RUN: echo "--timeout=1" > %t.one.cfg
// RUN: echo "--timeout=2" > %t.two.cfg
// RUN: sea-vc --timeout=3 --config=%t.one.cfg --config=%t.two.cfg --show-config | FileCheck %s --check-prefix=ORDER --match-full-lines
// ORDER:      # from --config={{.*}}.one.cfg ({{.*}}.one.cfg)
// ORDER-NEXT: --timeout=1  # overridden below
// ORDER-NEXT: # from --config={{.*}}.two.cfg ({{.*}}.two.cfg)
// ORDER-NEXT: --timeout=2  # overridden below
// ORDER-NEXT: # from the command line
// ORDER-NEXT: --timeout=3

// =all: then every other option with its default, as comments.
// RUN: sea-vc --seam --show-config=all > %t.all
// RUN: FileCheck %s --check-prefix=ALL --match-full-lines < %t.all
// ALL:     # given: 1, at the default: {{[0-9]+}}
// ALL:     --seam
// ALL:     # default: --ackermannize=auto
// ALL:     # default: --lower=false
// ALL:     # default: --mem=array
// ALL-NOT: --seam=
// ALL:     # default: --timeout=0
// ALL:     # default: --z3-param (none)

// One record per line under --format=jsonl.
// RUN: sea-vc --lower=false --lower --show-config --format=jsonl > %t.jsonl
// RUN: FileCheck %s --check-prefix=JSONL < %t.jsonl
// JSONL: {"kind":"config","version":"{{.*}}","given":3,"defaults":{{[0-9]+}},
// JSONL: {"kind":"config.source","from":"the command line",
// JSONL: {"kind":"config.option","name":"lower","given":true,"value":"false","from":"the command line","overridden":true,"text":"--lower=false  # overridden below"}
// JSONL: {"kind":"config.option","name":"lower","given":true,"value":"true","from":"the command line","text":"--lower"}
// JSONL: {"kind":"config.choice","name":"vc.simplify","value":"off",

// A command line that breaks rules: the configuration, then every error, and
// the exit status of the run.
// RUN: not sea-vc --ack-own --range-fold=on --show-config > %t.out 2> %t.err
// RUN: FileCheck %s --check-prefix=BAD --match-full-lines < %t.out
// RUN: FileCheck %s --check-prefix=BADERR < %t.err
// BAD: --ack-own
// BAD: --range-fold=on
// BAD: # chosen: vc.fold-top-eqs-status: off-no-simplify
// BADERR: --range-fold needs --lower
// BADERR: --ack-own needs --seam

// No form in a config file: the option is a comment, and an error names it.
// RUN: not sea-vc '--program=a<CFGDIR>b' --seam --show-config > %t.out 2> %t.err
// RUN: FileCheck %s --check-prefix=NOFORM --match-full-lines < %t.out
// RUN: FileCheck %s --check-prefix=NOFORMERR < %t.err
// NOFORM: # no form in a config file: --program=a<CFGDIR>b
// NOFORM-NEXT: --seam
// NOFORMERR: Error: --program=a<CFGDIR>b: a newline or <CFGDIR> in a value has no form in a config file [vc.config-value]

// `--config <file>` inside a config file, which nothing would read.
// RUN: echo "--config seam" > %t.in.cfg
// RUN: not sea-vc --config=%t.in.cfg --show-config 2>&1 | FileCheck %s --check-prefix=INCONFIG
// INCONFIG: --config <file> in a config file: write @<file> or --config=<file>

// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
