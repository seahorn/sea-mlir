#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
"""Each option is on at most one of --help and the help pages, and each of
them is in --help-hidden.

usage: help-pages-check.py HELP_HIDDEN HELP PAGE...

HELP is the output of `<tool> --help`, each PAGE that of
`<tool> --help-page=<page>` (sea/Support/HelpPages.h). An option is a line
`  --name ...`. Prints `help-pages.twice: --<name> <file> <file>` per
option listed twice, `help-pages.unknown: --<name> <file>` per option
--help-hidden does not list, and `help-pages.checked: <n> options`; exit 1
on any.
"""

import os
import re
import sys

OPTION = re.compile(r"^  --([\w-]+)")


def options(path):
    with open(path, encoding="utf-8") as f:
        return [m.group(1) for line in f if (m := OPTION.match(line))]


def main():
    hidden = set(options(sys.argv[1]))
    where, bad = {}, 0
    for path in sys.argv[2:]:
        name = os.path.basename(path)
        for o in options(path):
            if o in where:
                bad += 1
                print(f"help-pages.twice: --{o} {where[o]} {name}")
                continue
            where[o] = name
            if o not in hidden:
                bad += 1
                print(f"help-pages.unknown: --{o} {name}")
    print(f"help-pages.checked: {len(where)} options")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
