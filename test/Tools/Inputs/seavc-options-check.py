#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
"""Every option sea-vc declares is listed by --help-hidden under a category
of its docs page, and that page describes it.

usage: seavc-options-check.py SRC_ROOT HELP_HIDDEN

The options are the cl::opt / cl::list declarations of
tools/sea-vc/sea-vc.cpp (`static cl::opt<T> var("name", ...)`), plus the
sea library's --log and --log-file. A category heading of --help-hidden
names its page: `<name>: <title> (docs/agents/sea-vc/<name>.md):`. Prints
`options.missing-help: <name>` (not listed, or under a heading without a
page: General options), `options.missing-docs: <name> <page>` (the page
has no `--<name>`), and `options.checked: <n> options`; exit 1 on any.
"""

import os
import re
import sys

DECL = re.compile(r'static\s+cl::(?:opt|list)<[^;]*?>\s*\w+\(\s*"([^"]+)"')
HEADING = re.compile(r"^\S.*\((docs/agents/sea-vc/[\w-]+\.md)\):$")
OPTION = re.compile(r"^  -{1,2}([\w-]+)")


def main():
    root, help_file = sys.argv[1], sys.argv[2]
    with open(os.path.join(root, "tools/sea-vc/sea-vc.cpp"), encoding="utf-8") as f:
        names = DECL.findall(f.read()) + ["log", "log-file"]
    page_of = {}
    page = None
    with open(help_file, encoding="utf-8") as f:
        for line in f:
            line = line.rstrip("\n")
            if line and not line.startswith(" "):
                m = HEADING.match(line)
                page = m.group(1) if m else None
                continue
            m = OPTION.match(line)
            if m and page:
                page_of.setdefault(m.group(1), page)
    bad = 0
    pages = {}
    for n in names:
        p = page_of.get(n)
        if not p:
            bad += 1
            print(f"options.missing-help: {n}")
            continue
        if p not in pages:
            with open(os.path.join(root, p), encoding="utf-8") as f:
                pages[p] = f.read()
        if not re.search(r"--" + re.escape(n) + r"(?![\w-])", pages[p]):
            bad += 1
            print(f"options.missing-docs: {n} {p}")
    print(f"options.checked: {len(names)} options")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
