# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""Reads a term file with the checker's reader (utils/arena-check.py,
read_terms) and writes it back from what it read:
arena-terms-roundtrip.py <arena-check.py> <file>. The output equals a file
the arena wrote (one space between tokens, no comments)."""

import importlib.util
import sys


def name(text):
    out = []
    for b in text.encode("utf-8", "surrogateescape"):
        c = chr(b)
        if c in '"\\':
            out.append("\\" + c)
        elif 0x20 <= b <= 0x7E:
            out.append(c)
        else:
            out.append("\\x%02x" % b)
    return '"' + "".join(out) + '"'


def main(checker, path):
    spec = importlib.util.spec_from_file_location("arena_check", checker)
    ac = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(ac)
    with open(path, "rb") as f:
        steps, roots = ac.read_terms(f.read(), path, {})
    print("sea-terms 1")
    for s in steps:
        w = [str(s.id), "app" if s.opaque else s.op, s.sort]
        if s.opaque or s.op == "atom":
            w.append(name(s.text))
        elif s.op == "num":
            w.append(str(s.val))
        elif s.op == "extract":
            w += [str(s.hi), str(s.lo)]
        w += [str(a) for a in s.args]
        print(" ".join(w))
    for r in roots:
        print("assert %d" % r)


if __name__ == "__main__":
    main(*sys.argv[1:])
