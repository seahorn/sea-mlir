#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""attest: run the gates CI cannot run and post them as commit statuses.

    utils/attest.py [--only GATE[,GATE...]] [--dry-run] [--build DIR]
                    [--base REF] [--base-sea-vc PATH] [--perf-runs N]
                    [--perf-threshold PCT] [--perf-job-factor F] [--par N]
                    [--repo OWNER/NAME] [-- CMAKE_ARG...]
    utils/attest.py --agent | --self-test

`utils/attest.py --agent` prints the guide.
"""

import argparse
import contextlib
import datetime
import hashlib
import io
import json
import os
import re
import shlex
import statistics
import subprocess
import sys
import tempfile
import time

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BENCH_HOME = os.path.abspath(
    os.path.expanduser(
        os.environ.get(
            "SEA_BENCH_HOME",
            os.path.join(
                os.environ.get("XDG_CACHE_HOME", "~/.cache"), "sea-mlir-bench"
            ),
        )
    )
)
GATES = ["check-sea", "bench-vcc", "bench-perf"]
CONTEXT = "sea-mlir/{}"
# The name `bench-vcc` is historical: the bench gate covers every connected suite.
# The bench gate: every connected suite, tiers smoke and quick.
BENCH_TIER = "quick"
GATED_TIERS = ("smoke", "quick")
# Seconds between two job starts of the bench gate (bench.py --stagger, default
# 1 s: 1,100 jobs would spend 18 minutes in it). Untuned.
BENCH_STAGGER = 0.25
# The suite every machine can connect (bench/sources.yaml); every other suite
# (a local, private one) is described by counts only.
PUBLIC_SUITE = "public"
DESC_MAX = 140

AGENT = """attest.py agent guide (plain, terse)
WHAT: run the gates GitHub Actions cannot run (they need LLVM, the solvers and the
  benchmark suites) on the current HEAD and post each result as a GitHub commit status
  on that exact SHA. The ruleset of branch main requires sea-mlir/check-sea and
  sea-mlir/bench-vcc.
WHEN: after the last commit of a pull request is pushed; a new push needs a new attest
  (statuses belong to a SHA). Refuses a dirty tree (untracked files included).
GATES (contexts):
  sea-mlir/check-sea   ninja -C BUILD, then ninja -C BUILD check-sea (LIT_OPTS default -j4 -s);
                       description: `N/M passed[, K unsupported]`.
  sea-mlir/bench-vcc   bench.py gate quick --par 4 --stagger 0.25 --no-record --sea-vc BUILD/bin/sea-vc: tiers smoke
                       and quick of every connected suite (`just bench-connect`; `bench.py suites`
                       lists them), verdicts and counter bounds. The name is historical: the gate
                       covers every connected suite.
                       Description: jobs, families of `public` and of the other suites (counts only:
                       no name of a non-public suite, family or job is posted; `private: not
                       connected` when only public is), failures, counter failures, wall.
  sea-mlir/bench-perf  per-job median CPU time of the bench gate (default config: z3) vs the base
                       commit over the jobs both sides solve; fails when the total grows by more
                       than --perf-threshold percent (default 10) or one job grows by more than
                       --perf-job-factor (default 2) and 2 s. Yices timings need several seeds per
                       job and are not compared.
RECORDS: $SEA_BENCH_HOME/attest/<sha>.json: the results dirs of every bench gate run at <sha>
  with the families it ran (sea-vc sha256 included). The base of bench-perf is --base
  (default: merge-base of HEAD and `public/main` if a `public` remote exists, else
  `origin/main`; HEAD~1 on main itself); a base run counts
  only if it ran every family HEAD's run did (older vcc-only records never do). Without
  one, pass --base-sea-vc PATH (a sea-vc built at the base): attest runs the base gate,
  then HEAD's (the two gates alternate, base first), and records both (the base only when its --version
  names a clean commit of this repository). A record entry
  whose results dir or rows.jsonl is gone is dropped (`stale-record: <sha> <dir>`) and
  treated as never recorded.
OPTIONS:
  --only check-sea,bench-vcc,bench-perf   (default: all three)
  --build DIR         build directory (default: build-attest); configured with
                      -G Ninja -DCMAKE_BUILD_TYPE=Release and the CMAKE_ARGs after `--`
                      if it has no CMakeCache.txt; it must be a build of this source tree
  --dry-run           run the gates, print the statuses instead of posting them
  --par N             bench jobs in parallel (default 4)
  --perf-runs N       bench gate runs per side for bench-perf (default 1; medians);
                      after a bench-perf failure, rerun with --perf-runs 3 to rule out noise
  --repo OWNER/NAME   default: from the `public` remote if present, else `origin`
OUTPUT: `key: value` lines (`suites:` the family counts; bench.py's own lines name jobs and
  stay local); one `status: <context> <state> <description>` per gate, then `posted:` or
  `would-post:` lines (statuses are posted at the end, after the tree is checked again; a
  build failure is a check-sea failure). EXIT: 0 every gate passed, 1 a gate failed,
  2 usage / dirty tree / HEAD moved / no public benchmark family connected (checked before
  any bench gate runs, nothing posted; --only check-sea needs none), 3 a gate could not run
  (status `error`).
"""


class Refuse(Exception):
    """A precondition failed: exit 2, nothing posted."""


class Skip(Exception):
    """A gate could not run: no status for it, exit 3."""


def run(cmd, **kw):
    return subprocess.run(cmd, text=True, **kw)


def git(*args):
    return run(
        ["git", "-C", REPO, *args], capture_output=True, check=True
    ).stdout.strip()


def tree_state():
    """(sha, dirty): dirty includes untracked, non-ignored files."""
    return git("rev-parse", "HEAD"), bool(git("status", "--porcelain"))


def repo_slug(url):
    """OWNER/NAME of a GitHub remote URL (https or ssh form)."""
    m = re.search(r"github\.com[:/]([^/]+)/([^/]+?)(?:\.git)?/?$", url)
    if not m:
        raise Refuse(f"remote is not a GitHub URL: {url} (--repo)")
    return f"{m.group(1)}/{m.group(2)}"


def clip(text):
    return text if len(text) <= DESC_MAX else text[: DESC_MAX - 3] + "..."


def fmt_secs(s):
    s = int(round(s))
    return f"{s // 60}m{s % 60:02d}s" if s >= 60 else f"{s}s"


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


# ---------------------------------------------------------------- check-sea
LIT_COUNT = re.compile(r"^\s*([A-Z][A-Za-z ]*?)\s*:\s*(\d+)\b", re.M)


def parse_lit(text):
    """{'total': N, 'Passed': N, 'Failed': N, ...} from lit's summary."""
    out = {}
    m = re.search(r"Total Discovered Tests:\s*(\d+)", text)
    if m:
        out["total"] = int(m.group(1))
        for k, v in LIT_COUNT.findall(text[m.end() :]):
            out[k] = int(v)
    return out


def lit_description(counts, ok, secs):
    total = counts.get("total")
    if total is None:
        return "lit summary not found" + ("" if ok else "; check-sea failed")
    passed = counts.get("Passed", 0) + counts.get("Expectedly Failed", 0)
    ran = total - counts.get("Unsupported", 0) - counts.get("Excluded", 0)
    desc = f"{passed}/{ran} passed"
    bad = {
        k: v
        for k, v in counts.items()
        if k in ("Failed", "Unexpectedly Passed", "Timed Out", "Unresolved") and v
    }
    desc += "".join(f", {v} {k.lower()}" for k, v in bad.items())
    if counts.get("Unsupported"):
        desc += f", {counts['Unsupported']} unsupported"
    return desc + f" ({fmt_secs(secs)})"


def ensure_build(a):
    build = os.path.abspath(a.build)
    cache = os.path.join(build, "CMakeCache.txt")
    if not os.path.exists(cache):
        cmd = ["cmake", "-S", REPO, "-B", build, "-G", "Ninja"]
        cmd += ["-DCMAKE_BUILD_TYPE=Release", *a.cmake_args]
        print(f"configure: {shlex.join(cmd)}", flush=True)
        if run(cmd).returncode:
            raise Refuse(f"cmake failed in {build}")
    else:
        src = re.search(
            r"^CMAKE_HOME_DIRECTORY:INTERNAL=(.*)$", open(cache).read(), re.M
        )
        if not src or os.path.realpath(src.group(1)) != os.path.realpath(REPO):
            raise Refuse(f"{build} is not a build of {REPO}")
    print(f"build: {build}", flush=True)
    if run(["ninja", "-C", build]).returncode:
        print(f"build-failed: {build}")
        return None
    return build


def gate_check_sea(a, build):
    env = dict(os.environ, LIT_OPTS=os.environ.get("LIT_OPTS", "-j4") + " -s")
    t0 = time.monotonic()
    p = run(["ninja", "-C", build, "check-sea"], env=env, capture_output=True)
    secs = time.monotonic() - t0
    sys.stdout.write(p.stdout[-4000:])
    ok = p.returncode == 0
    return ("success" if ok else "failure"), lit_description(
        parse_lit(p.stdout), ok, secs
    )


# ---------------------------------------------------------------- bench gates
def parse_gate(text):
    """The `key: value` lines of `bench.py gate` (last value wins); the first
    `gate:` line (tier, configs, jobs) is kept as `header`."""
    out = {}
    for line in text.splitlines():
        m = re.match(r"^([a-z-]+): (.*)$", line)
        if m:
            out[m.group(1)] = m.group(2)
            if m.group(1) == "gate":
                out.setdefault("header", m.group(2))
    return out


FAMILY = re.compile(r"^family: ([^/\s]+)/(\S+) jobs=\d+ (.*)$", re.M)


def parse_census(text):
    """{suite: {family: jobs in the gated tiers}} from `bench.py suites`."""
    out = {}
    for suite, fam, rest in FAMILY.findall(text):
        tiers = dict(re.findall(r"\b(smoke|quick|full|hard)=(\d+)", rest))
        n = sum(int(tiers.get(t, 0)) for t in GATED_TIERS)
        if n:
            out.setdefault(suite, {})[fam] = n
    return out


def census_summary(census):
    """Counts only (suite and family names other than public's never leave the
    machine): `public 6 fam, other 9 fam` or `...; other: not connected`."""
    pub = census.get(PUBLIC_SUITE, {})
    other = [f for s, fams in census.items() if s != PUBLIC_SUITE for f in fams]
    text = f"public {len(pub)} fam"
    return text + (
        f", private {len(other)} fam" if other else "; private: not connected"
    )


def gate_description(g, census):
    m = re.search(r"jobs=(\d+)", g.get("header", ""))
    jobs = m.group(1) if m else "?"
    return (
        f"{jobs} jobs ({census_summary(census)}), {g.get('failures', '?')} failures, "
        f"{g.get('counter-failures', '?')} counter failures, "
        f"wall {fmt_secs(float(g.get('wall', 0)))} (smoke+quick)"
    )


def suite_census(bench=None):
    """The connected families with jobs in the gated tiers. Refuses when
    `bench.py suites` fails (no suite, no yaml, ...) or no public family has a
    gated job; a machine without other suites runs public alone."""
    p = run(
        [sys.executable, bench or os.path.join(REPO, "utils", "bench.py"), "suites"],
        capture_output=True,
    )
    census = parse_census(p.stdout) if not p.returncode else {}
    if not census.get(PUBLIC_SUITE):
        tail = " | ".join((p.stderr or p.stdout).strip().splitlines()[-2:])
        raise Refuse(
            "no benchmark suites connected (no family of suite "
            f"`{PUBLIC_SUITE}`): run `just bench-connect` or set SEA_BENCH_SUITES"
            + (f" ({tail})" if tail else "")
        )
    for suite, fams in sorted(census.items()):
        print(f"suite: {suite} families={len(fams)} gated-jobs={sum(fams.values())}")
    print(f"suites: {census_summary(census)}", flush=True)
    return census


def census_families(census):
    return sorted(f"{s}/{f}" for s, fams in census.items() for f in fams)


def run_bench_gate(sea_vc, par):
    cmd = [sys.executable, os.path.join(REPO, "utils", "bench.py"), "gate", BENCH_TIER]
    cmd += ["--par", str(par), "--stagger", str(BENCH_STAGGER)]
    cmd += ["--no-record", "--sea-vc", sea_vc]
    print(f"run: {shlex.join(cmd)}", flush=True)
    p = run(cmd, capture_output=True)
    sys.stdout.write(p.stdout)
    sys.stderr.write(p.stderr[-2000:])
    g = parse_gate(p.stdout)
    if "out" not in g or "verdicts" not in g:
        raise Skip(
            f"bench.py gate did not run (rc {p.returncode}; `just bench-connect`?)"
        )
    g["pass"] = p.returncode == 0 and g.get("gate") == "pass"
    return g


def record_path(sha):
    return os.path.join(BENCH_HOME, "attest", f"{sha}.json")


# Record lists: `bench` (the bench gate; entries name the families they ran)
# and `vcc` (the public/vcc gate of older attests: kept, never compared).
RECORD_KEYS = ("bench", "vcc")


def load_record(sha):
    """The record of SHA. Entries whose results dir or rows.jsonl is gone are
    dropped (one `stale-record:` line each) and the record is rewritten."""
    try:
        with open(record_path(sha)) as f:
            rec = json.load(f)
    except FileNotFoundError:
        rec = {"sha": sha}
    changed = False
    for key in RECORD_KEYS:
        keep = []
        for r in rec.get(key, []):
            if os.path.isfile(os.path.join(r["results"], "rows.jsonl")):
                keep.append(r)
            else:
                print(f"stale-record: {sha} {r['results']}", flush=True)
        changed |= len(keep) != len(rec.get(key, []))
        rec[key] = keep
    if changed:
        save_record(sha, rec)
    return rec


def bench_dirs(rec, families, binary=None):
    """The results dirs of REC's bench gate runs that ran every family in
    FAMILIES (a run without some of them cannot be compared job for job).

    BINARY is the sha256 of the sea-vc in use: with it, only runs made by that
    binary are kept and each other run prints one `skip-record:` line (a run
    without a recorded sha256 never matches). Without it every run is kept,
    but runs of several binaries in one record are named (`mixed-record:`).
    """
    want = set(families)
    ok = [r for r in rec["bench"] if want <= set(r.get("families", []))]
    if binary is not None:
        keep = []
        for r in ok:
            if r.get("sea-vc-sha256") == binary:
                keep.append(r)
            else:
                print(
                    f"skip-record: {rec['sha']} {r['results']} "
                    f"(sea-vc {r.get('sea-vc', '?')} sha256 differs)",
                    flush=True,
                )
        ok = keep
    else:
        if len({r.get("sea-vc-sha256") for r in ok}) > 1:
            for r in ok:
                print(
                    f"mixed-record: {rec['sha']} {r['results']} "
                    f"(sea-vc {r.get('sea-vc', '?')} sha256 "
                    f"{str(r.get('sea-vc-sha256'))[:12]})",
                    flush=True,
                )
    return [r["results"] for r in ok]


def save_record(sha, rec):
    os.makedirs(os.path.dirname(record_path(sha)), exist_ok=True)
    tmp = f"{record_path(sha)}.tmp.{os.getpid()}"
    with open(tmp, "w") as f:
        json.dump(rec, f, indent=1)
    os.replace(tmp, record_path(sha))


def add_record(sha, sea_vc, g, families, supplied=False):
    rec = load_record(sha)
    rec["bench"].append(
        {
            "date": datetime.datetime.now().isoformat(timespec="seconds"),
            "results": g["out"],
            "pass": g["pass"],
            "families": families,
            "sea-vc": sea_vc,
            "sea-vc-sha256": sha256(sea_vc),
            "supplied-binary": supplied,
        }
    )
    save_record(sha, rec)


def load_times(results_dirs, metric):
    """{job: [time per run]} of the default configuration, solved runs only."""
    per = {}
    for d in results_dirs:
        with open(os.path.join(d, "rows.jsonl")) as f:
            for line in f:
                r = json.loads(line)
                if r.get("config") == "default" and r.get("verdict") in (
                    "sat",
                    "unsat",
                ):
                    per.setdefault(r["job"], []).append(float(r[metric]))
    return per


# A job fails bench-perf alone when its median grows by more than
# --perf-job-factor and by more than this many seconds (untuned: a guard
# against one job's blowup hiding in the total of a large job set).
PERF_JOB_MIN_SECS = 2.0


def compare_perf(base, head, threshold, factor=2.0, min_time=1.0):
    """Median per job over the jobs both sides solved. Returns a dict with the
    totals, the ratio, the jobs slower by more than THRESHOLD percent and
    more than MIN_TIME seconds, and the jobs slower by more than FACTOR and
    PERF_JOB_MIN_SECS seconds (each fails the gate)."""
    common = sorted(set(base) & set(head))
    mb = {j: statistics.median(base[j]) for j in common}
    mh = {j: statistics.median(head[j]) for j in common}
    tb, th = sum(mb.values()), sum(mh.values())
    limit = 1 + threshold / 100
    slower = [
        (j, mb[j], mh[j])
        for j in common
        if mh[j] > mb[j] * limit and mh[j] - mb[j] > min_time
    ]
    slower.sort(key=lambda x: x[1] - x[2])
    blowups = [
        (j, b, h) for j, b, h in slower if h > b * factor and h - b > PERF_JOB_MIN_SECS
    ]
    return {
        "jobs": len(common),
        "base": tb,
        "head": th,
        "ratio": th / tb if tb else 1.0,
        "slower": slower,
        "blowups": blowups,
        "head-only": len(set(head) - set(base)),
        "base-only": len(set(base) - set(head)),
        "pass": (not tb or th <= tb * limit) and not blowups,
    }


def perf_description(c, threshold, factor, base_label, runs):
    pct = (c["ratio"] - 1) * 100
    return (
        f"z3 cpu {c['head']:.0f}s vs {c['base']:.0f}s ({pct:+.1f}%, limit "
        f"+{threshold:g}%) over {c['jobs']} jobs; {len(c['slower'])} slower, "
        f"{len(c['blowups'])} over {factor:g}x; base {base_label}, {runs} runs"
    )


UNVERSIONED = "unversioned build"


def parse_version_revision(text):
    """The revision a `sea-vc --version` text names, as (rev, dirty).

    The last parenthesis of the first line is git describe: `<tag>-<n>-g<hash>`,
    a bare `<hash>` or a `<tag>`, each with an optional `-dirty`. rev is the
    hash or tag as printed, or None.
    """
    m = re.findall(r"\(([^()]*)\)", text.splitlines()[0] if text else "")
    if not m:
        return None, False
    d = m[-1]
    dirty = d.endswith("-dirty")
    d = d.removesuffix("-dirty")
    g = re.fullmatch(r".*-g([0-9a-f]{7,40})", d)
    if g:
        return g.group(1), dirty
    if re.fullmatch(r"[0-9a-f]{7,40}", d) or re.fullmatch(r"v?[0-9][^\s]*", d):
        return d, dirty
    return None, dirty


def binary_version(path):
    """The `--version` text of a binary, or ""."""
    try:
        return subprocess.run(
            [path, "--version"], capture_output=True, text=True, timeout=60
        ).stdout
    except (OSError, subprocess.SubprocessError):
        return ""


def binary_revision(path):
    return parse_version_revision(binary_version(path))


def revision_label(rev, dirty):
    """Never a path: the revision as printed, or a fixed token."""
    return UNVERSIONED if rev is None else rev + ("-dirty" if dirty else "")


def supplied_base(rev, dirty, resolve):
    """The record key of a --base-sea-vc binary, or None (not recorded).

    The key is the full commit of a clean build; a -dirty build, an
    unversioned one, or a revision this repository does not know is never
    filed under a commit.
    """
    if rev is None or dirty:
        return None
    return resolve(rev)


def resolve_commit(rev):
    try:
        return git("rev-parse", "--verify", "-q", f"{rev}^{{commit}}")
    except subprocess.CalledProcessError:
        return None


def default_base(sha):
    # the published main: `public/main` when a checkout has a `public` remote
    # (development in a private mirror; refused if it is missing), else
    # `origin/main`, as for the statuses
    remote = "public" if "public" in git("remote").split() else "origin"
    try:
        upstream = git("rev-parse", f"{remote}/main")
    except subprocess.CalledProcessError as e:
        raise Refuse(f"no {remote}/main: pass --base REF") from e
    base = git("merge-base", sha, upstream)
    return git("rev-parse", f"{sha}~1") if base == sha else base


# ---------------------------------------------------------------- main
def post(a, sha, context, state, desc):
    desc = clip(desc)
    line = f"{context} {state} {desc}"
    if a.dry_run:
        print(f"would-post: {a.repo} {sha} {line}")
        return
    cmd = ["gh", "api", "-X", "POST", f"repos/{a.repo}/statuses/{sha}"]
    cmd += [
        "-f",
        f"state={state}",
        "-f",
        f"context={context}",
        "-f",
        f"description={desc}",
    ]
    p = run(cmd, capture_output=True)
    if p.returncode:
        raise Refuse(f"gh api failed: {p.stderr.strip()}")
    print(f"posted: {a.repo} {sha} {line}")


def attest(a):
    sha, dirty = tree_state()
    if dirty:
        raise Refuse("the tree is dirty (commit, stash or remove untracked files)")
    # Statuses belong on the published repository: the `public` remote when a
    # checkout has one (development in a private mirror), else `origin`.
    remote = "public" if "public" in git("remote").split() else "origin"
    a.repo = a.repo or repo_slug(git("remote", "get-url", remote))
    only = [g for g in (a.only.split(",") if a.only else GATES) if g]
    bad = [g for g in only if g not in GATES]
    if bad:
        raise Refuse(f"unknown gate {bad} (gates: {','.join(GATES)})")
    if "bench-perf" in only and getattr(a, "base_sea_vc", None):
        perf_base(a, sha)  # refuses a base binary that is not the base, early
    print(f"sha: {sha}")
    print(f"repo: {a.repo}")
    print(f"gates: {','.join(only)}", flush=True)
    census = suite_census() if any(g.startswith("bench") for g in only) else {}
    families = census_families(census)

    build = ensure_build(a)
    sea_vc = os.path.join(build or "", "bin", "sea-vc")
    results = {}
    for gate in only:
        try:
            if not build:
                if gate != "check-sea":
                    raise Skip("the build failed")
                results[gate] = ("failure", "the build failed")
            elif gate == "check-sea":
                results[gate] = gate_check_sea(a, build)
            elif gate == "bench-vcc":
                g = run_bench_gate(sea_vc, a.par)
                add_record(sha, sea_vc, g, families)
                results[gate] = (
                    "success" if g["pass"] else "failure",
                    gate_description(g, census),
                )
            else:
                results[gate] = gate_bench_perf(a, sha, sea_vc, families)
        except Skip as e:
            print(f"skip: {gate}: {e}")
            results[gate] = None
        st = results[gate]
        print(
            f"status: {CONTEXT.format(gate)} " + (f"{st[0]} {st[1]}" if st else "none")
        )

    if tree_state() != (sha, False):
        raise Refuse(
            "HEAD moved or the tree changed while the gates ran: nothing posted"
        )
    for gate in only:
        if results[gate]:
            post(a, sha, CONTEXT.format(gate), *results[gate])
        else:
            post(
                a,
                sha,
                CONTEXT.format(gate),
                "error",
                "could not run (utils/attest.py)",
            )
    if any(r is None for r in results.values()):
        return 3
    return 0 if all(r[0] == "success" for r in results.values()) else 1


def perf_base(
    a,
    sha,
    version=binary_revision,
    resolve=resolve_commit,
    rev_parse=lambda ref: git("rev-parse", ref),
):
    """The base commit of bench-perf (None: not recordable) and its label.

    `version`, `resolve` and `rev_parse` are parameters so the self-test runs
    without a build and without history (CI checks out one commit).
    """
    if not a.base_sea_vc:
        base = rev_parse(a.base) if a.base else default_base(sha)
        return base, base[:10]
    rev, dirty = version(a.base_sea_vc)
    label = revision_label(rev, dirty)
    key = supplied_base(rev, dirty, resolve)
    if not a.base:
        return key, label
    ref = rev_parse(a.base)
    if key != ref:
        raise Refuse(
            f"--base {a.base} is {ref}, but {a.base_sea_vc} reports {label}"
            + (f" ({key})" if key else "")
            + ": pass the sea-vc built at that commit"
        )
    return ref, label


def gate_bench_perf(a, sha, sea_vc, families):
    base, label = perf_base(a, sha)
    print(f"perf-base: {base or label}", flush=True)
    # recorded runs are reused only when made by the binary in use now: a
    # record may hold runs of another build (Debug, other flags). Base runs
    # are matched when --base-sea-vc is given; otherwise the record is all
    # there is (entries of several binaries are named, old ones without a
    # sha256 are kept).
    base_bin = sha256(os.path.abspath(a.base_sea_vc)) if a.base_sea_vc else None
    base_dirs = bench_dirs(load_record(base), families, base_bin) if base else []
    head_dirs = bench_dirs(load_record(sha), families, sha256(sea_vc))
    interleave = not base_dirs
    if interleave and not a.base_sea_vc:
        raise Skip(
            f"no recorded bench gate of these {len(families)} families at the base "
            f"{label}: --base-sea-vc PATH"
        )
    for i in range(a.perf_runs):
        if interleave:
            g = run_bench_gate(os.path.abspath(a.base_sea_vc), a.par)
            if base:
                add_record(
                    base, os.path.abspath(a.base_sea_vc), g, families, supplied=True
                )
            base_dirs.append(g["out"])
        if len(head_dirs) <= i:
            g = run_bench_gate(sea_vc, a.par)
            add_record(sha, sea_vc, g, families)
            head_dirs.append(g["out"])
    runs = min(len(base_dirs), len(head_dirs))
    c = compare_perf(
        load_times(base_dirs, "cpu"),
        load_times(head_dirs, "cpu"),
        a.perf_threshold,
        a.perf_job_factor,
    )
    print(
        f"perf-total: base={c['base']:.2f} head={c['head']:.2f} ratio={c['ratio']:.3f}"
        f" jobs={c['jobs']} head-only={c['head-only']}"
        f" base-only={c['base-only']}"
    )
    for j, b, h in c["blowups"]:
        print(f"perf-blowup: {j} base={b:.2f} head={h:.2f} ratio={h / b:.2f}")
    for j, b, h in c["slower"][:10]:
        print(f"perf-slower: {j} base={b:.2f} head={h:.2f} ratio={h / b:.2f}")
    state = "success" if c["pass"] else "failure"
    if state == "failure" and runs < 3:
        print("perf-hint: rerun with --perf-runs 3 to rule out timing noise")
    return state, perf_description(c, a.perf_threshold, a.perf_job_factor, label, runs)


# ---------------------------------------------------------------- self-test
def self_test():
    lit = """Total Discovered Tests: 398
  Unsupported: 2 (0.50%)
  Passed     : 395 (99.25%)
  Failed     : 1 (0.25%)
"""
    c = parse_lit(lit)
    assert c == {"total": 398, "Unsupported": 2, "Passed": 395, "Failed": 1}, c
    d = lit_description(c, False, 125)
    assert d == "395/396 passed, 1 failed, 2 unsupported (2m05s)", d
    assert lit_description(parse_lit(""), True, 1) == "lit summary not found"
    g = parse_gate(
        "gate: quick configs=default jobs=228 runs=228 par=4\nout: /r/x\n"
        "verdicts: sat=10 unsat=218\nfailures: 0\ncounter-failures: 0\n"
        "wall: 61\ngate: pass\n"
    )
    assert g["out"] == "/r/x" and g["gate"] == "pass"
    suites = (
        "suite: public /p commit=1\nsuite: private /q commit=2\n"
        "family: private/secret-fam jobs=9 smoke=2 quick=1 full=0 hard=6 sat=1 "
        "args=--lower license='private: x'\n"
        "family: private/hard-only jobs=2 smoke=0 quick=0 full=1 hard=1 args= license='p'\n"
        "family: public/vcc jobs=234 smoke=228 quick=6 full=0 hard=0 unsat=234 "
        "args=--lower --seam license='Apache-2.0'\n"
        "family: public/nki jobs=5 smoke=3 quick=0 full=2 hard=0 args= license='A'\n"
    )
    census = parse_census(suites)
    assert census == {
        "private": {"secret-fam": 3},
        "public": {"vcc": 234, "nki": 3},
    }, census
    assert census_families(census) == [
        "private/secret-fam",
        "public/nki",
        "public/vcc",
    ]
    d = gate_description(g, census)
    assert d == (
        "228 jobs (public 2 fam, private 1 fam), 0 failures, 0 counter failures, "
        "wall 1m01s (smoke+quick)"
    ), d
    # counts only: no private suite, family or job name in a description
    assert "secret" not in d and len(d) <= DESC_MAX, d
    d = gate_description(g, {"public": census["public"]})
    assert "public 2 fam; private: not connected" in d and len(d) <= DESC_MAX, d
    base = {"a": [1.0, 2.0, 3.0], "b": [10.0], "c": [5.0]}
    head = {"a": [2.0, 2.0, 9.0], "b": [13.0], "d": [1.0]}
    c = compare_perf(base, head, 10)
    assert c["jobs"] == 2 and c["base"] == 12 and c["head"] == 15, c
    assert not c["pass"] and [j for j, _, _ in c["slower"]] == ["b"], c
    assert c["blowups"] == [] and c["head-only"] == 1, c
    assert c["base-only"] == 1, c
    assert compare_perf(base, base, 10)["pass"]
    # one job's blowup fails the gate even when the total stays in the limit
    base = {f"j{i}": [10.0] for i in range(50)} | {"x": [1.0]}
    head = dict(base, x=[8.0])
    c = compare_perf(base, head, 10)
    assert c["ratio"] < 1.1 and [j for j, _, _ in c["blowups"]] == ["x"], c
    assert not c["pass"], c
    assert compare_perf(base, dict(base, x=[2.5]), 10)["pass"]  # +1.5 s: no blowup
    assert compare_perf(base, head, 10, factor=10)["pass"]
    v = "sea-vc (sea-mlir 0.7.1 (v0.7.1-91-g1bcb09472074-dirty))\n  z3 5.4.2.0\n"
    assert parse_version_revision(v) == ("1bcb09472074", True)
    assert parse_version_revision(v.replace("-dirty", "")) == ("1bcb09472074", False)
    assert parse_version_revision("sea-vc (sea-mlir 0.7.1 (v0.7.1))\n") == (
        "v0.7.1",
        False,
    )
    assert parse_version_revision("sea-vc (sea-mlir (1bcb09472074))\n")[0] == (
        "1bcb09472074"
    )
    assert parse_version_revision("sea-vc (sea-mlir unknown)\n")[0] is None
    assert parse_version_revision("")[0] is None
    assert revision_label(*binary_revision("/nonexistent/sea-vc")) == UNVERSIONED
    assert revision_label("1bcb09472074", True) == "1bcb09472074-dirty"
    head = git("rev-parse", "HEAD")
    assert supplied_base(head[:10], False, resolve_commit) == head
    assert supplied_base(head, False, resolve_commit) == head
    assert supplied_base(head[:10], True, resolve_commit) is None
    assert supplied_base("0" * 10, False, resolve_commit) is None
    assert supplied_base(None, False, resolve_commit) is None
    # the base of bench-perf: --base alone, --base-sea-vc alone, both; two
    # made-up commits, resolved by stubs (no history needed)
    ns = argparse.Namespace
    h1, h2 = "1" * 40, "2" * 40
    known = {h1: h1, h1[:10]: h1, h2: h2, h2[:10]: h2}

    def res(r):
        return known.get(r)

    def rp(r):
        return known[r]

    def pb(base, ver, sha=h2):
        return perf_base(
            ns(base=base, base_sea_vc=None if ver is None else "/b/sea-vc"),
            sha,
            ver,
            res,
            rp,
        )

    assert pb(h2, None) == (h2, h2[:10])
    assert pb(None, lambda p: (h1, False)) == (h1, h1)
    assert pb(None, lambda p: (h1[:10], False)) == (h1, h1[:10])
    assert pb(None, lambda p: (h1, True)) == (None, h1 + "-dirty")
    assert pb(None, lambda p: ("3" * 10, False)) == (None, "3" * 10)
    assert pb(None, lambda p: (None, False)) == (None, UNVERSIONED)
    assert pb(h1, lambda p: (h1[:10], False)) == (h1, h1[:10])
    for rev, dirty in ((h2, False), (h1, True), (None, False), ("3" * 10, False)):
        try:
            pb(h1, lambda p, r=(rev, dirty): r)
            raise AssertionError("mismatch not refused")
        except Refuse as e:
            assert h1 in str(e) and "/b/sea-vc" in str(e), e
    assert "/" not in perf_description(c, 10, 2, UNVERSIONED, 1)
    d = perf_description(c, 10, 2, "0" * 10, 1)
    assert "1 over 2x" in d and len(d) <= DESC_MAX, d
    assert len(clip("x" * 200)) == DESC_MAX
    assert repo_slug("https://github.com/seahorn/sea-mlir.git") == "seahorn/sea-mlir"
    assert repo_slug("git@github.com:seahorn/sea-mlir") == "seahorn/sea-mlir"
    with tempfile.TemporaryDirectory() as d:
        rows = [
            {"job": "x", "config": "default", "verdict": "unsat", "cpu": 1.5},
            {"job": "y", "config": "default", "verdict": "timeout", "cpu": 9},
            {"job": "x", "config": "default+yices", "verdict": "unsat", "cpu": 7},
        ]
        with open(os.path.join(d, "rows.jsonl"), "w") as f:
            f.write("".join(json.dumps(r) + "\n" for r in rows))
        assert load_times([d], "cpu") == {"x": [1.5]}
        # stale record: a missing results dir is dropped, not a crash
        global BENCH_HOME
        old, BENCH_HOME = BENCH_HOME, os.path.join(d, "home")
        try:
            gone = os.path.join(d, "gone")
            save_record(
                "abc", {"sha": "abc", "vcc": [{"results": gone}, {"results": d}]}
            )
            os.makedirs(os.path.join(d, "empty"))
            save_record(
                "def", {"sha": "def", "bench": [{"results": os.path.join(d, "empty")}]}
            )
            assert load_record("abc")["vcc"] == [{"results": d}]
            assert load_record("abc")["bench"] == []
            assert load_record("def")["bench"] == []
            # the rewrite persisted: no second stale-record line
            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                assert load_record("abc")["vcc"] == [{"results": d}]
                assert load_record("def")["bench"] == []
            assert "stale-record" not in buf.getvalue(), buf.getvalue()
            # a base run is comparable only when it ran every family of HEAD's
            # run; old vcc-only records never are
            fams = ["private/f", "public/vcc"]
            save_record(
                "ghi",
                {
                    "sha": "ghi",
                    "vcc": [{"results": d}],
                    "bench": [
                        {"results": d, "families": ["public/vcc"]},
                        {"results": d, "families": [*fams, "public/nki"]},
                    ],
                },
            )
            assert bench_dirs(load_record("ghi"), fams) == [d]
            assert len(bench_dirs(load_record("ghi"), ["public/vcc"])) == 2
            assert bench_dirs(load_record("abc"), ["public/vcc"]) == []
            # a recorded run is reused only when the same binary made it
            save_record(
                "jkl",
                {
                    "sha": "jkl",
                    "bench": [
                        {
                            "results": d,
                            "families": fams,
                            "sea-vc": "/x/debug",
                            "sea-vc-sha256": "aaa",
                        },
                        {
                            "results": os.path.join(d, "empty"),
                            "families": fams,
                            "sea-vc": "/x/release",
                            "sea-vc-sha256": "bbb",
                        },
                        {"results": d, "families": fams},
                    ],
                },
            )
            os.makedirs(os.path.join(d, "empty"), exist_ok=True)
            with open(os.path.join(d, "empty", "rows.jsonl"), "w"):
                pass
            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                assert bench_dirs(load_record("jkl"), fams, "bbb") == [
                    os.path.join(d, "empty")
                ]
            out = buf.getvalue()
            assert out.count("skip-record: jkl") == 2 and "/x/debug" in out, out
            assert bench_dirs(load_record("jkl"), fams, "ccc") == []
            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                assert len(bench_dirs(load_record("jkl"), fams)) == 3
            assert buf.getvalue().count("mixed-record: jkl") == 3
        finally:
            BENCH_HOME = old
        # no suites: refuse (rc 2 in main)
        fake = os.path.join(d, "fake-bench.py")

        def fake_bench(code):
            with open(fake, "w") as f:
                f.write(code)

        fake_bench("import sys\nsys.exit('bench: no family matches public/vcc')\n")
        try:
            suite_census(fake)
            raise AssertionError("no refusal")
        except Refuse as e:
            assert "no benchmark suites connected" in str(e), e
        # other suites without a public family: refuse as well
        priv = (
            "family: private/x jobs=1 smoke=1 quick=0 full=0 hard=0 args= license='p'"
        )
        fake_bench(f"print({priv!r})\n")
        try:
            suite_census(fake)
            raise AssertionError("no refusal")
        except Refuse as e:
            assert "no benchmark suites connected" in str(e), e
        # public alone: run, said so in the description
        fake_bench(f"print({suites!r})\n")
        assert suite_census(fake) == census

        # call order: with suites missing, attest() refuses before the build
        # and before any post
        def boom(*_a, **_k):
            raise AssertionError("ran after the suites check")

        g = globals()
        names = ("tree_state", "git", "ensure_build", "post", "suite_census")
        names += ("gate_check_sea", "run_bench_gate", "add_record", "gate_bench_perf")
        saved = {k: g[k] for k in names}
        real_census = suite_census
        g.update(
            tree_state=lambda: ("0" * 40, False),
            git=lambda *a: "https://github.com/o/r",
            ensure_build=boom,
            post=boom,
            suite_census=lambda: real_census(fake),
        )
        try:
            fake_bench("import sys\nsys.exit('bench: no family matches public/vcc')\n")
            ns = argparse.Namespace(repo=None, only="bench-vcc,check-sea")
            try:
                attest(ns)
                raise AssertionError("no refusal")
            except Refuse as e:
                assert "no benchmark suites connected" in str(e), e
            fake_bench(f"print({suites!r})\n")
            posted = []
            g.update(
                ensure_build=lambda a: "/b",
                post=lambda a, sha, ctx, st, desc: posted.append((ctx, st, desc)),
                gate_check_sea=lambda a, b: ("success", "1/1 passed (1s)"),
                run_bench_gate=lambda v, par: {
                    "header": "quick configs=default jobs=240 runs=240 par=4",
                    "out": "/r",
                    "failures": "1",
                    "counter-failures": "0",
                    "wall": "70",
                    "pass": False,
                },
                add_record=lambda *a, **k: None,
                gate_bench_perf=lambda a, sha, v, fams: ("success", f"{len(fams)}"),
            )
            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                rc = attest(argparse.Namespace(repo=None, only=None, par=4))
            assert rc == 1, rc
            ctx = [c for c, _, _ in posted]
            assert ctx == [
                "sea-mlir/check-sea",
                "sea-mlir/bench-vcc",
                "sea-mlir/bench-perf",
            ], posted
            assert posted[1][1] == "failure" and posted[2][2] == "3", posted
            assert all("secret" not in desc for _, _, desc in posted), posted

            # a gate that could not run gets an error status
            def skipped(v, par):
                raise Skip("test")

            posted.clear()
            g.update(run_bench_gate=skipped)
            with contextlib.redirect_stdout(io.StringIO()):
                rc = attest(argparse.Namespace(repo=None, only="bench-vcc", par=4))
            assert rc == 3, rc
            assert [(c, st) for c, st, _ in posted] == [
                ("sea-mlir/bench-vcc", "error"),
            ], posted
        finally:
            g.update(saved)
        try:
            import yaml  # noqa: F401
        except ImportError:
            pass
        else:
            env = os.environ.get("SEA_BENCH_SUITES")
            os.environ["SEA_BENCH_SUITES"] = os.path.join(d, "none")
            try:
                suite_census()
                raise AssertionError("no refusal")
            except Refuse:
                pass
            finally:
                if env is None:
                    del os.environ["SEA_BENCH_SUITES"]
                else:
                    os.environ["SEA_BENCH_SUITES"] = env
    print("self-test: pass")
    return 0


def main():
    argv = sys.argv[1:]
    cmake_args = []
    if "--" in argv:
        i = argv.index("--")
        argv, cmake_args = argv[:i], argv[i + 1 :]
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--agent", action="store_true", help="print the guide")
    p.add_argument("--self-test", action="store_true")
    p.add_argument("--only", help=f"comma-separated gates ({','.join(GATES)})")
    p.add_argument("--dry-run", action="store_true")
    p.add_argument("--build", default=os.path.join(REPO, "build-attest"))
    p.add_argument("--base", help="base commit of bench-perf")
    p.add_argument("--base-sea-vc", help="a sea-vc built at the base")
    p.add_argument("--perf-runs", type=int, default=1)
    p.add_argument("--perf-threshold", type=float, default=10.0, help="percent")
    p.add_argument(
        "--perf-job-factor",
        type=float,
        default=2.0,
        help="a job slower by this factor (and 2 s) fails bench-perf",
    )
    p.add_argument("--par", type=int, default=4)
    p.add_argument(
        "--repo", help="OWNER/NAME (default: the public remote, else origin)"
    )
    a = p.parse_args(argv)
    if a.perf_job_factor <= 1:
        p.error("--perf-job-factor must be greater than 1")
    a.cmake_args = cmake_args
    if a.agent:
        print(AGENT, end="")
        return 0
    if a.self_test:
        return self_test()
    try:
        return attest(a)
    except Refuse as e:
        print(f"attest: refused: {e}")
        return 2


if __name__ == "__main__":
    sys.exit(main())
