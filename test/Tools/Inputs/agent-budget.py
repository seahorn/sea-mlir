#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
"""Each file is at most MAX bytes (the budget of a guide's output).

usage: agent-budget.py MAX FILE...

Prints `agent-budget: <file> <bytes>/<max>` per file and
`agent-budget.over: <file>` per file over the budget; exit 1 if any is.
Tool output is cut by agent harnesses (from the middle); the budgets keep
each printed piece whole. Lines starting `DOCS: ` or `DOCS-WEB: ` are not
counted: they hold the build's source path and the web site, whose length
is not the guide's.
"""

import os
import sys


def main():
    limit, files = int(sys.argv[1]), sys.argv[2:]
    over = 0
    for f in files:
        with open(f, "rb") as fh:
            n = sum(
                len(line)
                for line in fh
                if not line.startswith((b"DOCS: ", b"DOCS-WEB: "))
            )
        print(f"agent-budget: {os.path.basename(f)} {n}/{limit}")
        if n > limit:
            over += 1
            print(f"agent-budget.over: {os.path.basename(f)}")
    return 1 if over else 0


if __name__ == "__main__":
    sys.exit(main())
