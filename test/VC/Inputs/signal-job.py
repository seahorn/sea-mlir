# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
"""Runs a command with TMPDIR set to an empty directory, waits until a file
matching a pattern appears somewhere below it, sends a signal, waits for
the command to end and prints what is left in TMPDIR.

  signal-job.py [--inherit] <tmpdir> <pattern> <SIGNAL> -- <command...>

The command gets the default actions of SIGINT, SIGTERM and SIGHUP, as from
a terminal (a test runner may start us with SIGINT ignored); with
--inherit, the actions this script inherited.

Prints `matched: yes`, `ended: signal=<name>` or `ended: status=<n>`, and
`left: none` or `left: <n> entries, first <paths>`. Waits by polling (no timing
assumption beyond a 300 s bound for the pattern to appear)."""

import fnmatch
import os
import signal
import subprocess
import sys
import time

args = sys.argv[1:]
inherit = args[0] == "--inherit"
if inherit:
    args = args[1:]
tmpdir, pattern, signame = args[0], args[1], args[2]
assert args[3] == "--"
cmd = args[4:]
os.makedirs(tmpdir, exist_ok=True)
assert not os.listdir(tmpdir), "tmpdir not empty"
env = dict(os.environ, TMPDIR=tmpdir)


def default_signals():
    if inherit:
        return
    for s in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP):
        signal.signal(s, signal.SIG_DFL)


p = subprocess.Popen(
    cmd,
    env=env,
    stdout=subprocess.DEVNULL,
    stderr=subprocess.DEVNULL,
    preexec_fn=default_signals,
)


def entries():
    out = []
    for root, dirs, files in os.walk(tmpdir):
        for n in dirs + files:
            out.append(os.path.relpath(os.path.join(root, n), tmpdir))
    return sorted(out)


matched = False
deadline = time.monotonic() + 300
while time.monotonic() < deadline and p.poll() is None:
    if any(fnmatch.fnmatch(os.path.basename(e), pattern) for e in entries()):
        matched = True
        break
    time.sleep(0.02)
print("matched: " + ("yes" if matched else "no"))
if p.poll() is None:
    p.send_signal(getattr(signal, signame))
rc = p.wait(timeout=300)
print("ended: " + (f"signal={signal.Signals(-rc).name}" if rc < 0 else f"status={rc}"))
left = entries()
print(
    "left: " + (f"{len(left)} entries, first {' '.join(left[:3])}" if left else "none")
)
