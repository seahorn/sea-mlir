# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""The documented exit statuses of sea-vc and sea-run.

Any other status is a bug of the tool: the harnesses (output-diff.py,
fuzz-vc.py, fuzz-seam.py, bench.py) report it as a failure of its own, never
as an answer or as "both sides agree". test/Tools/exit-status.test checks the
sets against docs/agents/sea-vc/status.md and docs/agents/sea-run/status.md.
"""

import signal

DOCUMENTED = {
    # 16: Yices out of memory without --mem-limit
    "sea-vc": frozenset((*range(11), 16)),
    "sea-run": frozenset((0, 1, 4)),
}


def undocumented(tool, rc):
    """Whether rc, a subprocess return code, is a status `tool` does not
    document. A kill by a signal (rc < 0) is not an exit status."""
    return rc >= 0 and rc not in DOCUMENTED[tool]


def signal_name(rc):
    """The signal of a return code rc < 0: SIGSEGV for -11."""
    try:
        return signal.Signals(-rc).name
    except ValueError:  # a real-time signal has no name
        return f"SIG{-rc}"


def bad_end(tool, rc):
    """How a run of `tool` with the return code rc ended, when a signal ended
    it or its status is not documented; else None. For a harness whose runs no
    signal should end: one that kills a run at a time limit sets it apart
    before it asks."""
    if rc < 0:
        return f"{signal_name(rc)} ended {tool}"
    if undocumented(tool, rc):
        return f"undocumented exit status {rc} of {tool}"
    return None
