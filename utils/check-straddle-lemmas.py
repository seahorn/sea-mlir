#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""The straddle gate of sea-instantiate-assumes: the lemma modules of
utils/gen-straddle-lemmas.py for every (w, L) of the checked table, at 64
bits, each checked by sea-vc --lower --split-asserts.

The table is entries of w = 1..8 bytes and loads of L = 1..16 bytes. It
must match kStraddleMaxEntry / kStraddleMaxLoad in
lib/Transforms/InstantiateAssumes.cpp: the pass labels a load outside it
`incomplete`, reason straddle-unchecked (docs/design/LoopWriteRules.md,
5.6). Not part of check-sea (minutes); the lit test checks a few pairs at
16 bits.

Output, one line per pair, then a summary:

  straddle: w=3 load=5 result=unsat wall=24.4 slowest=lemma.shift_3_5.ensures:12.6
  straddle: w=7 load=9 result=unknown wall=... open=lemma.shift_7_9.ensures:unknown
  straddle-gate: pairs=128 unsat=128 other=0 wall=...

A pair passes when sea-vc says result: unsat. Any other answer (sat,
unknown at --timeout, an error) is listed with the parts that did not
close; the exit status is then 1. Do not raise --timeout to make a pair
pass: an open pair is the answer, and its guides need work.

Usage: check-straddle-lemmas.py --sea-vc build/bin/sea-vc [-j 4]
         [--w 1-8] [--load 1-16] [--width 64] [--timeout 600] [--keep DIR]
"""

import argparse
import concurrent.futures as cf
import os
import re
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
GEN = os.path.join(HERE, "gen-straddle-lemmas.py")

PART = re.compile(r"^split-asserts\.part: .*?name=(\S+).*?result=(\S+)")
SOLVE = re.compile(r"solve-time=([0-9.]+)")


def span(text):
    lo, _, hi = text.partition("-")
    return range(int(lo), int(hi or lo) + 1)


def check(args, d, w, load):
    path = os.path.join(d, f"straddle_{w}_{load}.mlir")
    with open(path, "w") as f:
        subprocess.run(
            [
                sys.executable,
                GEN,
                f"--w={w}",
                f"--load={load}",
                f"--width={args.width}",
            ],
            stdout=f,
            check=True,
        )
    cmd = [args.sea_vc, path, "--lower", "--split-asserts"]
    if args.timeout:
        cmd.append(f"--timeout={args.timeout}")
    t0 = time.monotonic()
    r = subprocess.run(cmd, capture_output=True, text=True, check=False)
    wall = time.monotonic() - t0
    with open(path[:-5] + ".out", "w") as f:
        f.write(r.stdout + r.stderr)
    result = "error"
    slow = ("-", 0.0)
    opened = []
    for line in r.stdout.splitlines():
        if line.startswith("result: "):
            result = line.split()[1]
        m = PART.match(line)
        if not m:
            continue
        name, res = m.group(1), m.group(2)
        s = SOLVE.search(line)
        if s and float(s.group(1)) > slow[1]:
            slow = (name, float(s.group(1)))
        if res != "unsat":
            opened.append(f"{name}:{res}")
    return w, load, result, wall, slow, opened, r.returncode


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--sea-vc", required=True)
    ap.add_argument("-j", "--jobs", type=int, default=4)
    ap.add_argument("--w", default="1-8", help="entry widths, bytes")
    ap.add_argument("--load", default="1-16", help="load widths, bytes")
    ap.add_argument("--width", type=int, default=64)
    ap.add_argument(
        "--timeout", type=int, default=600, help="sea-vc --timeout per part, s"
    )
    ap.add_argument("--keep", help="write the modules and outputs here")
    args = ap.parse_args()
    pairs = [(w, l) for w in span(args.w) for l in span(args.load)]
    tmp = None
    d = args.keep
    if d:
        os.makedirs(d, exist_ok=True)
    else:
        tmp = tempfile.TemporaryDirectory()
        d = tmp.name
    t0 = time.monotonic()
    good = 0
    with cf.ThreadPoolExecutor(max_workers=max(1, args.jobs)) as ex:
        futs = [ex.submit(check, args, d, w, l) for w, l in pairs]
        rows = [f.result() for f in futs]
    for w, load, result, wall, slow, opened, rc in rows:
        ok = result == "unsat" and not opened and rc == 0
        good += ok
        line = (
            f"straddle: w={w} load={load} result={result} wall={wall:.1f} "
            f"slowest={slow[0]}:{slow[1]:.1f}"
        )
        if not ok:
            line += f" exit={rc} open={','.join(opened) or '-'}"
        print(line, flush=True)
    print(
        f"straddle-gate: pairs={len(rows)} unsat={good} other={len(rows) - good} "
        f"wall={time.monotonic() - t0:.1f}"
    )
    if tmp:
        tmp.cleanup()
    return 0 if good == len(rows) else 1


if __name__ == "__main__":
    sys.exit(main())
