# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# A wrong sea-split-lemmas for the oracle's own test
# (test/VC/lemma-split-oracle.test): runs sea-opt (argv[1]) on the other
# arguments, then breaks its output by the mode (argv[2]):
#   drop-requires-main / drop-requires-lemma: the asserts of the
#     applications' requires removed from main / from the lemma parts;
#   drop-ensures-main / drop-ensures-lemma: the assumes of the
#     applications' ensures removed;
#   drop-last-part: the manifest's last part removed (which=list);
#   crash-list: which=list ends as by SIGSEGV (status 245) after writing;
#   rests-swap:A:B: in main's rests_on (and each program's), part A -> B;
#   engine-set:A:E: the manifest gives part A the engine E;
#   rename-part:A: part A's program renamed @renamed;
#   swap:A:B: which=A writes part B and which=B part A;
#   lemmas-attr:L: every `sea.lemmas` of main is ["L"];
#   axioms-drop: the manifest lists no axiom (which=list: the top-level
#     `axioms` and those of main and its programs removed);
#   axioms-part: the manifest gives the axiom A a part (which=list);
#   lower-axioms-main: main's axioms lowered by sea-lower-lemmas (instances
#     made, the axioms erased: their triggers lost);
#   drop-axiom-apply-main:A: main's second application of the axiom A
#     removed (one instance fewer; the axioms each program applies stay).
# The asserts and assumes are found by the names of their locations
# (`apply.<L>.<k>.requires` / `.ensures`), which the split prints with
# --mlir-print-debuginfo.
import json
import os
import re
import subprocess
import sys

sea_opt, spec, args = sys.argv[1], sys.argv[2], sys.argv[3:]
mode, *ab = spec.split(":")
opt = [a for a in args if a.startswith("--sea-split-lemmas=")][0]
which = re.search(r"which=(\S+)", opt).group(1)
if mode == "swap" and which in ab:
    other = ab[1] if which == ab[0] else ab[0]
    args = [f"--sea-split-lemmas=which={other}" if a == opt else a for a in args]
code = subprocess.run([sea_opt] + args).returncode
if code != 0:
    sys.exit(code)
manifest = re.search(r"manifest=(\S+)", opt)
out = args[args.index("-o") + 1]
part = "main" if which == "main" else "lemma" if which.startswith("lemma.") else None


def drop(op, suffix):
    with open(out) as f:
        text = f.read()
    named = set(re.findall(r'^#(loc\d+) = loc\("[^"]*\.' + suffix + r'"', text, re.M))
    keep = [
        ln
        for ln in text.split("\n")
        if not (
            re.search(r"\bsea\.%s " % op, ln) and any(f"loc(#{n})" in ln for n in named)
        )
    ]
    with open(out, "w") as f:
        f.write("\n".join(keep))


kind, _, where = mode.rpartition("-")
if kind == "drop-requires" and where == part:
    drop("assert", "requires")
elif kind == "drop-ensures" and where == part:
    drop("assume", "ensures")
elif mode == "drop-last-part" and which == "list":
    with open(manifest.group(1)) as f:
        m = json.load(f)
    m["parts"] = m["parts"][:-1]
    with open(manifest.group(1), "w") as f:
        json.dump(m, f)
elif mode == "axioms-drop" and which == "list":
    with open(manifest.group(1)) as f:
        m = json.load(f)
    m.pop("axioms", None)
    for p in [m["parts"][0]] + m["parts"][0]["programs"]:
        p.pop("axioms", None)
    with open(manifest.group(1), "w") as f:
        json.dump(m, f)
elif mode == "axioms-part" and which == "list":
    with open(manifest.group(1)) as f:
        m = json.load(f)
    m["parts"].append(
        {
            "lemma": ab[0],
            "program": f"lemma.{ab[0]}",
            "rests_on": [],
            "role": f"lemma.{ab[0]}",
        }
    )
    with open(manifest.group(1), "w") as f:
        json.dump(m, f)
elif mode == "lower-axioms-main" and which == "main":
    code = subprocess.run(
        [
            sea_opt,
            "--mlir-print-debuginfo",
            "--sea-lower-lemmas",
            out,
            "-o",
            out + ".tmp",
        ]
    ).returncode
    if code == 0:
        os.replace(out + ".tmp", out)
elif mode == "drop-axiom-apply-main" and which == "main":
    with open(out) as f:
        lines = f.read().split("\n")
    hits = [i for i, ln in enumerate(lines) if f"sea.apply @{ab[0]}(" in ln]
    del lines[hits[1]]
    with open(out, "w") as f:
        f.write("\n".join(lines))
elif mode == "crash-list" and which == "list":
    sys.exit(245)
elif mode in ("rests-swap", "engine-set") and which == "list":
    with open(manifest.group(1)) as f:
        m = json.load(f)
    if mode == "rests-swap":
        for p in [m["parts"][0]] + m["parts"][0]["programs"]:
            p["rests_on"] = [ab[1] if r == ab[0] else r for r in p["rests_on"]]
    else:
        for p in m["parts"][1:]:
            if p["role"] == ab[0]:
                p["engine"] = ab[1]
    with open(manifest.group(1), "w") as f:
        json.dump(m, f)
elif (mode == "rename-part" and which == ab[0]) or (
    mode == "lemmas-attr" and which == "main"
):
    with open(out) as f:
        text = f.read()
    if mode == "rename-part":
        text = text.replace(f"@{ab[0]} ", "@renamed ")
    else:
        text = re.sub(r"sea\.lemmas = \[[^\]]*\]", f'sea.lemmas = ["{ab[0]}"]', text)
    with open(out, "w") as f:
        f.write(text)
sys.exit(code)
