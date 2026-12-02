# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
"""Prints the edges of an unrolled program by block names (Unroll.md,
"Names": a block's ids plus its context), one line per edge:

  edge: <ids>@<ctx> -> <ids>@<ctx>   (cut blocks: cut:<head>@<ctx>)

a line per block: block: <ids>@<ctx>, and one per site op: site:
<site>@<ctx>. Reads sea-opt's output (custom form) on stdin; SSA and ^bb
names are not used. --below=N: only names whose context entries are all
below N (the copies a bound of N also makes)."""

import re
import sys

below = None
for a in sys.argv[1:]:
    if a.startswith("--below="):
        below = int(a.split("=", 1)[1])


def keep(name):
    if below is None:
        return True
    ctx = name.rsplit("@", 1)[1].strip("[]")
    return all(int(x) < below for x in ctx.split(",") if x.strip())


sites = []

blocks = {}  # label -> name
succs = {}  # label -> [labels]
label = "bb0"
entry = True
for line in sys.stdin:
    m = re.match(r"\s*\^(bb\d+)[(:]", line)
    if m:
        label = m.group(1)
        continue
    if "sea.program" in line:
        label = "bb0"
        continue
    so = re.search(
        r"sea\.(nondet|mem\.nondet|struct\.nondet|memhavoc|alloca|malloc|"
        r"ptr\.nondet)\b[^\[]*(?:\[%[^\]]*\][^\[]*)?\[(\d+)\](?: ctx \[([^\]]*)\])?",
        line,
    )
    if so:
        sites.append(f"{so.group(2)}@[{so.group(3) or ''}]")
    t = re.match(r"\s*sea\.(br|cond_br|halt|unreachable)\b(.*)", line)
    if not t:
        continue
    rest = t.group(2)
    ids = re.search(r"sea\.block_ids = \[([^\]]*)\]", rest)
    ctx = re.search(r"sea\.block_ctx = \[([^\]]*)\]", rest)
    cut = re.search(r'sea\.unroll_cut = \{ctx = \[([^\]]*)\], head = "([^"]*)"\}', rest)
    if cut:
        name = f"cut:{cut.group(2)}@[{cut.group(1)}]"
    else:
        name = (
            (ids.group(1).replace('"', "") if ids else "?")
            + "@["
            + (ctx.group(1) if ctx else "")
            + "]"
        )
    blocks[label] = name
    attrs = rest.find("{")
    targets = rest[: attrs if attrs >= 0 else len(rest)]
    succs[label] = re.findall(r"\^(bb\d+)", targets)
for x in sites:
    if keep(x):
        print(f"site: {x}")
for b in blocks:
    if keep(blocks[b]):
        print(f"block: {blocks[b]}")
for b, ss in succs.items():
    for s in ss:
        if keep(blocks[b]) and keep(blocks.get(s, "?@[]")):
            print(f"edge: {blocks[b]} -> {blocks.get(s, '?')}")
