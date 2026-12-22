# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""The documented exit statuses of sea-vc and sea-run.

Any other status is a bug of the tool: the harnesses (output-diff.py,
fuzz-vc.py, bench.py) report it as a failure of its own, never as an
answer or as "both sides agree". test/Tools/exit-status.test checks the
sets against docs/agents/sea-vc/status.md and docs/agents/sea-run/status.md.
"""

DOCUMENTED = {
    "sea-vc": frozenset(range(11)),
    "sea-run": frozenset((0, 1, 4)),
}


def undocumented(tool, rc):
    """Whether rc, a subprocess return code, is a status `tool` does not
    document. A kill by a signal (rc < 0) is not an exit status."""
    return rc >= 0 and rc not in DOCUMENTED[tool]
