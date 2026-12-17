#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""ORACLE: the split by lemma is exact (docs/design/LemmaJobs.md, section 3).

For each lemma module of the corpus and each of its programs P:

  - the module's verdict: `sea-vc --lower --program=P` on the module, one
    query, or `--split-asserts` when some lemma's engine is not the run's
    solver (one query refuses that, `lemma.engine-mismatch`);
  - the parts: `sea-opt --sea-split-lemmas` with `which=list manifest=`,
    then `which=main` and `which=lemma.<L>`; `main` run with
    `--program=P`, each lemma part once, under its manifest `engine`, else
    the run's solver.

The module's verdict must equal the parts' combined verdict: sat iff
main(P) is sat or some lemma part is sat, unsat iff main(P) and every
lemma part are unsat. Also checked on every part: a sat answer replays to
a failed assert with no validation mismatch, and the
`assume.lemma-obligations: lemmas=<n>` line names as many lemmas as the
part's manifest `rests_on` (no line when it is empty). Reported per
program, not compared with a run of its own: the program's property, main
(P) and the lemma parts reachable from P over `rests_on`; it implies the
module's verdict (property sat: module sat; module unsat: property
unsat), which is checked.

Corpus arguments are files; a file holding several modules is cut as lit
does: at `//--- <name>` lines (split-file; the `.mlir` members) or at
`// -----` lines. `<file>:<member>` takes one member (a split-file name or
a chunk index from 0). Modules without a `sea.lemma` or without a program
are listed as `skip` and are not counted.

Outcomes, one line per (module, program):

  lemma-split: <module> program=<P> module=sat parts=sat property=unsat ok
  lemma-split: <module> program=<P> module=sat parts=unsat DISAGREE ...
  lemma-split: <module> program=<P> module=unknown parts=unsat OPEN ...

then `lemma-split-oracle: modules=<m> programs=<p> parts=<q> agree=<a>
disagree=<d> open=<o> bad=<b> refused=<r> skip=<s>`. A disagreement
prints both verdicts and every part's. OPEN (an unknown, a timeout, an
error of a part or of the split while the module has a verdict, a crash,
an engine this sea-vc lacks) is never agreement; BAD is a failed part
check (replay, ledger, property). REFUSED: sea-vc refuses the module
(exit 1, an input outside its domain, e.g. a loop without `--unroll`);
listed with the parts' verdicts, not agreement, not an error. Exit 1 on
any DISAGREE, OPEN or BAD.

The lit tests (test/VC/lemma-split-oracle.test, -engines.test) run a
corpus of a few seconds. The whole corpus, every lemma module of the
tests (minutes: lemma-straddle-64 has no one-query answer within the
timeout and is OPEN, the reason to split; bf16.mlir is OPEN, its engine
refuses it; split-asserts-unroll-ctx.mlir needs --unroll and is REFUSED
here, the lit test runs it with --vc-arg=--unroll=3):

  utils/check-lemma-split.py --sea-bin build/bin $(git grep -l 'sea.lemma @' test)

Usage: check-lemma-split.py --sea-bin build/bin [-j 4] [--solver z3]
         [--timeout 60] [--vc-arg=--unroll=3 ...] [--keep DIR] FILE...
"""

import argparse
import concurrent.futures as cf
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import time

RESULT = re.compile(r"^result: (\S+)", re.M)
LEDGER = re.compile(r"^assume\.lemma-obligations: lemmas=(\d+)", re.M)
REPLAY = re.compile(r"^replay: (assert-failed)", re.M)
ASSERT_OP = re.compile(r"^replay: assert-op: .* name=(\S+)$", re.M)
VALIDATE = re.compile(r"^validate: .*mismatches=(\d+)", re.M)
KIND = re.compile(r"\[([a-z0-9]+(?:[.-][a-z0-9]+)+)\]")
SPLIT_FILE = re.compile(r"^//--- (\S+)\s*$", re.M)
CHUNK = re.compile(r"^// -----\s*$", re.M)
SOLVER_LINE = re.compile(r"^  (z3|yices|bitwuzla)(:?) ", re.M)


def modules_of(path):
    """(label, text) per module of a corpus argument (path[:member])."""
    member = None
    if not os.path.exists(path) and ":" in path:
        path, member = path.rsplit(":", 1)
    with open(path) as f:
        text = f.read()
    marks = list(SPLIT_FILE.finditer(text))
    if marks:
        mods = []
        for i, m in enumerate(marks):
            end = marks[i + 1].start() if i + 1 < len(marks) else len(text)
            if m.group(1).endswith(".mlir"):
                mods.append((m.group(1), text[m.end() : end]))
    elif CHUNK.search(text):
        mods = [(str(i), c) for i, c in enumerate(CHUNK.split(text))]
    else:
        mods = [(None, text)]
    if member is not None:
        mods = [(k, t) for k, t in mods if k == member]
        if not mods:
            sys.exit(f"check-lemma-split: {path}: no member {member}")
    return [(path if k is None else f"{path}:{k}", t) for k, t in mods]


def built_solvers(sea_vc):
    out = subprocess.run(
        [sea_vc, "--version"], capture_output=True, text=True, check=True
    ).stdout
    return {m.group(1) for m in SOLVER_LINE.finditer(out) if not m.group(2)}


class Run:
    """One tool run: its verdict and the facts the oracle checks."""

    def __init__(self, argv, timeout):
        self.argv = argv
        t0 = time.monotonic()
        try:
            p = subprocess.run(argv, capture_output=True, text=True, timeout=timeout)
            self.out, self.err, self.code = p.stdout, p.stderr, p.returncode
        except subprocess.TimeoutExpired:
            self.out, self.err, self.code = "", "", None
        self.wall = time.monotonic() - t0
        m = RESULT.findall(self.out)
        if self.code is None:
            self.verdict = "timeout"
        elif m and m[-1] in ("sat", "unsat"):
            self.verdict = m[-1]
        elif m:
            self.verdict = m[-1]
        else:
            k = KIND.findall(self.err)
            self.verdict = "error:" + (k[-1] if k else f"exit{self.code}")
        lines = LEDGER.findall(self.out)
        self.ledger = int(lines[-1]) if lines else 0
        self.ledger_lines = len(lines)

    def why(self):
        if self.verdict in ("sat", "unsat"):
            return self.verdict
        lines = self.err.strip().splitlines() or [""]
        errs = [ln for ln in lines if "error" in ln.lower()]
        tail = (errs or lines)[0].strip()[:200]
        return f"{self.verdict} ({tail})" if tail else self.verdict


def tool(args, name):
    return os.path.join(args.sea_bin, name)


def vc(args, path, extra, timeout_s):
    argv = [tool(args, "sea-vc"), path, "--lower"]
    argv += [f"--timeout={args.timeout}"] if args.timeout else []
    return Run(argv + list(args.vc_arg) + extra, timeout_s)


def split(args, src, which, out, manifest=None):
    argv = shlex.split(args.sea_opt) if args.sea_opt else [tool(args, "sea-opt")]
    argv += [src, "--mlir-print-debuginfo"]
    opt = f"which={which}" + (f" manifest={manifest}" if manifest else "")
    argv += [f"--sea-split-lemmas={opt}", "-o", out]
    return Run(argv, args.hard_timeout)


def part_checks(run, rests_on):
    """The per-part facts: a sat replays; the ledger names rests_on."""
    bad = []
    if run.verdict == "sat":
        v = VALIDATE.findall(run.out)
        if not REPLAY.search(run.out) or (v and int(v[-1]) != 0):
            bad.append("replay")
    if run.verdict in ("sat", "unsat"):
        if run.ledger != len(rests_on) or run.ledger_lines > 1:
            bad.append(f"ledger={run.ledger} rests_on={len(rests_on)}")
    return bad


def combine(verdicts):
    """Sat iff some is sat, unsat iff all are, else open."""
    if "sat" in verdicts:
        return "sat"
    if all(v == "unsat" for v in verdicts):
        return "unsat"
    return "open"


def reach(start, lemma_rests):
    seen, todo = [], list(start)
    while todo:
        r = todo.pop()
        if r not in seen:
            seen.append(r)
            todo += lemma_rests.get(r, [])
    return seen


def check_module(args, solvers, label, text, d):
    """Lines for one module and its counts."""
    src = os.path.join(d, "module.mlir")
    with open(src, "w") as f:
        f.write(text)
    if "sea.lemma @" not in text:
        return [f"lemma-split: {label} skip no lemma"], {"skip": 1}
    man = os.path.join(d, "manifest.json")
    r = split(args, src, "list", os.devnull, man)
    if r.code != 0:
        mod = vc(args, src, [], args.hard_timeout)
        if mod.verdict.startswith("error:"):
            msg = f"skip refused split={r.why()} module={mod.why()}"
            return [f"lemma-split: {label} {msg}"], {"skip": 1}
        line = f"lemma-split: {label} OPEN split={r.why()} module={mod.why()}"
        return [line], {"open": 1}
    with open(man) as f:
        manifest = json.load(f)
    main = manifest["parts"][0]
    lemmas = manifest["parts"][1:]
    if not main["programs"]:
        return [f"lemma-split: {label} skip no program"], {"skip": 1}
    solver = args.solver
    engines = {p["role"]: p.get("engine", solver) for p in lemmas}
    missing = sorted({e for e in engines.values() if e not in solvers})
    if missing:
        msg = "OPEN engine not built: " + ",".join(missing)
        return [f"lemma-split: {label} {msg}"], {"open": 1}
    mixed = any(e != solver for e in engines.values())

    counts = {"modules": 1, "parts": 1 + len(lemmas)}
    lines = []
    paths = {"main": os.path.join(d, "main.mlir")}
    for p in lemmas:
        paths[p["role"]] = os.path.join(d, p["role"] + ".mlir")
    for role, path in paths.items():
        r = split(args, src, role, path)
        if r.code != 0:
            lines.append(f"lemma-split: {label} OPEN split {role}: {r.why()}")
            counts["open"] = counts.get("open", 0) + 1
            return lines, counts

    solver_arg = [f"--solver={solver}"]
    part_runs = {}
    bad = []
    for p in lemmas:
        role = p["role"]
        r = vc(args, paths[role], [f"--solver={engines[role]}"], args.hard_timeout)
        part_runs[role] = r
        bad += [f"{role}: {b}" for b in part_checks(r, p["rests_on"])]
    lemma_rests = {p["role"]: p["rests_on"] for p in lemmas}

    for prog in main["programs"]:
        name = prog["name"]
        counts["programs"] = counts.get("programs", 0) + 1
        pa = [f"--program={name}"] + solver_arg
        mod = vc(
            args, src, pa + (["--split-asserts"] if mixed else []), args.hard_timeout
        )
        mr = vc(args, paths["main"], pa, args.hard_timeout)
        pbad = bad + [f"main: {b}" for b in part_checks(mr, prog["rests_on"])]
        parts = combine([mr.verdict] + [r.verdict for r in part_runs.values()])
        used = reach(prog["rests_on"], lemma_rests)
        prop = combine([mr.verdict] + [part_runs[u].verdict for u in used])
        if prop == "sat" and mod.verdict != "sat":
            pbad.append("property sat, module not sat")
        if mod.verdict == "unsat" and prop != "unsat":
            pbad.append("module unsat, property not unsat")
        how = " split-asserts" if mixed else ""
        head = (
            f"lemma-split: {label} program={name} module={mod.verdict}{how} "
            f"parts={parts} property={prop}"
        )
        detail = [f"  module: {mod.why()}", f"  main: {mr.why()}"] + [
            f"  {role}: {r.why()}"
            + (f" engine={engines[role]}" if role in engines else "")
            for role, r in part_runs.items()
        ]
        if mod.verdict.startswith("error:") and mod.code == 1:
            lines += [head + " REFUSED"] + detail
            counts["refused"] = counts.get("refused", 0) + 1
        elif mod.verdict not in ("sat", "unsat") or parts == "open":
            lines += [head + " OPEN"] + detail
            counts["open"] = counts.get("open", 0) + 1
        elif mod.verdict != parts:
            lines += [head + " DISAGREE"] + detail
            counts["disagree"] = counts.get("disagree", 0) + 1
        elif pbad:
            lines += [head + " BAD " + "; ".join(pbad)] + detail
            counts["bad"] = counts.get("bad", 0) + 1
        else:
            lines.append(head + " ok")
            counts["agree"] = counts.get("agree", 0) + 1
            if args.verbose:
                lines += detail
    return lines, counts


def main():
    ap = argparse.ArgumentParser(
        description=__doc__.split("\n\n")[0],
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    ap.add_argument("--sea-bin", required=True, help="directory of sea-opt, sea-vc")
    ap.add_argument(
        "--sea-opt",
        help="the split's command (default: sea-opt of --sea-bin); a test "
        "gives a mutant here to see the oracle fail",
    )
    ap.add_argument("-j", type=int, default=4, help="modules checked at once")
    ap.add_argument("--solver", default="z3", help="the run's solver (default z3)")
    ap.add_argument(
        "--timeout", type=int, default=60, help="sea-vc --timeout, s (0: none)"
    )
    ap.add_argument(
        "--vc-arg", action="append", default=[], help="extra sea-vc argument, every run"
    )
    ap.add_argument("--keep", help="keep the modules and parts under this directory")
    ap.add_argument("--verbose", action="store_true", help="every part's verdict")
    ap.add_argument("files", nargs="+", help="corpus: FILE or FILE:MEMBER")
    args = ap.parse_args()
    args.hard_timeout = 2 * args.timeout + 60 if args.timeout else None

    solvers = built_solvers(tool(args, "sea-vc"))
    if args.solver not in solvers:
        sys.exit(f"check-lemma-split: --solver={args.solver}: not built")
    mods = [m for f in args.files for m in modules_of(f)]
    root = args.keep or tempfile.mkdtemp(prefix="lemma-split-")
    t0 = time.monotonic()
    total = {}
    try:
        with cf.ThreadPoolExecutor(max_workers=args.j) as ex:
            futs = []
            for i, (label, text) in enumerate(mods):
                d = os.path.join(root, f"m{i}")
                os.makedirs(d, exist_ok=True)
                futs.append(ex.submit(check_module, args, solvers, label, text, d))
            for fut in futs:
                lines, counts = fut.result()
                print("\n".join(lines), flush=True)
                for k, v in counts.items():
                    total[k] = total.get(k, 0) + v
    finally:
        if not args.keep:
            shutil.rmtree(root, ignore_errors=True)
    keys = "modules programs parts agree disagree open bad refused skip".split()
    summary = " ".join(f"{k}={total.get(k, 0)}" for k in keys)
    print(f"lemma-split-oracle: {summary} wall={time.monotonic() - t0:.1f}")
    return 1 if any(total.get(k) for k in ("disagree", "open", "bad")) else 0


if __name__ == "__main__":
    sys.exit(main())
