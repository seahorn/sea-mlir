#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""Mutations of the fact steps of arena logs (test/Expr/arena-lemmas.test;
docs/design/Arena.md, "P3b: the matching machine").

Usage: arena-mutate-facts.py <log> <mutation> [args]  (the log on stdout)

  diff-int      the first diff fact gets its constant + 1
  fact-bind     the first fact step binds its first node in register n1
  lemma-hint    the first fact step with a hint loses it (ne.diff cites no
                diff)
  e-hint        the first e step that cites a fact loses its hints: the
                leaf compare it decided is not decided
  e-wrong-hint  the last e step that cites facts cites those of the first
                one instead (facts about another leaf pair)
  forge-ne      the first ne fact is stated over (a, a)
  weaken <rules.json> <out.json>
                the rule file with cmp.congruence's last guard (ine)
                dropped, written to <out.json>, the log header's hash made
                its hash; the first ne fact restated by cmp.congruence over
                (a, a) right after it: the weakened program replays it, the
                lin class must reject it
  unprove <rules.json> <out.json>
                the rule file with cmp.cancel's obligation status unproved,
                written to <out.json> (the header's hash made its hash)
  stale <rules.json> <out.json>
                the rule file with cmp.cancel's obligation hash zeroed (its
                status kept), written to <out.json>, the header's hash made
                its hash
  premise <rules.json> <out.json> [noq]
                the rule file with a premise T-NE (assume, two nodes) and
                cmp.cancel assuming it of its inputs, written to <out.json>
                (the header's hash made its hash); each cmp.cancel fact
                lists the premise, and q lists them all (noq: q does not)
  premise-extra <rules.json> <out.json>
                as premise, but the first cmp.cancel fact also lists the
                premise over (b, a), which its program does not use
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

    def first(t, pred):
        for k, r in enumerate(recs):
            if r.get("t") == t and pred(r):
                return k, r
        raise SystemExit("mutate: no %s step for %s" % (t, what))

    def rewrite_rules(edit):
        src, dst = sys.argv[3], sys.argv[4]
        o = json.load(open(src))
        edit(o)
        data = (json.dumps(o, separators=(",", ":")) + "\n").encode()
        open(dst, "wb").write(data)
        recs[0]["rules"] = fnv(data)
        return o

    if what == "diff-int":
        _, r = first("f", lambda r: r["atom"] == "diff")
        r["ints"][0] = str(int(r["ints"][0]) + 1)
    elif what == "fact-bind":
        _, r = first("f", lambda r: len(r.get("bind", [])) >= 2)
        r["bind"][1] = r["bind"][0]
    elif what == "lemma-hint":
        _, r = first("f", lambda r: r["hints"])
        r["hints"] = []
    elif what == "e-hint":
        _, r = first("e", lambda r: r["hints"])
        r["hints"] = []
    elif what == "e-wrong-hint":
        cite = [r for r in recs if r.get("t") == "e" and r["hints"]]
        if len(cite) < 2 or cite[0]["hints"] == cite[-1]["hints"]:
            raise SystemExit("mutate: no two e steps that cite facts")
        cite[-1]["hints"] = cite[0]["hints"]
    elif what == "forge-ne":
        _, r = first("f", lambda r: r["atom"] == "ne")
        r["args"][1] = r["args"][0]
        r["bind"][1] = r["bind"][0]
    elif what == "weaken":

        def drop(o):
            for rule in o["rules"]:
                if rule["name"] == "cmp.congruence":
                    k = max(
                        i for i, ins in enumerate(rule["code"]) if ins["i"] == "ine"
                    )
                    del rule["code"][k]
                    return rule["id"]
            raise SystemExit("mutate: no cmp.congruence")

        o = rewrite_rules(drop)
        rid = next(r["id"] for r in o["rules"] if r["name"] == "cmp.congruence")
        k, r = first("f", lambda r: r["atom"] == "ne")
        a = r["args"][0]
        fid = 1 + max(q["id"] for q in recs if q.get("t") in ("e", "f"))
        recs.insert(
            k + 1,
            {
                "t": "f",
                "id": fid,
                "atom": "ne",
                "args": [a, a],
                "ints": [],
                "rule": "cmp.congruence",
                "rid": rid,
                "class": "lin",
                "bind": [a, a],
                "adv": [],
                "hints": [],
            },
        )
    elif what == "unprove":

        def unprove(o):
            for rule in o["rules"]:
                if rule["name"] == "cmp.cancel":
                    rule["obligation"]["status"] = "unproved"

        rewrite_rules(unprove)
    elif what == "stale":

        def stale(o):
            for rule in o["rules"]:
                if rule["name"] == "cmp.cancel":
                    rule["obligation"]["hash"] = "fnv1a64:" + "0" * 16

        rewrite_rules(stale)
    elif what in ("premise", "premise-extra"):

        def add(o):
            o["premises"].append(
                {
                    "name": "T-NE",
                    "kind": "assume",
                    "nodes": 2,
                    "statement": "a test premise: the two nodes differ",
                    "smt": "(not (= $0 $1))",
                }
            )
            for rule in o["rules"]:
                if rule["name"] == "cmp.cancel":
                    rule["code"].insert(
                        0,
                        {"i": "assume", "x": [], "premise": "T-NE", "refs": [0, 1]},
                    )

        rewrite_rules(add)
        uses = []
        for r in recs:
            if r.get("t") == "f" and r["rule"] == "cmp.cancel":
                r["assume"] = [["T-NE"] + r["args"]]
                uses.append(["T-NE"] + r["args"])
        if what == "premise-extra":
            _, r = first("f", lambda r: r["rule"] == "cmp.cancel")
            r["assume"].append(["T-NE"] + r["args"][::-1])
            uses.append(["T-NE"] + r["args"][::-1])
        if not (len(sys.argv) > 5 and sys.argv[5] == "noq"):
            recs[-1]["assume"] = uses
    else:
        raise SystemExit("mutate: unknown mutation %s" % what)
    for r in recs:
        print(json.dumps(r, separators=(",", ":")))


if __name__ == "__main__":
    main()
