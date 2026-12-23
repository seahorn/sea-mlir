#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
"""Every option of sea-vc is read back from what --show-config and
--config-out print.

usage: round-trip.py SEA_VC DIR

The options are those of `sea-vc --help-list-hidden`; there is no list here.
Each is given in every form it takes: without a value, and with each of its
named values, else with each text that a config file has to quote or, where the
option refuses text, with two numbers or true and false. The values of a form are given in one
command line, so the option is given several times. For each form:

  print   the option is shown as given, with these values in this order
  read    the lines printed, read with --config, are shown as the same options
  record  so are the lines of --config-out, or the option is a comment there

An option whose help names its value a file is one the record knows as such
(tools/sea-vc/OptionFiles.h): hashed, or not replayed. The limit: only the name
of the value is looked at (<file>, <dir>, <path>, <prefix>, ...), so an option
whose value is a <string> can lack its mark unseen.

The options without a form are printed (round-trip.no-form): those that print
and exit, and those that refuse every value tried.
"""

import json
import os
import re
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

TEXTS = [
    "",
    "a b",
    " x\t",
    "#c",
    "a#b",
    "\"q\" 'r'",
    "\\",
    "a\\",
    "\\n",
    "@f",
    "--x=1",
    "é",
    "a\rb",
]
NUMBERS = ["7", "1"]
FLAGS = ["true", "false"]
# how the help names the value of an option that names a file
FILE = re.compile(r"\b(file|filename|dir|directory|path|prefix)\b")

# they are the reader and the printers, not options of the run
SELF = {"config", "config-out", "show-config"}

vc, work = sys.argv[1:]
failures = []


def run(*args):
    # bytes: text mode reads a carriage return of a value as a newline
    p = subprocess.run([vc, *args], capture_output=True, timeout=60)
    return p.stdout.decode("utf-8")


def shown(*args):
    """The options --show-config shows as given, or None if it shows none."""
    out = run(*args, "--show-config", "--format=jsonl")
    # split at newlines only: a value may hold other line ends
    records = [json.loads(x) for x in out.split("\n") if x.startswith("{")]
    if not any(r["kind"] == "config" for r in records):
        return None
    options = [r for r in records if r["kind"] == "config.option" and r["given"]]
    # the one added here
    assert options.pop()["name"] == "format"
    return [(r["name"], r["text"].split("  # ")[0], r.get("value")) for r in options]


def check(option, tokens):
    """The number of forms checked: 1, or 0 if the option refuses this one."""
    name = option.replace("/", "_")
    given = shown(*tokens)
    if given is None:
        return 0

    def expect(ok, what, got=None):
        if not ok:
            failures.append(f"{what}: {tokens} {got if got is not None else ''}")

    names = [n for n, _, _ in given]
    expect(names == [option] * len(tokens), "print", given)
    for token, (_, _, value) in zip(tokens, given):
        if "=" in token:
            expect(value == token.split("=", 1)[1], "print value", value)
    base = os.path.join(work, f"{name}-{abs(hash(tuple(tokens)))}")
    # read back what --show-config prints as text
    text = run(*tokens, "--show-config", "--format=text")
    with open(base + ".cfg", "w", encoding="utf-8", newline="") as f:
        f.write(text.replace("\n--format=text\n", "\n"))
    back = shown(f"--config={base}.cfg")
    expect(back == given, "read", back)
    # and what --config-out writes, though the run ends in an error: no input
    run(*tokens, f"--config-out={base}.rec", "/no/such/file.mlir")
    try:
        with open(base + ".rec", encoding="utf-8", newline="") as f:
            record = f.read()
    except OSError:
        expect(False, "no record")
        return 1
    lines = [x for x in record.split("\n") if x and x[0] != "#"]
    if "# not replayed (writes files): --" in record:
        expect(option in written and not lines, "comment", lines)
    else:
        back = shown(f"--config={base}.rec")
        expect(back == given, "record", back)
    os.remove(base + ".cfg")
    os.remove(base + ".rec")
    return 1


written = set()


def forms(option, optional, values):
    """The number of forms of an option checked."""
    n = check(option, [f"--{option}"]) if optional else 0
    for given in [values] if values else [TEXTS, NUMBERS, FLAGS]:
        if check(option, [f"--{option}={v}" for v in given]):
            return n + 1
    return n


def main():
    options = {}  # name -> (may be given without a value, named values)
    last, files = None, set()
    for line in run("--help-list-hidden").splitlines():
        if m := re.match(r"  --?([\w-]+)(\[?=)?(\S*)", line):
            last = m.group(1)
            if FILE.search(m.group(3)):
                files.add(last)
            options[last] = (m.group(2) != "=", [])
        elif (m := re.match(r"    =(\S+)", line)) and last:
            options[last][1].append(m.group(1))
    # the options of --show-config=all are those of the help
    records = [
        json.loads(x) for x in run("--show-config=all", "--format=jsonl").splitlines()
    ]
    listed = {r["name"] for r in records if r["kind"] == "config.option"}
    apart = set(options) - listed
    marked = {r["name"]: r["file"] for r in records if "file" in r}
    written.update(o for o, use in marked.items() if use == "write")
    print("round-trip.not-shown:", " ".join(sorted(apart)))
    total, no_form = 0, []
    with ThreadPoolExecutor(4) as pool:
        jobs = {
            o: pool.submit(forms, o, *form)
            for o, form in options.items()
            if o not in SELF
        }
        for option, job in jobs.items():
            total += job.result()
            if not job.result():
                no_form.append(option)
    print("round-trip.no-form:", " ".join(sorted(no_form)))
    for option in sorted(files - SELF - set(marked)):
        failures.append(f"names a file, neither readsFile nor writesFile: --{option}")
    print("round-trip.reads-files:", " ".join(sorted(set(marked) - written)))
    print("round-trip.writes-files:", " ".join(sorted(written)))
    print(f"round-trip.checked: {len(jobs)} options {total} forms")
    for f in failures:
        print("round-trip.FAIL:", f)
    return bool(failures)


if __name__ == "__main__":
    sys.exit(main())
