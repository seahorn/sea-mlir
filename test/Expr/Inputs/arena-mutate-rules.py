#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""Mutations of arena logs written by the BV slice (test/Expr/arena-bv.test).

Usage: arena-mutate-rules.py <log> <mutation> [args]  (the log on stdout)

  class <c>     the first e step whose class starts with <c> gets a fresh
                atom of its sort as b (defined right before it), and no
                advice: the rule class must reject it (run the checker with
                --no-programs to see the class, not the program, reject it)
  bind          the first e step with two or more node registers binds its
                root in register n1
  adv           the first e step with advice gets advice + 1 in its first
                slot
  rid           the first e step with a rule id names the next rule
  forge-ite     a new e step before the first ite step: ite(c, t, e) = e by
                rule ite.false (false when c is true and t is not e)
  weaken <rules.json> <out.json>
                forge-ite, and the rule file with ite.false's test of c
                dropped written to <out.json>, the log header's hash made
                its hash: the weakened program replays the forged step, the
                rule class must reject it
"""

import json
import sys


def fnv(data):
    h = 0xCBF29CE484222325
    for c in data:
        h = ((h ^ c) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return "fnv1a64:%016x" % h


def main():
    path, what = sys.argv[1], sys.argv[2]
    recs = [json.loads(line) for line in open(path) if line.strip()]
    defs = {}

    def first(pred):
        for k, r in enumerate(recs):
            if r.get("t") == "e" and pred(r):
                return k, r
        raise SystemExit("mutate: no e step for %s" % what)

    if what == "class":
        want = sys.argv[3]
        k, r = first(lambda r: r.get("class", "").startswith(want))
        sort = next(q["sort"] for q in recs if q.get("t") == "d" and q["id"] == r["b"])
        fresh = 1 + max(q["id"] for q in recs if q.get("t") == "d")
        recs.insert(
            k,
            {
                "t": "d",
                "id": fresh,
                "op": "atom",
                "sort": sort,
                "text": "mut!",
                "args": [],
            },
        )
        r["b"] = fresh
        r["adv"] = []
    elif what == "bind":
        _, r = first(lambda r: len(r.get("bind", [])) >= 2)
        r["bind"][1] = r["bind"][0]
    elif what == "adv":
        _, r = first(lambda r: r.get("adv"))
        r["adv"][0] += 1
    elif what == "rid":
        _, r = first(lambda r: "rid" in r)
        r["rid"] += 1
    elif what in ("forge-ite", "weaken"):
        rules = json.load(open(sys.argv[3] if what == "weaken" else sys.argv[3]))
        rid = next(x["id"] for x in rules["rules"] if x["name"] == "ite.false")
        k, r = first(lambda r: r.get("rule", "").startswith(("bool.ite", "ite.")))
        for q in recs[:k]:
            if q.get("t") == "d":
                defs[q["id"]] = q
        a = r["a"]
        args = defs[a]["args"]
        last = max(q["id"] for q in recs if q.get("t") == "e")
        forged = {
            "t": "e",
            "id": last + 1,
            "a": a,
            "b": args[2],
            "rule": "ite.false",
            "rid": rid,
            "class": "bool",
            "bind": [a] + args,
            "adv": [],
            "hints": [],
        }
        recs.insert(k, forged)
        if what == "weaken":
            code = rules["rules"][rid]["code"]
            rules["rules"][rid]["code"] = [
                i for i in code if not (i["i"] == "op" and i.get("op") == "false")
            ]
            data = (json.dumps(rules, separators=(",", ":")) + "\n").encode()
            with open(sys.argv[4], "wb") as f:
                f.write(data)
            recs[0]["rules"] = fnv(data)
    else:
        raise SystemExit("mutate: unknown mutation %s" % what)
    out = "".join(json.dumps(r, separators=(",", ":")) + "\n" for r in recs)
    sys.stdout.write(out)


if __name__ == "__main__":
    main()
