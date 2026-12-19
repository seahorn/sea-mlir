#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
"""Every option the guide recommends is in the visible --help or on a help
page.

usage: agent-recommended.py GUIDE HELP [PAGE...]

GUIDE is the output of `<tool> --agent=all`, HELP that of `<tool> --help`,
each PAGE that of `<tool> --help-page=<page>` (sea/Support/HelpPages.h:
--help names the pages, so an option on one is a command away).
The recommending sections are the ones headed DECIDE, SESSION and
COMBINATIONS (a heading line starts in column 0 with capitals; the section
runs to the next heading). Each `--flag` there must be an option of HELP or of a PAGE
(a line `  --flag ...`, `  --flag=...` or `  --flag[=...`), not only of
--help-hidden. Flags after another tool's name on the line (sea-run,
sea-opt, utils/reduce-test.py, ...) are that tool's and not checked; the
guide's own tool is the first word of its first line (`sea-vc agent
guide`, `sea-vc --agent=x: ...`).
In the STATUS section of the status topic, the advice is checked: each
`-> ...` line (meaning, next step) with its deeper-indented continuation
lines; the condition lines (the code and what made it) are not, so a code
may name the hidden option that produces it.
Prints `agent-recommended.missing: --flag (<topic> <section>)` per miss and
`agent-recommended.checked: <n> flags`; exit 1 on a miss.
"""

import re
import sys

SECTIONS = ("DECIDE", "SESSION", "COMBINATIONS")
HEADING = re.compile(r"^([A-Z][A-Z-]*(?: [A-Z][A-Z-]*)*)\b")
TOPIC = re.compile(r"^\S+ --agent=([\w-]+): ")
OTHER = re.compile(r"(?<![\w/-])(?:utils/)?(sea-[a-z-]+|[a-z-]+\.py|z3)(?![\w-])")
FLAG = re.compile(r"(?<![\w-])--([a-z][a-z0-9-]*)")


def own(line, self_):
    """The parts of LINE that are not another tool's command."""
    out, tool, pos = [], self_, 0
    for m in OTHER.finditer(line):
        if tool == self_:
            out.append(line[pos : m.start()])
        tool, pos = m.group(1), m.end()
    if tool == self_:
        out.append(line[pos:])
    return " ".join(out)


def main():
    guide, helps = sys.argv[1], sys.argv[2:]
    visible = set()
    for help_ in helps:
        for line in open(help_):
            m = re.match(r"^\s+--([a-z][a-z0-9-]*)[ =<\[]", line)
            if m:
                visible.add(m.group(1))
    topic, section, seen, missing = "router", None, {}, 0
    advice = None
    with open(guide) as f:
        lines = f.readlines()
    self_ = lines[0].split()[0] if lines and lines[0].split() else "sea-vc"
    for line in lines:
        m = TOPIC.match(line)
        if m:
            topic, section = m.group(1), None
            continue
        m = HEADING.match(line)
        if m:
            section = m.group(1) if m.group(1) in SECTIONS else None
            advice = None
            if topic == "status" and m.group(1) == "STATUS":
                section = "STATUS"
        if section is None:
            continue
        if section == "STATUS":
            m = re.match(r"^(\s*)-> ", line)
            indent = len(line) - len(line.lstrip())
            if m:
                advice = len(m.group(1))
            elif advice is None or indent <= advice:
                advice = None
                continue
        for flag in FLAG.findall(own(line, self_)):
            seen.setdefault(flag, f"{topic} {section}")
    for flag, where in sorted(seen.items()):
        if flag not in visible:
            missing += 1
            print(f"agent-recommended.missing: --{flag} ({where})")
    print(f"agent-recommended.checked: {len(seen)} flags")
    return 1 if missing else 0


if __name__ == "__main__":
    sys.exit(main())
