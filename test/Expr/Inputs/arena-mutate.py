#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""Hand mutations of an arena log (test/Expr/arena-check.test).

Usage: arena-mutate.py <log> <mutation>  (the mutated log on stdout)
       arena-mutate.py <dump> dump-<mutation>  (a mutated SMT-LIB dump)

The log is the `merge` scenario of `sea-arena-test emit`: one e step (an
eval fold of -1 + 2 to 1) whose patches make users merge (x steps of used
nodes), then plain kills, then q. Each mutation is one edit that a sound
checker must reject for one reason, or (cong-ok) accept:

  wrong-e        the e step's b is a new numeral 7: not the value of a
  ref-after-x    a new d step, before q, takes a killed node as argument
  q-mismatch     q's first output root is the atom y
  q-in-root      q's first root pair is its third (equal by the log, so
                 the pairs check; the roots no longer name the input query)
  redefine       a second d step for the id of the atom x (as a numeral)
  merge-not-cong the e step is dropped: the merges it caused are x steps
                 of used nodes with no equal live node
  cong-ok        after the e step: a new node ~1 and an e by `cong` that
                 says it equals ~(-1 + 2) (true by congruence; the new node
                 is unused, so the patch moves nothing)
  cong-bad       the same e by `cong` against ~y (not a consequence)
  opaque-sort    before q: f(x) of sort bv8 and f(x) of sort bv16 (foreign
                 f): congruent, so equal, of different sorts
  dump-in        (on a dump) the numeral 2 becomes 3
"""

import json
import sys


def main():
    path, what = sys.argv[1], sys.argv[2]
    text = open(path).read()
    if what.startswith("dump-"):
        assert what == "dump-in" and "#x02" in text
        sys.stdout.write(text.replace("#x02", "#x03", 1))
        return
    recs = [json.loads(l) for l in text.splitlines() if l.strip()]
    nodes = {r["id"]: r for r in recs if r["t"] == "d"}
    fresh = max(nodes) + 100
    ie = next(i for i, r in enumerate(recs) if r["t"] == "e")
    e = recs[ie]
    killed = [r["id"] for r in recs if r["t"] == "x"]
    iq = next(i for i, r in enumerate(recs) if r["t"] == "q")
    atom = {r["text"]: r["id"] for r in nodes.values() if r["op"] == "atom"}
    # the user of a in the merge: u = ~a
    u = next(
        r["id"] for r in nodes.values() if r["op"] == "bvnot" and r["args"] == [e["a"]]
    )
    if what == "wrong-e":
        seven = {
            "t": "d",
            "id": fresh,
            "op": "num",
            "sort": "bv8",
            "val": "7",
            "args": [],
        }
        e["b"] = fresh
        recs.insert(ie, seven)
    elif what == "ref-after-x":
        recs.insert(
            iq,
            {"t": "d", "id": fresh, "op": "bvnot", "sort": "bv8", "args": [killed[-1]]},
        )
    elif what == "q-mismatch":
        recs[iq]["out"][0] = atom["y"]
    elif what == "q-in-root":
        q = recs[iq]
        q["in"][0], q["out"][0] = q["in"][2], q["out"][2]
    elif what == "redefine":
        ix = next(i for i, r in enumerate(recs) if r.get("id") == atom["x"])
        recs.insert(
            ix + 1,
            {
                "t": "d",
                "id": atom["x"],
                "op": "num",
                "sort": "bv8",
                "val": "0",
                "args": [],
            },
        )
    elif what == "opaque-sort":
        recs[iq:iq] = [
            {
                "t": "d",
                "id": fresh + i,
                "op": "f",
                "opaque": True,
                "sort": srt,
                "args": [atom["x"]],
            }
            for i, srt in enumerate(("bv8", "bv16"))
        ]
    elif what == "merge-not-cong":
        del recs[ie]
    elif what in ("cong-ok", "cong-bad"):
        arg = e["b"] if what == "cong-ok" else atom["y"]
        recs[ie + 1 : ie + 1] = [
            {"t": "d", "id": fresh, "op": "bvnot", "sort": "bv8", "args": [arg]},
            {
                "t": "e",
                "id": e["id"] + 100,
                "a": fresh,
                "b": u,
                "rule": "cong",
                "hints": [e["id"]],
            },
        ]
    else:
        sys.exit("unknown mutation " + what)
    for r in recs:
        print(json.dumps(r, separators=(",", ":")))


main()
