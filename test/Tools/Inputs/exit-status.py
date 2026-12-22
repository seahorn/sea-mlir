#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""exit-status.py <source root>: utils/exit_status.py holds the statuses of
the tables in docs/agents/{sea-vc,sea-run}/status.md, no more and no less."""

import os
import re
import sys

root = sys.argv[1]
sys.path.insert(0, os.path.join(root, "utils"))
import exit_status  # noqa: E402

for tool, have in exit_status.DOCUMENTED.items():
    page = os.path.join(root, "docs", "agents", tool, "status.md")
    want = {int(n) for n in re.findall(r"^\| (\d+) \|", open(page).read(), re.M)}
    same = "match" if have == want else f"DIFFER page={sorted(want)}"
    print(f"{tool}: {same} {' '.join(map(str, sorted(have)))}")
