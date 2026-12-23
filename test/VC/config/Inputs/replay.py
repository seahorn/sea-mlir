#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
"""A run replayed from its --config-out record prints the same.

usage: replay.py UTILS SEA_VC DIR ARG...

Runs `sea-vc ARG... --config-out=DIR/first.cfg`, then the command of the
record's `# replay:` line, which writes a record too. Exit status, stdout and
stderr must agree with timings and memory sizes masked (utils/output-diff.py)
and without the `vc.config:` lines, and so must the option lines and the
choices of the two records. Prints `replay: same status=<n>`, or the
differences (exit 1).
"""

import difflib
import importlib.util
import os
import shlex
import subprocess
import sys

utils, vc, work, *args = sys.argv[1:]
spec = importlib.util.spec_from_file_location(
    "output_diff", os.path.join(utils, "output-diff.py")
)
output_diff = importlib.util.module_from_spec(spec)
spec.loader.exec_module(output_diff)


def run(args):
    p = subprocess.run([vc, *args], capture_output=True, text=True, timeout=600)
    text = f"status {p.returncode}\n{p.stdout}--- stderr\n{p.stderr}"
    lines = [x for x in text.splitlines() if "vc.config: " not in x]
    return p.returncode, output_diff.mask_lines("\n".join(lines), None).splitlines()


def record(path):
    """The replay command, and the lines two records of a run share."""
    with open(path, encoding="utf-8") as f:
        lines = f.read().splitlines()
    command = next(x for x in lines if x.startswith("# replay: "))
    same = [x for x in lines if x[0] != "#" or x.startswith("# chosen: ")]
    return shlex.split(command)[3:], same


first, second = (os.path.join(work, n) for n in ("first.cfg", "second.cfg"))
status, old = run([*args, f"--config-out={first}"])
command, old_record = record(first)
_, new = run([*command, f"--config-out={second}"])
diff = list(difflib.unified_diff(old, new, "run", "replay", n=0, lineterm=""))
diff += difflib.unified_diff(
    old_record, record(second)[1], "record", "its record", n=0, lineterm=""
)
print("\n".join(diff) if diff else f"replay: same status={status}")
sys.exit(bool(diff))
