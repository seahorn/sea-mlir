#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""The SMT-LIB -> Expr converter against z3: for each input with declarations
and one assert, sea-terms --out-smt2 writes the converted query, and z3
must prove the two asserted formulas equal (unsat of their distinct).
Prints `equiv: <file> unsat` (or the z3 answer)."""

import subprocess
import sys


def assert_body(text):
    """The argument of the one (assert ...) of text."""
    at = text.index("(assert")
    i = at + len("(assert")
    depth = 1
    for j in range(i, len(text)):
        c = text[j]
        if c == "(":
            depth += 1
        elif c == ")":
            depth -= 1
            if depth == 0:
                return text[i:j].strip()
    raise SystemExit("no complete assert in the text")


def main():
    sea_terms, z3 = sys.argv[1:3]
    for path in sys.argv[3:]:
        check(sea_terms, z3, path)


def check(sea_terms, z3, path):
    src = open(path).read()
    conv = subprocess.run(
        [sea_terms, path, "--out-smt2=-"], capture_output=True, text=True, check=True
    ).stdout
    decls = [ln for ln in src.splitlines() if ln.startswith("(declare-fun")]
    query = "\n".join(decls) + "\n(assert (distinct %s %s))\n(check-sat)\n" % (
        assert_body(src),
        assert_body(conv),
    )
    out = subprocess.run(
        [z3, "-in"], input=query, capture_output=True, text=True
    ).stdout.strip()
    print("equiv: %s %s" % (path.rsplit("/", 1)[-1], out))


if __name__ == "__main__":
    main()
