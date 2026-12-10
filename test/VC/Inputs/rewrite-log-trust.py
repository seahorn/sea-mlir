# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""rewrite-log-trust.py <arena-check.py> <prefix>: runs the checker on
<prefix>.log with its term files, trusting (--allow-unchecked) every label
of a step whose class is none; its output and exit status are the
checker's. rewrite-log.test uses it so as not to pin which pointer rules
fire."""

import json
import subprocess
import sys

chk, pre = sys.argv[1], sys.argv[2]
labels = set()
with open(pre + ".log") as f:
    for line in f:
        o = json.loads(line)
        if o.get("t") == "e" and o.get("class") == "none":
            labels.add(o["rule"])
cmd = [sys.executable, chk, pre + ".log", "--input", pre + ".in.terms"]
cmd += ["--output", pre + ".out.terms"]
for lbl in sorted(labels):
    cmd += ["--allow-unchecked", lbl]
sys.exit(subprocess.run(cmd).returncode)
