#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
"""A docs page shows what its test runs.

usage: doc-source-check.py source PAGE NAME FILE
       doc-source-check.py variant PAGE NAME BASE VARIANT
       doc-source-check.py commands PAGE TEST...
       doc-source-check.py output PAGE NEEDLE FILE

source: the page introduces FILE with a line containing "`NAME`" followed
by a fenced code block (the first fence after that line, before the next
paragraph); the block equals FILE without its trailing SPDX comment lines.
Prints `doc-source: NAME ok`, else a unified diff and
`doc-source.mismatch: NAME`.

variant: the block after "`NAME`" is the one line in which VARIANT (made by
the test, e.g. with sed) differs from BASE; BASE and VARIANT differ in
exactly that line. Prints `doc-variant: NAME ok` or
`doc-variant.mismatch: NAME (...)`.

commands: every `$ ` line of the page's console blocks is the command of a
RUN line of one of the TESTs (lit substitutions `%python ` and `%sea_src_root/` read
as `python3 ` and the source root, `%%` as `%`; a leading `not `, and on
both sides what follows the command, a pipe or a redirection, ignored). Prints
`doc-commands: <n> ok` or `doc-commands.missing: <command>` per miss.

output: the lines the page shows after the first console line `$ ...`
that contains NEEDLE (not a whole command: lit would substitute a tool
name in it), up to the next `$ ` line or the end of the block, equal FILE
(the command's output, written by the test). Prints `doc-output: FILE ok`, else a
unified diff and `doc-output.mismatch: FILE`.

Exit 1 on any mismatch, miss or missing block.
"""

import difflib
import re
import sys


def page_block(page, name):
    lines = open(page).read().splitlines()
    tag = f"`{name}`"
    for i, line in enumerate(lines):
        if tag not in line or line.startswith("```"):
            continue
        for j in range(i + 1, len(lines)):
            if lines[j].startswith("```"):
                end = j + 1
                while end < len(lines) and not lines[end].startswith("```"):
                    end += 1
                return lines[j + 1 : end]
            if lines[j].strip() and not lines[j].startswith(" "):
                break
    return None


def file_body(path):
    lines = open(path).read().splitlines()
    while lines and (not lines[-1].strip() or lines[-1].startswith("// SPDX-")):
        lines.pop()
    return lines


def check_source(page, name, path):
    shown = page_block(page, name)
    if shown is None:
        print(f"doc-source.missing: {name} (no code block after `{name}` in {page})")
        return 1
    body = file_body(path)
    if shown == body:
        print(f"doc-source: {name} ok")
        return 0
    sys.stdout.writelines(
        line + "\n"
        for line in difflib.unified_diff(body, shown, path, page, lineterm="")
    )
    print(f"doc-source.mismatch: {name}")
    return 1


def check_variant(page, name, base, variant):
    shown = page_block(page, name)
    if shown is None:
        print(f"doc-source.missing: {name} (no code block after `{name}` in {page})")
        return 1
    a, b = open(base).read().splitlines(), open(variant).read().splitlines()
    if len(a) != len(b):
        print(f"doc-variant.mismatch: {name} (line counts {len(a)} and {len(b)})")
        return 1
    changed = [y for x, y in zip(a, b) if x != y]
    if len(changed) != 1:
        print(f"doc-variant.mismatch: {name} ({len(changed)} changed lines)")
        return 1
    if shown != changed:
        print(
            f"doc-variant.mismatch: {name} (page shows {shown}, test makes {changed})"
        )
        return 1
    print(f"doc-variant: {name} ok")
    return 0


TAIL = re.compile(r"\s+(\||>|2>|&>)")


def run_commands(test):
    out = []
    for line in open(test).read().splitlines():
        m = re.match(r"^(?:#\s*)?RUN:\s*(.*)$", line)
        if not m:
            continue
        cmd = m.group(1).replace("%%", "%")
        cmd = cmd.replace("%python ", "python3 ").replace("%sea_src_root/", "")
        if cmd.startswith("not "):
            cmd = cmd[4:]
        t = TAIL.search(cmd)
        out.append(cmd[: t.start()] if t else cmd)
    return out


def check_output(page, needle, path):
    lines = open(page).read().splitlines()
    shown, fence = None, None
    for line in lines:
        if line.startswith("```"):
            if fence is not None and shown is not None:
                break
            fence = None if fence is not None else line[3:].strip()
            continue
        if fence != "console":
            continue
        if line.startswith("$ "):
            if shown is not None:
                break
            if needle in line[2:]:
                shown = []
            continue
        if shown is not None:
            shown.append(line)
    if shown is None:
        print(f"doc-output.missing: no console line with `{needle}` in {page}")
        return 1
    body = open(path).read().splitlines()
    if shown == body:
        print(f"doc-output: {path} ok")
        return 0
    sys.stdout.writelines(
        line + "\n"
        for line in difflib.unified_diff(body, shown, path, page, lineterm="")
    )
    print(f"doc-output.mismatch: {path}")
    return 1


def check_commands(page, *tests):
    lines = open(page).read().splitlines()
    shown, fence = [], None
    for line in lines:
        if line.startswith("```"):
            fence = None if fence is not None else line[3:].strip()
            continue
        if fence == "console" and line.startswith("$ "):
            cmd = line[2:]
            t = TAIL.search(cmd)
            shown.append(cmd[: t.start()] if t else cmd)
    runs = {c for test in tests for c in run_commands(test)}
    missing = [c for c in shown if c not in runs]
    for c in missing:
        print(f"doc-commands.missing: {c}")
    if not shown:
        print(f"doc-commands.missing: no console commands in {page}")
        return 1
    if missing:
        return 1
    print(f"doc-commands: {len(shown)} ok")
    return 0


def main():
    mode, args = sys.argv[1], sys.argv[2:]
    if mode == "source":
        return check_source(*args)
    if mode == "variant":
        return check_variant(*args)
    if mode == "commands":
        return check_commands(*args)
    if mode == "output":
        return check_output(*args)
    print(f"doc-source-check: unknown mode {mode}")
    return 1


if __name__ == "__main__":
    sys.exit(main())
