#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""Drops one guard of a rule program in an arena rule file
(test/Expr/arena-obligations.test): the rule's obligation must then fail.

Usage: arena-mutate-obligations.py <rules.json> <rule> <instruction> [k]
  the k-th (default: last) instruction <instruction> of the program of
  rule <rule> (a name: its first program; a number: the rule id) is
  dropped; the rule file goes to stdout
"""

import json
import sys


def main():
    path, name, instr = sys.argv[1], sys.argv[2], sys.argv[3]
    k = int(sys.argv[4]) if len(sys.argv) > 4 else -1
    o = json.load(open(path))
    rule = next(
        r
        for r in o["rules"]
        if "code" in r and (r["name"] == name or str(r["id"]) == name)
    )
    at = [i for i, ins in enumerate(rule["code"]) if ins["i"] == instr]
    if not at:
        raise SystemExit("mutate: %s has no %s" % (name, instr))
    del rule["code"][at[k]]
    print(json.dumps(o, separators=(",", ":")))


if __name__ == "__main__":
    main()
