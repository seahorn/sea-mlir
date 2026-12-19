#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
"""Writes every help page of a tool, as `<tool> --help-page` lists them.

usage: help-pages-dump.py TOOL DIR

Writes DIR/pages.txt (the list) and DIR/page-<page>.txt per page; prints
`help-pages.dumped: <n> pages`; exit 1 if the tool fails.
"""

import os
import re
import subprocess
import sys

ENTRY = re.compile(r"^  ([a-z][\w-]*) ")


def run(tool, *args):
    return subprocess.run(
        [tool, *args], capture_output=True, text=True, check=True
    ).stdout


def main():
    tool, out = sys.argv[1], sys.argv[2]
    os.makedirs(out, exist_ok=True)
    listing = run(tool, "--help-page")
    with open(os.path.join(out, "pages.txt"), "w", encoding="utf-8") as f:
        f.write(listing)
    pages = [m.group(1) for line in listing.splitlines() if (m := ENTRY.match(line))]
    for p in pages:
        with open(os.path.join(out, f"page-{p}.txt"), "w", encoding="utf-8") as f:
            f.write(run(tool, f"--help-page={p}"))
    print(f"help-pages.dumped: {len(pages)} pages")
    return 0


if __name__ == "__main__":
    sys.exit(main())
