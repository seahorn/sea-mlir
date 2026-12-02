#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""Hand mutations of an arena log (test/Expr/arena-check.test).

Usage: arena-mutate.py <log> <mutation>  (the mutated log on stdout)
       arena-mutate.py <dump> dump-<mutation>  (a mutated SMT-LIB dump)

The log is the `merge` scenario of `sea-arena-test emit`: one e step (an
eval fold of -1 + 2 to 1) whose patches make users structurally equal, the
merges of a hashcons pass (x steps naming their survivor, `into`), then
plain kills, then q. Each mutation is one edit that a sound checker must
reject for one reason, or (cong-ok, merge-top-down) accept:

  wrong-e        the e step's b is a new numeral 7: not the value of a
  ref-after-x    a new d step, before q, takes a killed node as argument
  q-mismatch     q's first output root is its third (Boolean, not equal
                 to the first input root)
  q-in-root      q's first root pair is its third (equal by the log, so
                 the pairs check; the roots no longer name the input query)
  redefine       a second d step for the id of the atom x (as a numeral)
  merge-not-cong the e step is dropped: a merge it caused names a
                 survivor that is not equal by the log
  merge-top-down the merges in reverse order (users before arguments):
                 each pair is still congruent, so accepted
  x-used         the first merge of a used node loses its `into`: a kill
                 of a used node
  x-twice        the last x step again
  q-dead         an x of q's last output root (unused) before q
  after-q        a d step after q
  fact-future    the e step's hint is a later fact id
  rule-noparam the e step's rule is ac.x (class ac without its operator)
  bad-width      before q: a bvadd of sort bv4 over two bv8 numerals
  cong-ok        after the e step: a new node ~1 and an e by `cong` that
                 says it equals ~(-1 + 2) (true by congruence; the new node
                 is unused, so the patch moves nothing)
  cong-bad       the same e by `cong` against ~y (not a consequence)
  opaque-sort    before q: f(x) of sort bv8 and f(x) of sort bv16 (foreign
                 f: two function symbols, not congruent) and an e step
                 by congruence that equates them
  version-bool   the header's version is true (not the integer 1)
  val-bool       the first numeral's val is true (not a string or integer)
  unknown-sort   before q: a bvnot of the unknown sort ? (only atoms and
                 foreign operators may have it)
  dump-in        (on a dump) the numeral 2 becomes 3
  dump-hex       (on a dump) the numeral #x02 becomes #x (no digits)
  dump-bin       (on a dump) the numeral #x02 becomes #b2 (a bad digit)
"""

import json
import sys


def main():
    path, what = sys.argv[1], sys.argv[2]
    text = open(path).read()
    if what.startswith("dump-"):
        new = {"dump-in": "#x03", "dump-hex": "#x", "dump-bin": "#b2"}[what]
        assert "#x02" in text
        sys.stdout.write(text.replace("#x02", new, 1))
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
        recs[iq]["out"][0] = recs[iq]["out"][2]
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
        ] + [
            {
                "t": "e",
                "id": max(r["id"] for r in recs if r["t"] == "e") + 100,
                "a": fresh,
                "b": fresh + 1,
                "rule": "cong",
                "hints": [],
            }
        ]
    elif what == "merge-not-cong":
        del recs[ie]
    elif what == "merge-top-down":
        ix = [i for i, r in enumerate(recs) if r["t"] == "x" and "into" in r]
        assert len(ix) >= 2 and ix == list(range(ix[0], ix[-1] + 1))
        recs[ix[0] : ix[-1] + 1] = reversed(recs[ix[0] : ix[-1] + 1])
    elif what == "x-used":
        used = {a for r in nodes.values() for a in r["args"]}
        x = next(r for r in recs if r["t"] == "x" and "into" in r and r["id"] in used)
        del x["into"]
    elif what == "x-twice":
        recs.insert(iq, dict(recs[iq - 1]))
        assert recs[iq]["t"] == "x"
    elif what == "q-dead":
        recs.insert(iq, {"t": "x", "id": recs[iq]["out"][-1]})
    elif what == "after-q":
        recs.append(
            {"t": "d", "id": fresh, "op": "num", "sort": "bv8", "val": "0", "args": []}
        )
    elif what == "version-bool":
        recs[0]["version"] = True
    elif what == "val-bool":
        next(r for r in recs if r["t"] == "d" and r["op"] == "num")["val"] = True
    elif what == "unknown-sort":
        recs.insert(
            iq, {"t": "d", "id": fresh, "op": "bvnot", "sort": "?", "args": [atom["x"]]}
        )
    elif what == "fact-future":
        e["hints"] = [e["id"] + 1]
    elif what == "rule-noparam":
        e["rule"] = "ac.x"
    elif what == "bad-width":
        recs[iq:iq] = [
            {"t": "d", "id": fresh, "op": "num", "sort": "bv8", "val": "1", "args": []},
            {
                "t": "d",
                "id": fresh + 1,
                "op": "num",
                "sort": "bv8",
                "val": "2",
                "args": [],
            },
            {
                "t": "d",
                "id": fresh + 2,
                "op": "bvadd",
                "sort": "bv4",
                "args": [fresh, fresh + 1],
            },
        ]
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
