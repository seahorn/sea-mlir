#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
"""Exhaustive check of the i1 normal forms (docs/design/FactFolds.md, K8).

Generates every case of the rows that rewrite to something other than a
constant or the operand (which `check-semantics.py --fold` checks):

  - `icmp P v, K` with v an i1 x, `zext x` or `sext x`, at widths 1, 2, 3
    and 8, K among the edge constants of the width, on either side, and the
    negation `xor (icmp ..), true` of each;
  - `xor (icmp P a, b), true` -> the inverse comparison, for every
    predicate at widths 1, 2 and 3.

Runs `sea-opt --sea-normalize-bool` (and `--canonicalize`) on each program
and compares, for every input (x in {0, 1}; every pair a, b), the values of
the strong prints in sea-run's runs of the original and the rewritten
program. Also checks that the rewrites happened: no icmp of a wider value
and no xor of a comparison remain. Exit 1 on a difference.
"""

import argparse
import itertools
import os
import re
import subprocess
import sys
import tempfile

PREDS = "eq ne slt sle sgt sge ult ule ugt uge".split()


def consts(w):
    ks = {0, 1, 2, (1 << w) - 1, (1 << w) - 2, 1 << (w - 1), (1 << (w - 1)) - 1}
    return sorted(k for k in ks if 0 <= k < (1 << w))


def bool_program():
    lines = [
        "sea.program @bool {",
        "  %tt = sea.const true",
        '  %x = sea.nondet "x" [0] : i1',
    ]
    n = 0
    for w in (1, 2, 3, 8):
        for ext in ["none"] if w == 1 else ["zext", "sext"]:
            v = "%x"
            if ext != "none":
                v = f"%e{ext}{w}"
                lines.append(f"  {v} = sea.{ext} %x : i1 to i{w}")
            for p in PREDS:
                for k in consts(w):
                    for side in "LR":
                        lines.append(f"  %k{n} = sea.const {k} : i{w}")
                        a, b = (v, f"%k{n}") if side == "R" else (f"%k{n}", v)
                        lines.append(f"  %r{n} = sea.icmp {p}, {a}, {b} : i{w}")
                        lines.append(f"  %n{n} = sea.xor %r{n}, %tt : i1")
                        lines.append(f'  sea.print "c{n}" %r{n} : i1')
                        lines.append(f'  sea.print "n{n}" %n{n} : i1')
                        n += 1
    lines += ["  sea.halt", "}"]
    return "\n".join(lines) + "\n", n


def inverse_program(w):
    lines = [
        f"sea.program @inv{w} {{",
        "  %tt = sea.const true",
        f'  %a = sea.nondet "a" [1] : i{w}',
        f'  %b = sea.nondet "b" [2] : i{w}',
    ]
    for j, p in enumerate(PREDS):
        lines.append(f"  %c{j} = sea.icmp {p}, %a, %b : i{w}")
        lines.append(f"  %n{j} = sea.xor %c{j}, %tt : i1")
        lines.append(f'  sea.print "n{j}" %n{j} : i1')
    lines += ["  sea.halt", "}"]
    return "\n".join(lines) + "\n"


def run(cmd):
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit(f"failed: {' '.join(cmd)}\n{r.stderr}")
    return r.stdout


def prints(sea_run, path, inputs):
    out = run([sea_run, path] + [f"--input={s}={v}" for s, v in inputs])
    return dict(re.findall(r"^print: (\S+) = (\S+)$", out, re.M))


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--sea-bin", required=True, help="directory of sea-opt, sea-run")
    args = ap.parse_args()
    sea_opt = os.path.join(args.sea_bin, "sea-opt")
    sea_run = os.path.join(args.sea_bin, "sea-run")
    progs = []  # (name, text, inputs)
    text, nbool = bool_program()
    progs.append(("bool", text, [[(0, x)] for x in (0, 1)]))
    for w in (1, 2, 3):
        vals = range(1 << w)
        progs.append(
            (
                f"inv{w}",
                inverse_program(w),
                [[(1, a), (2, b)] for a, b in itertools.product(vals, vals)],
            )
        )
    runs = 0
    bad = 0
    with tempfile.TemporaryDirectory() as tmp:
        for name, text, inputs in progs:
            src = os.path.join(tmp, name + ".mlir")
            with open(src, "w") as f:
                f.write(text)
            for passes in (["--sea-normalize-bool"], ["--canonicalize"]):
                dst = os.path.join(tmp, name + passes[0] + ".mlir")
                with open(dst, "w") as f:
                    f.write(run([sea_opt, src] + passes))
                body = open(dst).read()
                # the rewrites happened: no icmp of a wider value, no xor
                # of a comparison (the inverse programs have no other xor)
                wide = re.findall(r"sea\.icmp .*: i(\d+)$", body, re.M)
                if any(x != "1" for x in wide) and name == "bool":
                    print(f"{name} {passes[0]}: an icmp of a wider value remains")
                    bad += 1
                if name.startswith("inv") and "sea.xor" in body:
                    print(f"{name} {passes[0]}: a negated comparison remains")
                    bad += 1
                for inp in inputs:
                    want = prints(sea_run, src, inp)
                    got = prints(sea_run, dst, inp)
                    runs += 2
                    if want != got or not want:
                        diff = {
                            k: (want.get(k), got.get(k))
                            for k in want.keys() | got.keys()
                            if want.get(k) != got.get(k)
                        }
                        print(
                            f"{name} {passes[0]} input {inp}: {sorted(diff.items())[:5]}"
                        )
                        bad += 1
    ncases = 2 * nbool + 3 * len(PREDS)
    print(f"checked {ncases} cases, {runs} runs, {bad} differences")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
