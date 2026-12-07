#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""arena-certify: checks an arena certificate log with the Lean checker or
the Python reference checker (utils/arena-check.py), under the interface of
arena-check.py. docs/design/Arena.md ("Checkers"). Run with --agent for the
guide."""

import argparse
import os
import subprocess
import sys
import tempfile
import time

AGENT = """arena-certify.py agent guide (plain, terse)

WHAT: checks the certificate log of an arena rewrite (docs/design/Arena.md,
"Checkers") with the arguments of utils/arena-check.py: a log, --input /
--output term files (or --unbound), logs that refer to their input by
reference included. Checkers:
  lean    sea-arena-elab (the log -> an elaborated log) then
          sea-arena-vcheck (the checker whose code carries the soundness
          theorem V.check_sound; every rule class verified), from the
          directory named by the environment variable SEA_ARENA_LEAN
  python  utils/arena-check.py (the reference checker; replays rule
          programs with --rules)
  both    the two, differential: the run fails if their verdicts differ
--checker=auto (default): lean when SEA_ARENA_LEAN is set, else python.
--checker=lean without SEA_ARENA_LEAN (or without the two binaries there)
is a usage error, never a silent fall-back.

WHY: one entry point for tools and tests: sea-terms --certify, lit (python
by default; lit's feature arena-lean runs both), gates.

TYPICAL:
  arena-certify.py run.log --input run.in.terms --output run.out.terms \\
      --rules run.rules.json
  SEA_ARENA_LEAN=<lean bin dir> arena-certify.py run.log --input ... \\
      --output ... --checker=both
  arena-certify.py run.log --unbound            # the log alone: partial

OPTIONS passed on: --allow-unchecked LABEL (both checkers; but the Lean
  elaborator refuses a step with no class, elab.unsupported, exit 2 from
  the wrapper, so in practice it is a python-only option); --rules,
  --no-programs (python only: the Lean checker does not replay rule
  programs; its classes are verified, so it needs no rule file: with
  --checker=lean the line `ignored: --rules` says so). --require-proved
  is python only: with lean or both it is a usage error.

OUTPUT (stdout, key: value):
  checker: lean|python|both
  <the checker's lines>        python: as arena-check.py prints them;
                               lean: sea-arena-vcheck's (both: prefixed
                               lean.); the checkers' own verdict lines
                               are replaced by:
  python.verdict: ok|partial|rejected
  lean.verdict: checked|partial|unbound|rejected
  ignored: <options>           (lean: python-only options given)
  time.python / time.lean: <seconds>
  verdict: ok|partial|rejected|differ
    ok: the output file is equivalent to the input file (python ok, lean
    checked); partial: unbound or unchecked steps (lean unbound / partial);
    differ: --checker=both and the two verdicts differ.
  error: [<kind>] ...          (as the checker prints it; lean.error: under
                               both)
EXIT: 0 ok or partial, 1 rejected or differ, 2 usage (or a checker's usage
  error / unreadable file).
"""

HERE = os.path.dirname(os.path.abspath(__file__))
PY_CHECK = os.path.join(HERE, "arena-check.py")
LEAN_ENV = "SEA_ARENA_LEAN"
LEAN_ELAB = "sea-arena-elab"
LEAN_VCHECK = "sea-arena-vcheck"

# a checker's verdict -> the common scale
NORMAL = {
    "ok": "ok",
    "checked": "ok",
    "partial": "partial",
    "unbound": "partial",
    "rejected": "rejected",
}


class Usage(Exception):
    pass


def lean_dir():
    """The Lean binaries' directory, or None if SEA_ARENA_LEAN is unset."""
    d = os.environ.get(LEAN_ENV, "")
    if not d:
        return None
    for exe in (LEAN_ELAB, LEAN_VCHECK):
        p = os.path.join(d, exe)
        if not (os.path.isfile(p) and os.access(p, os.X_OK)):
            raise Usage("%s=%s has no executable %s" % (LEAN_ENV, d, exe))
    return d


def split_verdict(text):
    """(the lines but the verdict line, the verdict or None)."""
    lines, verdict = [], None
    for line in text.splitlines():
        if line.startswith("verdict:"):
            verdict = line.split(":", 1)[1].strip()
        else:
            lines.append(line)
    return lines, verdict


def run_python(a):
    cmd = [sys.executable, PY_CHECK, a.log]
    if a.unbound:
        cmd.append("--unbound")
    if a.input:
        cmd += ["--input", a.input]
    if a.output:
        cmd += ["--output", a.output]
    for lbl in a.allow_unchecked:
        cmd += ["--allow-unchecked", lbl]
    if a.rules:
        cmd += ["--rules", a.rules]
    if a.no_programs:
        cmd.append("--no-programs")
    if a.require_proved:
        cmd.append("--require-proved")
    t0 = time.monotonic()
    r = subprocess.run(cmd, capture_output=True, text=True)
    secs = time.monotonic() - t0
    sys.stderr.write(r.stderr)
    lines, verdict = split_verdict(r.stdout)
    if r.returncode == 2 or verdict is None:
        raise Usage("arena-check.py exited %d without a verdict" % r.returncode)
    return lines, verdict, secs


def run_lean(a, d):
    files = []
    if a.input:
        files += ["--input", a.input]
    if a.output:
        files += ["--output", a.output]
    t0 = time.monotonic()
    with tempfile.TemporaryDirectory(prefix="arena-certify-") as tmp:
        elab = os.path.join(tmp, "log.elab")
        cmd = [os.path.join(d, LEAN_ELAB)]
        for lbl in a.allow_unchecked:
            cmd += ["--allow-unchecked", lbl]
        cmd += files + [a.log, "-o", elab]
        r = subprocess.run(cmd, capture_output=True, text=True)
        sys.stderr.write(r.stderr)
        if r.returncode != 0 or not os.path.exists(elab):
            # the elaborator rejects what it cannot explain (a d / e / x
            # step its replay refuses): the verdict is that rejection
            lines, verdict = split_verdict(r.stdout)
            if r.returncode == 2 or verdict != "rejected":
                why = next(
                    (x.strip() for x in r.stdout.splitlines() if "error:" in x), ""
                )
                raise Usage(
                    "%s exited %d (verdict %s)%s"
                    % (LEAN_ELAB, r.returncode, verdict, ": " + why if why else "")
                )
            return lines, verdict, time.monotonic() - t0
        cmd = [os.path.join(d, LEAN_VCHECK)]
        cmd += ["--unbound"] if a.unbound else files
        cmd.append(elab)
        r = subprocess.run(cmd, capture_output=True, text=True)
        sys.stderr.write(r.stderr)
    secs = time.monotonic() - t0
    lines, verdict = split_verdict(r.stdout)
    if r.returncode == 2 or verdict not in NORMAL:
        raise Usage("%s exited %d (verdict %s)" % (LEAN_VCHECK, r.returncode, verdict))
    return lines, verdict, secs


def main(argv=None):
    ap = argparse.ArgumentParser(
        description="Check an arena certificate log with the Lean or the "
        "Python checker (--agent: the guide)."
    )
    ap.add_argument("log", nargs="?")
    ap.add_argument("--input", help="the input term file")
    ap.add_argument("--output", help="the output term file")
    ap.add_argument("--unbound", action="store_true")
    ap.add_argument("--allow-unchecked", action="append", default=[], metavar="RULE")
    ap.add_argument("--rules", help="the rule file (python only)")
    ap.add_argument("--no-programs", action="store_true", help="python only")
    ap.add_argument("--require-proved", action="store_true", help="python only")
    ap.add_argument(
        "--checker", choices=("auto", "lean", "python", "both"), default="auto"
    )
    ap.add_argument("--agent", action="store_true")
    a = ap.parse_args(argv)
    if a.agent:
        print(AGENT, end="")
        return 0
    try:
        if not a.log or (not a.unbound and not (a.input and a.output)):
            raise Usage("a log and --input / --output (or --unbound)")
        checker = a.checker
        # the variable matters only when the Lean checker may run
        d = None if checker == "python" else lean_dir()
        if checker == "auto":
            checker = "lean" if d else "python"
        if checker in ("lean", "both") and not d:
            raise Usage(
                "--checker=%s needs %s (the Lean binaries)" % (checker, LEAN_ENV)
            )
        if checker in ("lean", "both") and a.require_proved:
            raise Usage("--require-proved is a python option (--checker=python)")
        print("checker: %s" % checker)
        verdicts = {}
        if checker in ("python", "both"):
            lines, v, secs = run_python(a)
            for x in lines:
                print(x)
            print("python.verdict: %s" % v)
            print("time.python: %.3f" % secs)
            verdicts["python"] = v
        if checker in ("lean", "both"):
            lines, v, secs = run_lean(a, d)
            pre = "lean." if checker == "both" else ""
            for x in lines:
                print(pre + x)
            if checker == "lean":
                ign = [
                    o
                    for o, on in (
                        ("--rules", a.rules),
                        ("--no-programs", a.no_programs),
                    )
                    if on
                ]
                if ign:
                    print("ignored: %s" % " ".join(ign))
            print("lean.verdict: %s" % v)
            print("time.lean: %.3f" % secs)
            verdicts["lean"] = v
    except Usage as e:
        sys.stdout.flush()
        print("arena-certify: %s" % e, file=sys.stderr)
        return 2
    common = {NORMAL[v] for v in verdicts.values()}
    verdict = common.pop() if len(common) == 1 else "differ"
    print("verdict: %s" % verdict)
    return 0 if verdict in ("ok", "partial") else 1


if __name__ == "__main__":
    sys.exit(main())
