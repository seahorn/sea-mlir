# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# A wrong sea-split-lemmas for the oracle's own test
# (test/VC/lemma-split-oracle.test): runs sea-opt (argv[1]) on the other
# arguments, then turns the asserts of the selected parts (argv[2]: main or
# lemma) into assumes, so that a part misses the failures it must report.
import re
import subprocess
import sys

sea_opt, which, args = sys.argv[1], sys.argv[2], sys.argv[3:]
code = subprocess.run([sea_opt] + args).returncode
split = [a for a in args if a.startswith("--sea-split-lemmas=")]
out = args[args.index("-o") + 1] if "-o" in args else None
if code == 0 and out and split and f"which={which}" in split[0]:
    with open(out) as f:
        text = f.read()
    with open(out, "w") as f:
        f.write(re.sub(r"\bsea\.assert ", "sea.assume ", text))
sys.exit(code)
