out: result: unknown
out: seam-check-invalid: id=3 rules=sub.const premises=none op=load loc=x.c:3:5
out: seam-check-premise-false: id=4 rules=row.store-skip,cmp.diff-base premises=A-SEP op=load loc=x.c:3:5
out: seam-check: firings=7 checked=6 valid=5 invalid=1 unknown=0 unexpressible=0 covered=0 failed=0 premise-false=1
err: Error: 1 rule firing(s) or narrowed read indices are not valid under their premises [seam.check-invalid]
rc: 5
// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
