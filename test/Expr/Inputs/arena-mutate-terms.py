# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""Hand mutations of an arena term file (docs/design/ArenaFormat.md) for
arena-terms.test: arena-mutate-terms.py <file> <mutation>, the mutated file
on stdout.

  root     the assert names another Boolean node of the file
  op       the first bvadd line becomes bvmul
  width    every bv8 becomes bv16 (still well sorted on the test's files)
  extra    the last assert is repeated
  missing  the assert lines are dropped
  range    a num line gets the value 2^w
  sig      a second app of select with another result sort
"""

import sys


def main(path, what):
    lines = open(path).read().split("\n")
    roots = [ln for ln in lines if ln.startswith("assert ")]
    if what == "root":
        root = roots[-1].split()[1]
        other = next(
            ln.split()[0]
            for ln in lines
            if " bool " in ln and ln.split()[0] != root and ln.split()[1] != "atom"
        )
        lines = [("assert " + other if ln == roots[-1] else ln) for ln in lines]
    elif what == "op":
        i = next(i for i, ln in enumerate(lines) if " bvadd " in ln)
        lines[i] = lines[i].replace(" bvadd ", " bvmul ")
    elif what == "width":
        lines = [ln.replace("bv8", "bv16") for ln in lines]
    elif what == "extra":
        lines.insert(len(lines) - 1, roots[-1])
    elif what == "missing":
        lines = [ln for ln in lines if not ln.startswith("assert ")]
    elif what == "range":
        i = next(i for i, ln in enumerate(lines) if " num bv8 " in ln)
        w = lines[i].split()
        lines[i] = " ".join(w[:3] + ["256"])
    elif what == "sig":
        i = next(i for i, ln in enumerate(lines) if ' app bv8 "select" ' in ln)
        w = lines[i].split()
        lines.insert(len(lines) - 1, " ".join(["9999", "app", "bool"] + w[3:]))
    else:
        sys.exit("unknown mutation " + what)
    sys.stdout.write("\n".join(lines))


if __name__ == "__main__":
    main(*sys.argv[1:])
