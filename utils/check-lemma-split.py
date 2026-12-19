#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""ORACLE: the split by lemma is exact (docs/design/LemmaJobs.md, section 3).

For each lemma module of the corpus and each of its programs P:

  - the module: `sea-vc --lower --program=P` on the module, one query
    (not when some lemma's engine is not the run's solver: one query
    refuses that, `lemma.engine-mismatch`), and `--split-asserts` with
    `--split-asserts-dir` (always);
  - the parts: `sea-opt --sea-split-lemmas` with `which=list manifest=`,
    then `which=main` and `which=lemma.<L>`; `main` run with
    `--program=P`, each lemma part once with `--program=lemma.<L>`,
    under the lemma's `engine` in the module, else the run's solver.

Limit: unsat parts are compared by verdict only, so a vacuous part (an
assume false added) of a valid lemma, or of main of a safe program, is
not seen (LemmaJobs.md, section 7). A timeout kills the run's process
group (a --split-asserts run's parts too).

Checked, per program:

  - per part: each part's verdict equals the disjunction of the verdicts
    of its asserts in the module's `--split-asserts` run. Each part of
    that run checks one assert, the asserts before it on a path assumed;
    an obligation branch is an execution of its own, so the first failing
    assert of a failing run is a sat part, and the disjunction over a
    branch is the branch's verdict. An assert belongs to part `lemma.<L>`
    when its part file (in the run's directory) has `sea.lemma = "<L>"`
    on its one `sea.assert` (sea-lower-lemmas tags every assert of L's
    branch), else to `main`. An assert the lowering removed before the
    split (`folded=split`) has no file and holds: it changes no
    disjunction. A module assert whose lemma has no part is DISAGREE;
  - the module: each module run's verdict (one query, `--split-asserts`)
    equals the parts' combined verdict: sat iff main(P) or some lemma
    part is sat, unsat iff all are unsat. Without the one query (mixed
    engines) this is a cross-check of two split mechanisms
    (`--split-asserts` against `sea-split-lemmas`), not against a
    reference. Exception: a module run whose unsat its axiom consistency
    check calls `vacuous-with-axioms` (the instances leave no execution)
    may face sat parts: VACUOUS-AXIOMS, below (with axiom instances
    local assumes it no longer arises: LemmaJobs.md, section 3);
  - the manifest and the parts' `sea.lemmas`, before any solver run,
    against the module as sea-opt prints it (no split pass; `Facts`):
    a part per lemma, `lemma` / `program` matching the role, every
    program in main, each `rests_on` the set of lemmas its program or
    lemma applies directly (main: their union), each `engine` the
    lemma's (absent for absent); `sea.lemmas` of each program of main
    the lemmas it applies, of `lemma.<L>` L and the lemmas L applies;
  - axioms (`sea.lemma @A axiom`; LemmaJobs.md, section 3) have no part: the
    manifest's top-level `axioms` lists exactly the module's axioms, and
    `main` and each of its programs list the axioms they apply (the
    application is an instance, not a `rests_on` entry); `main` keeps
    every axiom of the module and each program's applications of axioms
    (the part's run instantiates and lowers them as the module's run
    does), no theorem and no `sea.axioms`; a lemma part keeps no axiom
    (no obligation has an instance); `lemmas` counts the theorems only. A
    module with a sea.fp math op runs sea-vc with `--fp-math=uf` (unless
    --vc-arg sets --fp-math). main's axiom ledger (`assume.uf-axiom:`,
    `uf.instances:`, `uf.axiom:` lines) is the one query's for the same
    program (not with mixed engines: no one query);
  - on every part: a sat answer replays (a `replay: assert-failed` line
    and a `validate:` line with no mismatch), and the
    `assume.lemma-obligations: lemmas=<n>` line names as many lemmas as
    the part's manifest `rests_on` (no line when it is empty);
  - the program's property, main(P) and the lemma parts reachable from P
    over `rests_on`, is reported, and checked to imply the one-query
    verdict (property sat: module sat; module unsat: property unsat).

A verdict is sat or unsat with exit status 0 only: a `result: sat` with
another status is `sat:exit<n>`, no answer.

Corpus arguments are files; a file holding several modules is cut as lit
does: at `//--- <name>` lines (split-file; the `.mlir` members) or at
`// -----` lines. `<file>:<member>` takes one member (a split-file name or
a chunk index from 0). Modules without a `sea.lemma` op (at the start of
a line: a test that only prints one is no module) or without a program
are listed as `skip` and are not counted.

Outcomes, one line per (module, program):

  lemma-split: <module> program=<P> module=sat parts=sat property=unsat ok
  lemma-split: <module> program=<P> module=sat parts=unsat DISAGREE ...
  lemma-split: <module> program=<P> module=unknown parts=unsat OPEN ...
  lemma-split: <module> program=<P> module=unsat parts=sat VACUOUS-AXIOMS ...

then `lemma-split-oracle: modules=<m> programs=<p> parts=<q> agree=<a>
disagree=<d> open=<o> vacuous=<v> bad=<b> refused=<r> skip=<s>`. A disagreement
names the part (or the module run) and prints every verdict. OPEN: some
run has no answer (an unknown, a timeout, an error, a crash, a sat with
a non-zero status, an engine this sea-vc lacks), of a part, of an
assert of `--split-asserts` or of the module, even when another part is
sat; a split that fails, unless REFUSED. It is never agreement; an OPEN
line also names the program's failed part checks (` bad: ...`). BAD: a
failed part check (replay, ledger, axiom ledger, property) or manifest
check. VACUOUS-AXIOMS: every run answers, no part check fails, and the
only mismatches are module runs that are unsat with the line
`uf.axioms-consistency: vacuous-with-axioms` against sat parts (the
property check is skipped for such a one query); it names those runs
and the sat parts. The split is the more precise side there: a lemma
part has no instance, and its sat is a counterexample to the lemma (the
class came from instances encoded as global conjuncts; with local
instances it no longer arises, LemmaJobs.md, section 3). A
`--split-asserts` module run prints no such line (its parts check
themselves), so its mismatch stays DISAGREE. REFUSED: every module run
of the program exits 1
before any `result:` line, with no bug kind in its output
(`*.postcondition`, `smt.z3-internal`: docs/agents/sea-vc/status.md,
"Which are bugs"), and every part answers or is refused so (a run that
printed a result and then failed is OPEN, e.g. a `--split-asserts` part
that its engine refuses); or the split exits 1 and
`sea-vc --program=P` on the module is refused so for every program P of
the text. A split status other than 0 or 1 is OPEN. Listed with the
parts' verdicts, not agreement, not an error. Exit 1 on any DISAGREE,
OPEN, VACUOUS-AXIOMS or BAD.

`--expect FILE` lists the outcomes that are expected (class
Expectation): OPEN per program, with its runs without an answer and their
verdicts, VACUOUS-AXIOMS per program, with the runs it names, and REFUSED
per module, with its refused programs and their
refusal kinds. One that occurs exactly as listed counts as `expected` (an
OPEN no longer as `open`, a VACUOUS-AXIOMS as `vacuous`); a listed outcome that differs in any way (it
agrees now, another run, verdict, refused program or kind, a failed part
check, a DISAGREE) or that the corpus no
longer has is STALE; a REFUSED module without an entry is UNLISTED; both
exit 1. DISAGREE and BAD cannot be listed; verdicts and kinds are exact
strings. The summary then ends `expected=<e> stale=<s> unlisted=<u>`.

The lit tests (test/VC/lemma-split-oracle.test, -engines.test,
lemma-split-expect.test) run a corpus of a few seconds. The gate is the
whole corpus, every lemma module of the tests, with its expectations
(`just lemma-split-gate [build]`, about 2 minutes at -j 4; LemmaJobs.md,
section 7, lists the outcomes):

  utils/check-lemma-split.py --sea-bin build/bin -j 4 \\
    --expect test/VC/lemma-split-gate.expected $(git grep -l 'sea.lemma @' -- test)

Its expected OPENs are lemma-straddle-64 (no one-query answer within the
timeout, the reason to split), bf16.mlir (its engine refuses it),
lemma-split-order.mlir's program hard (its factoring assert has no answer
under --split-asserts) and seven axiom modules whose every run has the same
non-answer (status 10, status 4, a loop without --unroll); its expected
REFUSED modules are the verifier tests, split-lemmas.mlir
(call.undefined), split-asserts-unroll-ctx.mlir, which needs --unroll
(the lit test runs it with --vc-arg=--unroll=3), and the axiom and UF
refusals (lemma.uf, lemma.axiom-no-uf, lemma.trigger-requires,
uf-instantiate.region); skipped,
among others, install-scripts.test, which only prints a lemma.

Usage: check-lemma-split.py --sea-bin build/bin [-j 4] [--solver z3]
         [--timeout 60] [--vc-arg=--unroll=3 ...] [--expect FILE]
         [--keep DIR] FILE...
"""

import argparse
import concurrent.futures as cf
import json
import os
import re
import shlex
import shutil
import signal
import subprocess
import sys
import tempfile
import time

RESULT = re.compile(r"^result: (\S+)", re.M)
LEDGER = re.compile(r"^assume\.lemma-obligations: lemmas=(\d+)", re.M)
# the axiom ledger of a run (UninterpretedFunctions.md, 9.6): main's must
# be the module's for the same program
UF_LEDGER = re.compile(r"^(?:assume\.uf-axiom|uf\.instances|uf\.axiom): [^\n]*$", re.M)
# the module run's consistency check found no execution under the axiom
# instances: its unsat says nothing of the property (9.6)
VACUOUS = re.compile(r"^uf\.axioms-consistency: vacuous-with-axioms\b", re.M)
REPLAY = re.compile(r"^replay: (assert-failed)", re.M)
VALIDATE = re.compile(r"^validate: .*mismatches=(\d+)", re.M)
KIND = re.compile(r"\[([a-z0-9]+(?:[.-][a-z0-9]+)+)\]")
# an MLIR error line ending with a kind in parentheses (the sea verifiers)
VERIFIER_KIND = re.compile(
    r"^[^\n]*?\berror: [^\n]*?\(([a-z0-9]+(?:[.-][a-z0-9]+)+)(?:: [^()\n]*)?\)[ \t]*$",
    re.M,
)
SPLIT_FILE = re.compile(r"^//--- (\S+)\s*$", re.M)
CHUNK = re.compile(r"^// -----\s*$", re.M)
SOLVER_LINE = re.compile(r"^  (z3|yices|bitwuzla)(:?) ", re.M)
PROGRAM = re.compile(r"^\s*sea\.program @([\w.$-]+)", re.M)
# a sea.lemma op: the text of a test that only mentions one (a shell
# script's output) is no lemma module
LEMMA_OP = re.compile(r"^\s*sea\.lemma @", re.M)
# `split-asserts.part: <i> ... result=<r> status=<s> ... [folded=...]`
SA_PART = re.compile(
    r"^split-asserts\.part: (\d+) .*?result=(\S+)(?: status=(-?\d+))?", re.M
)
# the one assert of a --split-asserts part file, and its lemma
SA_ASSERT = re.compile(r"^\s*sea\.assert\b(.*)$", re.M)
SA_LEMMA = re.compile(r'\bsea\.lemma = "((?:[^"\\]|\\.)*)"')
# exit 1 with one of these kinds is a bug, not a refusal
# (docs/agents/sea-vc/status.md, "Which are bugs"; smt.z3-internal: z3
# failed inside); searched anywhere in the output, as a pass's own
# diagnostic or an MLIR one may carry it
BUG_KIND = re.compile(
    r"[a-z0-9-]+(?:\.[a-z0-9-]+)*\.postcondition\b|\bsmt\.z3-internal\b"
)
ANSWERS = ("sat", "unsat")
# an outcome's count key -> its class
CLASS = {
    "agree": "ok",
    "disagree": "DISAGREE",
    "open": "OPEN",
    "bad": "BAD",
    "refused": "REFUSED",
    "vacuous": "VACUOUS-AXIOMS",
}
# the classes an expectation can list, by name: their count key
LISTABLE = {"OPEN": "open", "VACUOUS-AXIOMS": "vacuous"}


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
    real = os.path.realpath(path)
    return [(path if k is None else f"{path}:{k}", t, (real, k)) for k, t in mods]


def built_solvers(sea_vc):
    out = subprocess.run(
        [sea_vc, "--version"], capture_output=True, text=True, check=True
    ).stdout
    return {m.group(1) for m in SOLVER_LINE.finditer(out) if not m.group(2)}


class Run:
    """One tool run: its verdict and the facts the oracle checks.

    The verdict is sat or unsat only with exit status 0 (unsat, or a sat
    that replays); `sat:exit<n>` otherwise, never an answer."""

    def __init__(self, argv, timeout):
        self.argv = argv
        t0 = time.monotonic()
        # A session of its own: a timeout kills the whole process group
        # (a --split-asserts run's parts too), then reaps it.
        p = subprocess.Popen(
            argv,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            start_new_session=True,
        )
        try:
            self.out, self.err = p.communicate(timeout=timeout)
            self.code = p.returncode
        except subprocess.TimeoutExpired:
            try:
                os.killpg(p.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            except PermissionError:
                # macOS: EPERM once only zombies are left in the group (an exited,
                # unreaped leader); Linux signals them. The group is gone either way.
                if sys.platform != "darwin":
                    raise
            p.communicate()
            self.out, self.err, self.code = "", "", None
        self.wall = time.monotonic() - t0
        m = RESULT.findall(self.out)
        self.kinds = KIND.findall(self.err)
        if self.code is None:
            self.verdict = "timeout"
        elif m and m[-1] in ANSWERS and self.code == 0:
            self.verdict = m[-1]
        elif m:
            self.verdict = f"{m[-1]}:exit{self.code}"
        else:
            k = self.kinds
            self.verdict = "error:" + (k[-1] if k else f"exit{self.code}")
        lines = LEDGER.findall(self.out)
        self.ledger = int(lines[-1]) if lines else 0
        self.ledger_lines = len(lines)

    @property
    def answered(self):
        return self.verdict in ANSWERS

    @property
    def refused(self):
        """Exit 1 before any answer, an input outside the tool's domain: no
        `result:` line (a run that got to a result and then failed, e.g. a
        --split-asserts part its engine refuses, is no refusal of the
        input: OPEN) and no bug kind (an MLIR verifier error has no kind in
        brackets, so none is required)."""
        return (
            self.code == 1
            and not RESULT.search(self.out)
            and not BUG_KIND.search(self.err + self.out)
        )

    def why(self):
        if self.answered:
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
        if not REPLAY.search(run.out) or not v or int(v[-1]) != 0:
            bad.append("replay")
    if run.answered:
        if run.ledger != len(rests_on) or run.ledger_lines > 1:
            bad.append(f"ledger={run.ledger} rests_on={len(rests_on)}")
    return bad


def combine(verdicts):
    """Open unless every verdict is an answer; then sat iff some is sat."""
    if not all(v in ANSWERS for v in verdicts):
        return "open"
    return "sat" if "sat" in verdicts else "unsat"


def reach(start, lemma_rests):
    seen, todo = [], list(start)
    while todo:
        r = todo.pop()
        if r not in seen:
            seen.append(r)
            todo += lemma_rests.get(r, [])
    return seen


def per_assert(run, sa_dir):
    """The verdicts of a `--split-asserts` run per part of the split by
    lemma: {role: [verdict, ...]}, or (None, why).

    Each part of the run checks one assert; its file in the run's
    directory holds that assert, with `sea.lemma = "L"` when it is an
    assert of L's obligation branch (sea-lower-lemmas tags every one):
    role `lemma.L`, else `main`. A line's verdict counts only with
    status 0. An assert settled before the solver (`folded=`) is unsat;
    one the lowering removed (`folded=split`) has no file and no role
    and changes no disjunction."""
    lines = {int(m.group(1)): m for m in SA_PART.finditer(run.out)}
    mpath = os.path.join(sa_dir, "manifest.json")
    if not os.path.exists(mpath):
        return None, "no split-asserts manifest"
    with open(mpath) as f:
        sam = json.load(f)
    roles = {}
    for p in sam.get("parts", []):
        i = p["index"]
        with open(os.path.join(sa_dir, p["mlir"])) as f:
            asserts = SA_ASSERT.findall(f.read())
        if len(asserts) != 1:
            return None, f"split-asserts part {i}: {len(asserts)} asserts"
        m = SA_LEMMA.search(asserts[0])
        try:
            role = f"lemma.{unescape(m.group(1))}" if m else "main"
        except ValueError as e:
            return None, f"split-asserts part {i}: {e}"
        line = lines.get(i)
        if line is None:
            v = "missing"
        elif line.group(3) == "0" and line.group(2) in ANSWERS:
            v = line.group(2)
        else:
            v = f"{line.group(2)}:exit{line.group(3)}"
        roles.setdefault(role, []).append((i, v))
    return roles, None


SYM = r'("(?:[^"\\]|\\.)*"|[\w.$-]+)'
TOP_OP = re.compile(r"^  sea\.(program|lemma|func) @" + SYM + r"(.*)$")
TOP_END = re.compile(r"^  \}$")
APPLY = re.compile(r"\bsea\.apply @" + SYM + r"\(")
ENGINE = re.compile(r'^ engine "([^"]*)"')
AXIOM = re.compile(r"^ axiom\b")
# the sea.fp math ops sea-vc refuses without --fp-math=uf
FP_MATH = re.compile(r"\bsea\.fp\.(?:exp|log|sqrt|rsqrt|reciprocal)\b")


def fp_math(args, text):
    """`--fp-math=uf` for a module with an FP math op, unless the run's
    --vc-arg already sets --fp-math."""
    if any(a.startswith("--fp-math") for a in args.vc_arg):
        return []
    return ["--fp-math=uf"] if FP_MATH.search(text) else []


PART_PROGRAM = re.compile(r"^\s*sea\.program @" + SYM + r"(.*)$", re.M)
LEMMAS_ATTR = re.compile(r"\bsea\.lemmas = \[([^\]]*)\]")
AXIOMS_ATTR = re.compile(r"\bsea\.axioms = \[([^\]]*)\]")


def unescape(body):
    """The text of an MLIR string literal's body (between its quotes) as
    the MLIR lexer reads it: a backslash before a backslash, a quote, `n`,
    `t`, or two hex digits (one byte; a quote prints as `\\22`). Not
    JSON. A malformed body (another escape, bytes that are not UTF-8) is a
    ValueError."""
    raw, out, i = body.encode(), bytearray(), 0
    while i < len(raw):
        c = raw[i]
        if c != 0x5C:
            out.append(c)
            i += 1
            continue
        n = raw[i + 1 : i + 2]
        if n in (b"\\", b'"'):
            out += n
            i += 2
        elif n == b"n":
            out.append(10)
            i += 2
        elif n == b"t":
            out.append(9)
            i += 2
        elif re.fullmatch(rb"[0-9a-fA-F]{2}", raw[i + 1 : i + 3]):
            out.append(int(raw[i + 1 : i + 3], 16))
            i += 3
        else:
            raise ValueError(f"bad escape in MLIR string {body!r}")
    return out.decode()


def unquote(sym):
    """A symbol as printed (`@name` or `@"..."`, without the `@`) -> its
    name."""
    return unescape(sym[1:-1]) if sym.startswith('"') else sym


class Facts:
    """The module as sea-opt prints it (no split pass): its programs and
    lemmas in module order, the lemmas each applies directly (a sea.apply
    sits only in a program or a lemma body: lemma.apply-place), each
    lemma's engine. Read from the printed form, whose top-level ops are
    at a fixed indentation, not from the input text."""

    def __init__(self, args, src):
        self.run = Run([tool(args, "sea-opt"), src], args.hard_timeout)
        self.programs, self.lemmas, self.engine = {}, {}, {}
        # the axioms of the module, and per program the axioms it applies
        # (module order); `programs` and `lemmas` name theorems only
        self.axioms, self.prog_axioms = [], {}
        self.error = None
        if self.run.code != 0:
            self.error = f"sea-opt {self.run.why()}"
            return
        try:
            self.read(self.run.out)
        except ValueError as e:
            self.error = f"a name sea-opt printed: {e}"

    def read(self, out):
        cur = None
        for ln in out.splitlines():
            m = TOP_OP.match(ln)
            if m:
                kind, name = m.group(1), unquote(m.group(2))
                cur = None
                if kind == "program":
                    cur = self.programs.setdefault(name, [])
                elif kind == "lemma" and AXIOM.match(m.group(3)):
                    self.axioms.append(name)
                elif kind == "lemma":
                    cur = self.lemmas.setdefault(name, [])
                    e = ENGINE.match(m.group(3))
                    self.engine[name] = e.group(1) if e else None
                continue
            if TOP_END.match(ln):
                cur = None
                continue
            for a in APPLY.findall(ln):
                if cur is None:
                    self.error = f"an application outside a program or lemma: {ln}"
                    return
                if f"lemma.{unquote(a)}" not in cur:
                    cur.append(f"lemma.{unquote(a)}")
        # an application of an axiom is an instance, not a part's premise:
        # it leaves rests_on and sea.lemmas
        for table in (self.programs, self.lemmas):
            for name, applied in table.items():
                if table is self.programs:
                    self.prog_axioms[name] = [
                        a[len("lemma.") :]
                        for a in applied
                        if a[len("lemma.") :] in self.axioms
                    ]
                applied[:] = [
                    a for a in applied if a[len("lemma.") :] not in self.axioms
                ]


def part_lemmas(path, attr=LEMMAS_ATTR):
    """{program: [lemma, ...]} of a part file, `sea.lemmas` per program
    (`sea.axioms` with attr=AXIOMS_ATTR; an absent attribute: [])."""
    with open(path) as f:
        text = f.read()
    out = {}
    for m in PART_PROGRAM.finditer(text):
        a = attr.search(m.group(2))
        names = re.findall(r'"((?:[^"\\]|\\.)*)"', a.group(1)) if a else []
        names = [unescape(n) for n in names]
        out[unquote(m.group(1))] = names
    return out


def refusal_kind(run):
    """The kind of a refused run: its last `[kind]` (a sea diagnostic);
    else the `(kind)` that ends its first MLIR `error:` line with one (the sea
    verifiers' form); else `no-kind` (any exit-1 refusal naming none: an
    MLIR verifier or parse error, the lowering's BMC-form error)."""
    if run.kinds:
        return run.kinds[-1]
    m = VERIFIER_KIND.search(run.err)
    return m.group(1) if m else "no-kind"


def refused_split(args, label, text, src, r, outcomes):
    """A failed split: REFUSED when it is refused (exit 1, no bug kind) and
    sea-vc refuses every program of the module alike (`--program=P` for
    each; one run without it when the text has no program), else OPEN."""
    names = PROGRAM.findall(text)
    if not r.refused:
        return [f"lemma-split: {label} OPEN split={r.why()}"], {"open": 1}
    fpx = fp_math(args, text)
    runs = [(n, [f"--program={n}"] + fpx) for n in names] or [("-", fpx)]
    mods = [(n, vc(args, src, a, args.hard_timeout)) for n, a in runs]
    if all(m.refused for _, m in mods):
        lines = [
            f"lemma-split: {label} program={n} REFUSED split={r.why()} module={m.why()}"
            for n, m in mods
        ]
        outcomes += [
            Outcome(n, "REFUSED", [], [], i, refusal_kind(m))
            for i, (n, m) in enumerate(mods)
        ]
        return lines, {"programs": len(names), "refused": len(mods)}
    why = " ".join(f"{n}={m.why()}" for n, m in mods)
    return [f"lemma-split: {label} OPEN split={r.why()} module {why}"], {"open": 1}


def check_module(args, solvers, label, text, d):
    """Lines for one module, its counts (modules=1 unless skipped) and its
    per-program outcomes (Outcome)."""
    outcomes = []
    lines, counts = check_module_1(args, solvers, label, text, d, outcomes)
    if "skip" not in counts:
        counts["modules"] = 1
    return lines, counts, outcomes


class Outcome:
    """The outcome of one (module, program), for the expectations: its
    class (ok, DISAGREE, OPEN, BAD, REFUSED), the runs without an answer
    ([(run, verdict)], see Expectation), the failed part checks, and the
    index of its line in the module's lines; a REFUSED one's refusal kind
    (refusal_kind of its module run)."""

    def __init__(self, program, cls, opens, bad, line, kind=None):
        self.program, self.cls, self.opens = program, cls, opens
        self.bad, self.line, self.kind = bad, line, kind

    def text(self):
        opens = [f"{r}={v}" for r, v in self.opens]
        kind = [self.kind] if self.kind else []
        bad = [f"bad={b!r}" for b in self.bad]
        return " ".join([self.cls] + kind + opens + bad)


class Expectation:
    """One line of an expectations file (--expect), one of

      FILE[:MEMBER] program=P OPEN RUN=VERDICT [RUN=VERDICT ...] -- WHY
      FILE[:MEMBER] program=P VACUOUS-AXIOMS RUN=VERDICT [...] -- WHY
      FILE[:MEMBER] REFUSED KIND[,KIND ...] programs=P[,Q ...] -- WHY

    FILE is relative to the expectations file's directory; MEMBER as on
    the command line (a split-file name or a chunk index).

    OPEN, per program: the outcome must be OPEN with no failed part check,
    the runs without an answer exactly the RUNs named, each with exactly
    its VERDICT. RUN is `module` (the one query), `split-asserts` (the
    run), `main` or `lemma.<L>` (the parts), `asserts.<role>` (the asserts
    of a part in the --split-asserts run: their verdicts without an
    answer, one per assert, sorted, joined by commas) or `asserts` (the
    run's part files unreadable).

    VACUOUS-AXIOMS, per program: the outcome must be VACUOUS-AXIOMS, the
    runs it names (the vacuous module runs, `module=unsat`, and the sat
    parts, `<role>=sat`) exactly the RUNs.

    REFUSED, per module (a refusal is the module's): the programs of the
    module's REFUSED outcomes are exactly the Ps (`-` for a module without
    a program), and their refusal kinds exactly the KINDs (refusal_kind:
    the `[kind]` of the module run, else the `(kind)` ending its first
    MLIR error line, else `no-kind`). Under --expect a module with a
    REFUSED outcome and no entry is UNLISTED: a failure.

    Only OPEN, VACUOUS-AXIOMS and REFUSED can be expected: a DISAGREE or BAD is a wrong
    answer of the split or of a part. Verdicts and kinds are exact
    strings, no patterns (`*`, `?`, `[` are refused). An entry whose
    outcome differs in any way, or that no outcome of the corpus has, is
    STALE: a failure."""

    def __init__(self, base, lineno, line):
        self.where, self.used = lineno, False
        body, sep, why = line.partition(" -- ")
        toks = body.split()
        if not sep or not why.strip():
            raise ValueError("no ` -- <why>`")
        if any(c in body for c in "*?["):
            raise ValueError("a pattern (`*`, `?`, `[`): verdicts are exact")
        self.why = why.strip()
        if len(toks) >= 2 and toks[1] == "REFUSED":
            if len(toks) != 4 or not toks[3].startswith("programs="):
                raise ValueError(
                    "REFUSED takes one KIND[,KIND] and programs= (no spaces)"
                )
            self.cls, self.program = "REFUSED", None
            self.kinds = self.names(toks[2], "KIND")
            self.programs = self.names(toks[3][len("programs=") :], "program")
        elif len(toks) >= 3 and toks[1].startswith("program="):
            if toks[2] not in LISTABLE:
                raise ValueError(
                    f"{toks[2]} cannot be expected, only OPEN or VACUOUS-AXIOMS"
                )
            self.cls, self.program = toks[2], toks[1][len("program=") :]
            self.runs = {}
            for t in toks[3:]:
                run, eq, verdict = t.rpartition("=")
                if not eq or not run or not verdict or run in self.runs:
                    raise ValueError(f"bad or repeated RUN=VERDICT {t!r}")
                self.runs[run] = verdict
            if not self.runs:
                raise ValueError(f"{self.cls} with no RUN=VERDICT")
        elif len(toks) >= 2 and not toks[1].startswith("program="):
            raise ValueError(f"{toks[1]} cannot be expected, only REFUSED or OPEN")
        else:
            raise ValueError(
                "not FILE[:MEMBER] program=P OPEN RUN=VERDICT ... -- WHY "
                "or FILE[:MEMBER] REFUSED KIND[,KIND] programs=P[,Q] -- WHY"
            )
        self.label = toks[0]
        path, member = os.path.join(base, toks[0]), None
        if not os.path.exists(path) and ":" in toks[0]:
            path, member = path.rsplit(":", 1)
        self.key = (os.path.realpath(path), member)

    @staticmethod
    def names(text, what):
        """A comma-separated list of distinct names, sorted."""
        names = text.split(",")
        if "" in names or len(set(names)) != len(names):
            raise ValueError(f"bad or repeated {what} in {text!r}")
        return sorted(names)

    def matches(self, o):
        """An OPEN or VACUOUS-AXIOMS entry against its program's outcome."""
        return (
            o.cls == self.cls
            and not o.bad
            and len(dict(o.opens)) == len(o.opens)
            and dict(o.opens) == self.runs
        )

    def text(self):
        if self.cls == "REFUSED":
            return refused_text(self.kinds, self.programs)
        runs = " ".join(f"{r}={v}" for r, v in self.runs.items())
        return f"{self.cls} {runs}"


def refused_text(kinds, programs):
    return f"REFUSED {','.join(kinds)} programs={','.join(programs)}"


def read_expectations(path):
    """{(realpath, member, program) or (realpath, member): Expectation}
    of an expectations file (OPEN, VACUOUS-AXIOMS or REFUSED entries); an
    error stops the run."""
    out = {}
    with open(path) as f:
        for i, ln in enumerate(f, 1):
            ln = ln.strip()
            if not ln or ln.startswith("#"):
                continue
            try:
                e = Expectation(os.path.dirname(os.path.abspath(path)), i, ln)
            except ValueError as err:
                sys.exit(f"check-lemma-split: {path}:{i}: {err}")
            k = e.key + ((e.program,) if e.cls in LISTABLE else ())
            if k in out:
                sys.exit(
                    f"check-lemma-split: {path}:{i}: {e.label} {e.cls} listed twice"
                )
            out[k] = e
    return out


def check_module_1(args, solvers, label, text, d, outcomes):
    src = os.path.join(d, "module.mlir")
    with open(src, "w") as f:
        f.write(text)
    if not LEMMA_OP.search(text):
        return [f"lemma-split: {label} skip no lemma"], {"skip": 1}
    man = os.path.join(d, "manifest.json")
    r = split(args, src, "list", os.devnull, man)
    if r.code != 0:
        return refused_split(args, label, text, src, r, outcomes)
    try:
        with open(man) as f:
            manifest = json.load(f)
        main = manifest["parts"][0]
        lemmas = manifest["parts"][1:]
        roles = {p["role"] for p in lemmas}
        progs = [p["name"] for p in main["programs"]]
        rests = [u for p in [main] + main["programs"] + lemmas for u in p["rests_on"]]
        if main["role"] != "main":
            raise ValueError(f"first part {main['role']}, not main")
    except (OSError, ValueError, KeyError, IndexError, TypeError) as e:
        msg = f"BAD manifest: {type(e).__name__}: {e}"
        return [f"lemma-split: {label} {msg}"], {"bad": 1}
    # The manifest against the module as sea-opt prints it: a part per
    # lemma, every program, each rests_on the lemmas the program or lemma
    # applies directly (D8; main: their union), each engine the lemma's.
    facts = Facts(args, src)
    if facts.error:
        return [f"lemma-split: {label} OPEN {facts.error}"], {"open": 1}
    why = []
    want = sorted(f"lemma.{n}" for n in facts.lemmas)
    if sorted(roles) != want or len(roles) != len(lemmas):
        why.append(f"lemma parts {','.join(sorted(roles))} for lemmas {','.join(want)}")
    # axioms have no part: the manifest lists them apart (LemmaJobs.md,
    # section 3), and `lemmas` counts the theorems
    mf_axioms = manifest.get("axioms", [])
    if sorted(a.get("lemma") for a in mf_axioms) != sorted(facts.axioms):
        why.append(
            f"axioms {sorted(a.get('lemma') for a in mf_axioms)} "
            f"for axioms {sorted(facts.axioms)}"
        )
    for a in mf_axioms:
        if a.get("role") != "axiom" or a.get("check") != "none":
            why.append(
                f"axiom {a.get('lemma')}: role {a.get('role')}, check {a.get('check')}"
            )
    if manifest.get("lemmas") != len(facts.lemmas):
        why.append(f"lemmas {manifest.get('lemmas')} for {len(facts.lemmas)} lemmas")
    if "axiom" in roles or any(r in roles for r in map("lemma.".__add__, facts.axioms)):
        why.append("a part for an axiom")
    if sorted(progs) != sorted(facts.programs):
        why.append(f"programs {','.join(progs)} for {','.join(facts.programs)}")
    unknown = sorted({u for u in rests if u not in roles})
    if unknown:
        why.append("rests_on names no part: " + ",".join(unknown))

    def rests_differ(what, got, exp):
        if set(got) != set(exp) or len(got) != len(set(got)):
            why.append(f"{what} rests_on {got}, applies {exp}")

    union = []
    for pr in main["programs"]:
        exp = facts.programs.get(pr["name"], [])
        rests_differ(f"main program={pr['name']}", pr["rests_on"], exp)
        union += [u for u in exp if u not in union]
    rests_differ("main", main["rests_on"], union)

    def axioms_differ(what, got, exp):
        if set(got) != set(exp) or len(got) != len(set(got)):
            why.append(f"{what} axioms {got}, applies {exp}")

    ax_union = []
    for pr in main["programs"]:
        exp = facts.prog_axioms.get(pr["name"], [])
        axioms_differ(f"main program={pr['name']}", pr.get("axioms", []), exp)
        ax_union += [u for u in exp if u not in ax_union]
    axioms_differ("main", main.get("axioms", []), ax_union)
    for p in lemmas:
        if p.get("axioms"):
            why.append(f"{p['role']} lists axioms {p['axioms']}")
    for p in lemmas:
        name = p["role"][len("lemma.") :]
        if p.get("lemma") != name or p.get("program") != p["role"]:
            why.append(
                f"{p['role']}: lemma={p.get('lemma')} program={p.get('program')}"
            )
        if name in facts.lemmas:
            rests_differ(p["role"], p["rests_on"], facts.lemmas[name])
            if p.get("engine") != facts.engine[name]:
                why.append(
                    f"{p['role']}: engine {p.get('engine')}, "
                    f"the lemma's {facts.engine[name]}"
                )
    if why:
        return [f"lemma-split: {label} BAD manifest: " + "; ".join(why)], {"bad": 1}
    if not progs:
        return [f"lemma-split: {label} skip no program"], {"skip": 1}
    solver = args.solver
    engines = {f"lemma.{n}": e or solver for n, e in facts.engine.items()}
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
            ls, cs = refused_split(
                args, f"{label} split {role}", text, src, r, outcomes
            )
            return ls, {**cs, "parts": counts["parts"]}
    # Each part's `sea.lemmas` (the ledger's source): main, per program,
    # the lemmas it applies; lemma.L, the one program lemma.L, L and the
    # lemmas L applies.
    want = {"main": {n: facts.programs[n] for n in progs}}
    for p in lemmas:
        n = p["role"][len("lemma.") :]
        want[p["role"]] = {
            p["role"]: [n] + [a[len("lemma.") :] for a in facts.lemmas[n]]
        }
    for role, path in paths.items():
        try:
            got = part_lemmas(path)
        except ValueError as e:
            why.append(f"{role}: sea.lemmas: {e}")
            continue
        exp = want[role]
        if role == "main":
            exp = {k: [a[len("lemma.") :] for a in v] for k, v in exp.items()}
        if {k: sorted(v) for k, v in got.items()} != {
            k: sorted(v) for k, v in exp.items()
        }:
            why.append(f"{role}: sea.lemmas {got}, expected {exp}")
    # The axioms of each part, read as the module's (Facts): main keeps
    # every axiom and each program's applications of axioms, which its run
    # instantiates and lowers as the module's run does, and no theorem
    # and no application of one; a lemma part keeps no axiom (no
    # obligation has an instance: an axiom is applied in a program only,
    # and the triggers walk the programs). No part has `sea.axioms`: the
    # instances are its run's.
    for role, path in paths.items():
        pf = Facts(args, path)
        if pf.error:
            why.append(f"{role}: {pf.error}")
            continue
        exp_axioms = facts.axioms if role == "main" else []
        exp_apps = (
            {n: facts.prog_axioms[n] for n in progs} if role == "main" else {role: []}
        )
        if pf.axioms != exp_axioms:
            why.append(f"{role}: axioms {pf.axioms}, expected {exp_axioms}")
        if pf.lemmas:
            why.append(f"{role}: theorems left {sorted(pf.lemmas)}")
        if {k: v for k, v in pf.programs.items() if v}:
            why.append(f"{role}: theorem applications left {pf.programs}")
        if pf.prog_axioms != exp_apps:
            why.append(
                f"{role}: applications of axioms {pf.prog_axioms}, expected {exp_apps}"
            )
        try:
            got_ax = part_lemmas(path, AXIOMS_ATTR)
        except ValueError as e:
            why.append(f"{role}: sea.axioms: {e}")
        else:
            if any(got_ax.values()):
                why.append(f"{role}: sea.axioms {got_ax}, expected none")
    if why:
        return [f"lemma-split: {label} BAD part: " + "; ".join(why)], {
            "bad": 1,
            "parts": counts["parts"],
        }

    solver_arg = [f"--solver={solver}"] + fp_math(args, text)
    part_runs = {}
    bad = []
    for p in lemmas:
        role = p["role"]
        pa = [f"--program={p['program']}", f"--solver={engines[role]}"]
        pa += fp_math(args, text)
        r = vc(args, paths[role], pa, args.hard_timeout)
        part_runs[role] = r
        bad += [f"{role}: {b}" for b in part_checks(r, p["rests_on"])]
    lemma_rests = {p["role"]: p["rests_on"] for p in lemmas}

    for prog in main["programs"]:
        name = prog["name"]
        counts["programs"] = counts.get("programs", 0) + 1
        pa = [f"--program={name}"] + solver_arg
        # The module: one query when every engine is the run's solver,
        # and always --split-asserts, whose parts give the per-part check.
        mods = []
        if not mixed:
            mods.append(("module", vc(args, src, pa, args.hard_timeout)))
        sa_dir = os.path.join(d, f"sa.{name}")
        sa = vc(
            args,
            src,
            pa + ["--split-asserts", f"--split-asserts-dir={sa_dir}"],
            args.hard_timeout and 10 * args.hard_timeout,
        )
        mods.append(("split-asserts", sa))
        mr = vc(args, paths["main"], pa, args.hard_timeout)
        runs = {"main": mr, **part_runs}
        pbad = bad + [f"main: {b}" for b in part_checks(mr, prog["rests_on"])]
        parts = combine([r.verdict for r in runs.values()])
        used = reach(prog["rests_on"], lemma_rests)
        prop = combine([mr.verdict] + [part_runs[u].verdict for u in used])
        mod_v = mods[0][1].verdict
        # main's axiom ledger is the one query's (same program, same
        # instances); mixed engines have no one query
        if not mixed and RESULT.search(mods[0][1].out) and RESULT.search(mr.out):
            got = sorted(UF_LEDGER.findall(mr.out))
            exp = sorted(UF_LEDGER.findall(mods[0][1].out))
            if got != exp:
                pbad.append(f"main: axiom ledger {got}, module {exp}")
        # a vacuous unsat of the module (no execution satisfies the
        # instances) is compared with nothing: the parts may be sat
        mod_vacuous = mod_v == "unsat" and VACUOUS.search(mods[0][1].out)
        if mods[0][1].answered and prop in ANSWERS and not mod_vacuous:
            if prop == "sat" and mod_v != "sat":
                pbad.append("property sat, module not sat")
            if mod_v == "unsat" and prop != "unsat":
                pbad.append("module unsat, property not unsat")

        # Per part: its verdict is the disjunction of its asserts' verdicts
        # in the module's --split-asserts run.
        unanswered, disagree = [], []
        by_role, why = (None, None)
        if sa.answered:
            by_role, why = per_assert(sa, sa_dir)
            if by_role is None:
                unanswered.append(f"split-asserts: {why}")
        if by_role is not None:
            for role in sorted(set(by_role) - set(runs)):
                disagree.append(f"{role}: asserts of the module, no part")
            for role, r in runs.items():
                vs = [v for _, v in by_role.get(role, [])]
                ors = combine(vs)
                if ors == "open":
                    nos = [f"{i}={v}" for i, v in by_role[role] if v not in ANSWERS]
                    unanswered.append(f"{role}: asserts " + ",".join(nos))
                elif r.answered and r.verdict != ors:
                    disagree.append(
                        f"{role}: part={r.verdict} asserts={ors} ({len(vs)} asserts)"
                    )
        # A module run's unsat against sat parts is VACUOUS-AXIOMS, not
        # DISAGREE, only when that run's consistency check printed
        # vacuous-with-axioms (its instances leave no execution; a lemma
        # part has none, so its sat is a real counterexample to the
        # lemma: LemmaJobs.md, section 3). Any other mismatch, the per-part
        # ones included, stays DISAGREE.
        vacuous = []
        for what, m in mods:
            if m.answered and parts in ANSWERS and m.verdict != parts:
                if m.verdict == "unsat" and VACUOUS.search(m.out):
                    vacuous.append((what, m.verdict))
                else:
                    disagree.append(f"{what}={m.verdict} parts={parts}")

        how = " split-asserts" if mixed else ""
        head = (
            f"lemma-split: {label} program={name} module={mod_v}{how} "
            f"parts={parts} property={prop}"
        )
        detail = (
            [f"  {what}: {m.why()}" for what, m in mods]
            + [f"  main: {mr.why()}"]
            + [
                f"  {role}: {r.why()}"
                + (f" engine={engines[role]}" if role in engines else "")
                for role, r in part_runs.items()
            ]
            + [f"  {u}" for u in unanswered + disagree]
        )
        all_answered = (
            all(m.answered for _, m in mods)
            and all(r.answered for r in runs.values())
            and not unanswered
        )
        # The runs without an answer, `<run>=<verdict>`: what an
        # expectation of OPEN names.
        opens = [(what, m.verdict) for what, m in mods if not m.answered]
        opens += [(role, r.verdict) for role, r in runs.items() if not r.answered]
        if sa.answered and by_role is None:
            opens.append(("asserts", "unreadable"))
        for role, vs in sorted((by_role or {}).items()):
            nos = sorted(v for _, v in vs if v not in ANSWERS)
            if nos:
                opens.append((f"asserts.{role}", ",".join(nos)))
        first = len(lines)
        if all(m.refused for _, m in mods) and all(
            r.answered or r.refused for r in runs.values()
        ):
            if pbad:
                lines += [head + " BAD " + "; ".join(pbad)] + detail
                cls = "bad"
            else:
                lines += [head + " REFUSED"] + detail
                cls = "refused"
        elif disagree:
            lines += [head + " DISAGREE " + "; ".join(disagree)] + detail
            cls = "disagree"
        elif not all_answered:
            # A failed part check next to a run without an answer is
            # named on the OPEN line (an expectation of OPEN then fails).
            more = (" bad: " + "; ".join(pbad)) if pbad else ""
            lines += [head + " OPEN" + more] + detail
            cls = "open"
        elif pbad:
            lines += [head + " BAD " + "; ".join(pbad)] + detail
            cls = "bad"
        elif vacuous:
            # the runs it names: the vacuous module runs and the sat parts
            opens = vacuous + [
                (r, v)
                for r, v in sorted((role, r.verdict) for role, r in runs.items())
                if v == "sat"
            ]
            names = ", ".join(f"{w}={v}" for w, v in opens)
            lines += [head + f" VACUOUS-AXIOMS {names}"] + detail
            cls = "vacuous"
        else:
            lines.append(head + " ok")
            cls = "agree"
            if args.verbose:
                lines += detail
        counts[cls] = counts.get(cls, 0) + 1
        kind = refusal_kind(mods[0][1]) if cls == "refused" else None
        outcomes.append(Outcome(name, CLASS[cls], opens, pbad, first, kind))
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
    ap.add_argument(
        "--expect",
        help="expectations file: the OPEN and REFUSED outcomes expected, "
        "each exactly (see Expectation); one it lists that differs is STALE, "
        "a REFUSED module it does not list UNLISTED",
    )
    ap.add_argument("files", nargs="+", help="corpus: FILE or FILE:MEMBER")
    args = ap.parse_args()
    args.hard_timeout = 2 * args.timeout + 60 if args.timeout else None

    solvers = built_solvers(tool(args, "sea-vc"))
    if args.solver not in solvers:
        sys.exit(f"check-lemma-split: --solver={args.solver}: not built")
    expect = read_expectations(args.expect) if args.expect else None
    mods = [m for f in args.files for m in modules_of(f)]
    root = args.keep or tempfile.mkdtemp(prefix="lemma-split-")
    t0 = time.monotonic()
    total = {}
    try:
        with cf.ThreadPoolExecutor(max_workers=args.j) as ex:
            futs = []
            for i, (label, text, _) in enumerate(mods):
                d = os.path.join(root, f"m{i}")
                os.makedirs(d, exist_ok=True)
                futs.append(ex.submit(check_module, args, solvers, label, text, d))
            for (_, _, key), fut in zip(mods, futs):
                lines, counts, outcomes = fut.result()
                if expect is not None:
                    apply_expectations(expect, key, lines, counts, outcomes)
                print("\n".join(lines), flush=True)
                for k, v in counts.items():
                    total[k] = total.get(k, 0) + v
    finally:
        if not args.keep:
            shutil.rmtree(root, ignore_errors=True)
    keys = "modules programs parts agree disagree open vacuous bad refused skip".split()
    if expect is not None:
        for e in expect.values():
            if not e.used:
                prog = f" program={e.program}" if e.program is not None else ""
                print(
                    f"lemma-split: {args.expect}:{e.where} {e.label}{prog} "
                    f"STALE expected {e.text()}, no such outcome in the corpus"
                )
                total["stale"] = total.get("stale", 0) + 1
        keys += ["expected", "stale", "unlisted"]
    summary = " ".join(f"{k}={total.get(k, 0)}" for k in keys)
    print(f"lemma-split-oracle: {summary} wall={time.monotonic() - t0:.1f}")
    fail = ("disagree", "open", "vacuous", "bad", "stale", "unlisted")
    return 1 if any(total.get(k) for k in fail) else 0


def apply_expectations(expect, key, lines, counts, outcomes):
    """An expected OPEN that occurs as stated counts as `expected`, not
    `open`; an expected REFUSED module as `expected` (its REFUSED outcomes
    stay counted as refused). An entry of this module whose outcome
    differs is `stale` (the outcome keeps its class); a REFUSED module
    without an entry is `unlisted`."""
    for o in outcomes:
        e = expect.get(key + (o.program,))
        if e is None:
            continue
        e.used = True
        if e.matches(o):
            lines[o.line] += f" expected: {e.why}"
            counts[LISTABLE[o.cls]] -= 1
            counts["expected"] = counts.get("expected", 0) + 1
        else:
            lines[o.line] += (
                f" STALE expected {e.text()} (line {e.where}), got {o.text()}"
            )
            counts["stale"] = counts.get("stale", 0) + 1
    refused = [o for o in outcomes if o.cls == "REFUSED"]
    kinds = sorted({o.kind for o in refused})
    programs = sorted({o.program for o in refused})
    e = expect.get(key)
    if e is not None:
        e.used = True
        if refused and kinds == e.kinds and programs == e.programs:
            for o in refused:
                lines[o.line] += f" expected: {e.why}"
            counts["expected"] = counts.get("expected", 0) + 1
        else:
            got = refused_text(kinds, programs) if refused else "no REFUSED outcome"
            where = refused[0].line if refused else 0
            lines[where] += f" STALE expected {e.text()} (line {e.where}), got {got}"
            counts["stale"] = counts.get("stale", 0) + 1
    elif refused:
        for o in refused:
            lines[o.line] += f" UNLISTED refusal {o.kind}"
        counts["unlisted"] = counts.get("unlisted", 0) + 1


if __name__ == "__main__":
    sys.exit(main())
