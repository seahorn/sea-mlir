# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Runs each family under each arena policy (sea-rewrite-bench --arena
# --arena-log) and the checker on each log (the checker: a command line,
# lit's %arena_certify); prints one line per run:
#   <family> <policy> verdict=<checker verdict> e=<e steps> same=<0|1>
# (same: the output query is byte-identical to the input). Used by
# arena-dag.test (lit's shell has no loops).
import shlex
import subprocess
import sys

bench, checker, outdir, scale = sys.argv[1:5]
families = sys.argv[5:]
for f in families:
    for p in ("port", "dag", "reject"):
        pre = "%s/%s-%s" % (outdir, f, p)
        with open(pre + ".out", "w") as out:
            subprocess.run(
                [
                    bench,
                    "--arena",
                    "--scale=" + scale,
                    "--arena-check-gain",
                    "--family=" + f,
                    "--arena-policy=" + p,
                    "--arena-log=" + pre,
                ],
                stdout=out,
                check=True,
            )
        r = subprocess.run(
            shlex.split(checker)
            + [
                pre + ".log",
                "--input",
                pre + ".in.terms",
                "--output",
                pre + ".out.terms",
                "--rules",
                pre + ".rules.json",
            ],
            capture_output=True,
            text=True,
        )
        verdict = "?"
        for line in r.stdout.splitlines():
            if line.startswith("verdict:"):
                verdict = line.split(":", 1)[1].strip()
        with open(pre + ".log") as lg:
            e = sum(1 for line in lg if '"t":"e"' in line)
        with open(pre + ".in.terms") as a, open(pre + ".out.terms") as b:
            same = int(a.read() == b.read())
        print("%s %s verdict=%s e=%d same=%d" % (f, p, verdict, e, same))
