#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""output-diff: compare the output of two builds of sea-vc / sea-run over a
corpus and an argument matrix.

The gate of a change that must not change what the tools print (a timer,
statistics or solver refactoring): every job runs OLD and NEW with the same
arguments, and stdout, stderr and the exit status must agree after the
timings and memory sizes are masked. Per job, the multiset of stat keys
(`key: ...` lines) and of BRUNCH_STAT keys is compared too, so a stat line
that moves, appears or disappears is named.
"""

import argparse
import collections
import concurrent.futures as cf
import difflib
import glob
import json
import os
import re
import signal
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import exit_status  # noqa: E402
import run_group  # noqa: E402

AGENT = """\
output-diff: compare what two builds of sea-vc / sea-run print, over a
corpus x an argument matrix x the output formats (text, jsonl).
WHY: the gate of a refactoring that must not change output (timers, the
  stats registry, the solver factory): every job must be identical after
  masking timings and memory sizes, and keep its stat and BRUNCH_STAT keys.
USAGE:
  utils/output-diff.py --old <bin-dir> --new <bin-dir> [inputs...]
      [--quick] [--include-nonterminating] [--par 2] [--timeout 300 (30 with --quick)] [--jobs REGEX] [--sample N]
      [--exclude REGEX (default ^VC/limits/: the --timeout tests)]
      [--matrix FILE] [--entry 'NAME TOOL [FLAGS]: ARGS']... [--select A,B]
      [--formats text,jsonl] [--vc-common ARGS] [--run-common ARGS]
      [--keep DIR] [--quiet] [--print-matrix]
  utils/output-diff.py --self-test     (the masks and the key lists; no build)
  <bin-dir> holds sea-vc and sea-run (OLD = NEW: the noise floor).
CORPUS (no inputs): $SEA_BENCH_SUITES/vcc, and the standalone programs of
  test/VC and test/Interp (no split markers) of the source tree the --new
  build was configured from (--old, then the working directory, then this
  script's tree, when it has none). A directory is searched
  recursively for *.mlir; files with `// -----` or `//---` are skipped.
PROGRAMS: an input whose text holds `sea.program` twice or more is listed
  by each build's `sea-opt <input>` (the top-level sea.program ops of the
  module the tools parse; sea-opt must be in both bin dirs). With two or
  more programs every entry runs once per program with --program=<name>,
  job `<input>@<name>`; an entry whose ARGS hold --program runs once.
  Builds listing different programs: `programs: <input> error why=..`, no
  job. A job both sides refuse with "several programs; pick one with
  --program" is an error (why=several-programs), never identical.
  --jobs / --exclude / --sample select inputs, before the listing.
  Every input runs every matrix entry; --quick drops the heavy entries only
  for inputs under $SEA_BENCH_SUITES (the bench corpus): the small programs of
  test/VC and test/Interp run every entry, heavy ones included.
  --quick also leaves out, for the programs of QUICK_SLOW (VC/split/int-leaves,
  VC/seam/Inputs/{array_list_swap,nki-scatter-K4-int8,nki-dyn-add-M4H4-nopre,
  nki-dyn-add-M4H4-good}, VC/intrinsics-unsat: 40-215 s each over the matrix),
  every entry but seam-stats, smt2, run and fuzz, and defaults --timeout to 30
  (a timeout still makes the status incomplete). The full mode runs them all,
  except the four jobs of NONTERMINATING (lambda on nki-dyn-add-M4H4-good,
  nki-dyn-add-M4H4-nopre and nki-scatter-K4-int8; reach on array_list_swap).
  Measured once; re-measure (one side, text, --timeout 30) when the
  quick run grows past ~10 min.
  An input that is neither a directory nor a file: `error: no input <path>`.
MATRIX: one entry per line, `NAME TOOL [FLAGS]: ARGS` (# comments);
  TOOL sea-vc | sea-run; FLAGS: heavy (skipped by --quick on bench inputs), text / jsonl
  (only that format). --vc-common / --run-common are appended to every
  entry of that tool (default sea-vc: --log=vc.phase,lower.pass,vc.solve
  --mlir-disable-threading: one thread lowers the programs of a module, so
  the order of log lines and diagnostics is fixed. A difference in the order
  that only the parallel lowering shows is not seen).
  Before any job, every --flag of the matrix must be an option of both
  binaries (--help-hidden), else status 2: a flag one side does not know
  would make both sides fail alike and compare identical.
MASKS (both sides): a number keeps its shape: sign and number of fraction
  digits (0.061 -> T.3, -0.1 -> -T.1, an integer -> T), so `time=2` and
  `time=0.002` differ, and so do 0.061 and 0.061000.
  <name>time[:] <d.ddd>, time= execs/s= steps/s=, rss-mb= vm-mb= peak-rss-mb=,
  slowest-op[-at]=, `<key>-mb[:] <n>`, the tool.version line, the bin dir,
  the load address and the module offset of a crash backtrace frame
  (` #N 0x...`, `(<bin>/sea-vc+0x...)`; macOS `N  sea-vc  0x...`); in
  ` #N` frame lines only, the source paths: the side's build and source
  dirs (its CMakeCache.txt) and any dir before a `/../` (a compile dir;
  ccache may name another checkout's) -> <src>/ (`<src>/lib/X.cpp:187:48`;
  file, line and column kept);
  JSON-object lines (jsonl stdout, jsonl log events on stderr): every
  string field masked as text, a decimal field whose name contains `time`
  (timeout stays), a string field whose name ends in `time` and that holds
  a decimal only ("time":"0.012", the part records of --check-inb and
  --split-asserts; it stays a string), an integer field whose name ends in -mb / _mb, and the
  value of a stat record whose key does. Types are kept (3 and "3" differ);
  a line with a duplicate key is compared as text; spacing between tokens of
  a record is masked. --smt2 jobs: the query on stdout unmasked, the stat
  lines (stderr; under jsonl, the stat records among the stdout lines, masked
  like any record) compared and their key lists taken from there.
OUTPUT (stdout):
  programs: inputs=<n> multi=<inputs with several> programs=<inputs, each
      counted once per program>
  programs: <input> error why=program-lists_old=<names>_new=<names>
  <job> <entry> <format> identical [rc=<n>]
  <job> <entry> <format> DIFF [stdout] [stderr] [rc=<old>/<new>]
      [keys=+k,-k] [brunch=+k,-k]  then indented first differing lines
  <job> <entry> <format> UNDOCUMENTED undocumented-status=old:<n>,new:<n>
      both sides agree, on an exit status the tool does not document
      (utils/exit_status.py; docs/agents/<tool>/status.md): a failure
  <job> <entry> <format> SIGNAL signal=old:<SIGNAME>,new:<SIGNAME>
      both sides agree, and a signal ended both (a crash): a failure.
      A DIFF or timeout line has the same undocumented-status= and signal=
      fields, with the sides concerned
  <job> <entry> <format> timeout side=old (new not run)|new | error why=..
  entry: <name> tool=<t> jobs=<n> identical=<n> diff=<n> rc-nonzero=<n>
      secs=<run time of both sides>
  total: jobs=<n> identical=<n> diff=<n> keys-diff=<n> brunch-diff=<n>
      timeout=<n> error=<n> undocumented=<jobs with such a status on a side>
      signal=<jobs with a side ended by a signal>
  quick-excluded: <input> entries=<e>,...   [--quick: a QUICK_SLOW program]
  skipped: <entry>=<n>,... (--quick: jobs left out: heavy entries on bench
      inputs, QUICK_SLOW programs)   [only with --quick]
  nonterminating-skipped: <input> entries=<e>,...   [a NONTERMINATING job]
  skipped-nonterminating: <n>   (entries skipped; always printed;
      --include-nonterminating runs them: up to 96 GB each, never end)
  wall: <s>
  status: pass | fail | incomplete
  entry: <name> all-failed   (every job of the entry failed alike on both
      sides: it checked nothing)
  rc-nonzero counts jobs that failed alike on both sides (partial failures
  are allowed and reported).
STATUS: 0 pass (every job identical); 1 some job DIFF, or with an
  undocumented exit status or a side ended by a signal; 2 a timeout, an
  error, a bad matrix, a missing input or an all-failed entry (checked in
  this order).
--keep DIR writes both sides' stdout / stderr of every non-identical job.
"""

# --quick: the test programs that take 40-215 s per side-format over the
# matrix (measured once, one side, text, 30 s cap: 615 of 884 s over
# test/VC + test/Interp). Quick mode runs only QUICK_LIGHT on them; the full
# mode runs everything. Re-measure when the list looks stale.
QUICK_SLOW = (
    "VC/split/int-leaves",
    "VC/seam/Inputs/array_list_swap",
    "VC/seam/Inputs/nki-scatter-K4-int8",
    "VC/seam/Inputs/nki-dyn-add-M4H4-nopre",
    "VC/seam/Inputs/nki-dyn-add-M4H4-good",
    "VC/intrinsics-unsat",
)
# Full mode: jobs (entry, program) that do not terminate. Each ran past 1200 s
# with identical progress on two builds, and costs up to 96 GB of memory.
#   nki-dyn-add in lambda: still encoding at 1200 s (memmove encoding, 25M
#     nodes, 44 GB peak).
#   nki-scatter-K4-int8 in lambda: stalls in the eager Ackermann phase
#     (88-96 GB).
#   array_list_swap in reach: stalls (1 GB).
# Their other entries (default, seam, smt2, ...) stay compared. The lit tests
# never run these modes on these inputs. --include-nonterminating runs them.
NONTERMINATING = {
    ("lambda", "VC/seam/Inputs/nki-dyn-add-M4H4-good"),
    ("lambda", "VC/seam/Inputs/nki-dyn-add-M4H4-nopre"),
    ("lambda", "VC/seam/Inputs/nki-scatter-K4-int8"),
    ("reach", "VC/seam/Inputs/array_list_swap"),
}
QUICK_LIGHT = ("seam-stats", "smt2", "run", "fuzz")
QUICK_TIMEOUT = 30

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.dirname(HERE)


V = " --lower --widen-memory=8"
SEAM = V + " --seam --seam-stats --brunch-stats"
# The plan's matrix (stage 0). `heavy` (skipped by --quick): extra solver checks,
# the plain array encoding (default, lambda): minutes per vcc job, some past
# the timeout.
DEFAULT_MATRIX = f"""\
default sea-vc heavy:{V}
seam-stats sea-vc:{SEAM}
lambda sea-vc heavy:{V} --mem=lambda --brunch-stats
words sea-vc heavy:{SEAM} --seam-words=auto --words-check
eq-audit sea-vc heavy:{SEAM} --eq-audit
split-auto sea-vc heavy:{SEAM} --split-auto
reach sea-vc heavy:{V} --reach --brunch-stats
smt2 sea-vc text:{V} --seam --smt2
run sea-run: --missing=zero
fuzz sea-run: --fuzz=200 --seed=1
"""

# Appended to every sea-vc entry. --mlir-disable-threading: the lowering runs
# on the programs of a module in parallel, so the order of its log lines and
# error diagnostics, and the first location of a warning printed once, change
# from run to run, and a build differs from itself. One thread fixes the
# order; it also hides order differences of the parallel lowering, which this
# gate therefore does not see.
VC_COMMON = "--log=vc.phase,lower.pass,vc.solve --mlir-disable-threading"

# Masks keep the shape of a number: sign, and the number of fraction digits
# (0.061 -> T.3, -0.1 -> -T.1, an integer -> T), so a time printed as an
# integer where a decimal was printed is a difference.
TIME = re.compile(r"(\S*time\S*:? )(-?)[0-9]+\.([0-9]+)")
TIME_KV = re.compile(r"\b((?:time|execs/s|steps/s)=)(-?)[0-9]+(?:\.([0-9]+))?")
MEM_KV = re.compile(r"(?<![\w-])((?:rss|vm|peak-rss)-mb=)[0-9]+")
SLOWEST = re.compile(r"(?<![\w-])(slowest-op(?:-at)?=)\S+")
MB_LINE = re.compile(r"(\S*-mb:? )[0-9]+")
VERSION = re.compile(r"^(tool\.version: ).*$", re.M)
# a frame of LLVM's crash backtrace: the load address differs per run (ASLR)
FRAME = re.compile(r"^( *#[0-9]+ )0x[0-9a-f]+", re.M)
# the module offset of a frame (`(<bin>/sea-vc+0x8f5a1b)`, `(libc.so.6+0x45330)`
# on Linux): a different binary has other offsets
FRAME_OFFSET = re.compile(r"^( *#[0-9]+ .*\([^()\s]*\+)0x[0-9a-f]+(\))$", re.M)
# macOS style: `3  sea-vc  0x0000000104a3c1b0 symbol + 56`
FRAME_MAC = re.compile(r"^([0-9]+ +\S+ +)0x[0-9a-f]+", re.M)
# a frame's source path: the directory the object was compiled in, then
# `../` (sources compiled relative to the build dir, as with ccache's
# base_dir): ccache hands out an object compiled in another checkout, so
# the directory names whichever checkout compiled it first. Masked up to
# the first `/../`: `<src>/lib/X.cpp:187:48` (mask_frame_paths).
FRAME_LINE = re.compile(r"^ *#[0-9]+ .*$", re.M)
COMPILE_DIR = re.compile(r"(?<![\w.<>-])/[^\s:()]*?/(?=\.\./)")
KEY = re.compile(r"^([A-Za-z_][\w.\-/]*):(?: |$)")
BRUNCH = re.compile(r"^BRUNCH_STAT (\S+)")
DECIMAL = re.compile(r"(-?)[0-9]+\.([0-9]+)")
INTEGER = re.compile(r"[0-9]+")
TOOLS = ("sea-vc", "sea-run")


# ------------------------------------------------------------- normalization
def _shape(m):
    """`prefix` + sign + T[.n]: the shape of the masked number."""
    frac = m.group(3)
    return f"{m.group(1)}{m.group(2)}T" + (f".{len(frac)}" if frac else "")


def mask_numbers(s):
    s = MEM_KV.sub(r"\1M", TIME_KV.sub(_shape, TIME.sub(_shape, s)))
    return SLOWEST.sub(r"\1X", s)


def mask_frame_paths(s, roots=()):
    """The source paths of crash backtrace frames (` #N ...` lines only):
    the side's build and source directories (`roots`, from its
    CMakeCache.txt) -> <build>/ and <src>/, any directory before a `/../`
    -> <build>/, and <build>/../ -> <src>/ (the build dir a child of the
    source tree; a build with absolute paths names <src>/lib/X.cpp). File
    names, lines and columns are kept: a moved line in a frame is a
    difference."""

    def frame(m):
        line = m.group(0)
        for path, tag in roots:
            line = line.replace(path.rstrip("/") + "/", tag + "/")
        line = COMPILE_DIR.sub("<build>/", line)
        # a build compiled with absolute paths names <src>/lib/X.cpp
        return line.replace("<build>/../", "<src>/")

    return FRAME_LINE.sub(frame, s)


def mask_text(s, bindir=None, roots=()):
    """Text with timings, memory sizes and the version masked."""
    if bindir:
        s = s.replace(bindir.rstrip("/") + "/", "<bin>/")
    s = mask_numbers(s)
    s = MB_LINE.sub(r"\1M", s)
    s = mask_frame_paths(s, roots)
    s = FRAME.sub(r"\1ADDR", s)
    s = FRAME_OFFSET.sub(r"\1OFF\2", s)
    s = FRAME_MAC.sub(r"\1ADDR", s)
    return VERSION.sub(r"\1V", s)


def _timeish(name):
    return "time" in name


def _mbish(name):
    return name.endswith("-mb") or name.endswith("_mb")


class Num:
    """A JSON number as written; a mask is a Num too (`T.3`, `M`), so a
    number never compares equal to a string."""

    def __init__(self, text, integer):
        self.text, self.integer = text, integer


class DuplicateKey(Exception):
    pass


def _object(pairs):
    d = {}
    for k, v in pairs:
        if k in d:
            raise DuplicateKey(k)
        d[k] = v
    return d


def _num_mask(v, name):
    """The mask of the time or memory size v of field `name`, or None: a Num
    for a number, a string for a time written as one ("time":"0.012")."""
    if isinstance(v, str) and name.endswith("time"):
        m = DECIMAL.fullmatch(v)
        return f"{m.group(1)}T.{len(m.group(2))}" if m else None
    if not isinstance(v, Num):
        return None
    if not v.integer and _timeish(name):
        m = DECIMAL.fullmatch(v.text)
        if m:
            return Num(f"{m.group(1)}T.{len(m.group(2))}", False)
    if v.integer and _mbish(name) and INTEGER.fullmatch(v.text):
        return Num("M", True)
    return None


def mask_json(x, bindir=None, roots=()):
    """A parsed jsonl record (numbers as Num) with timings masked."""
    if isinstance(x, list):
        return [mask_json(v, bindir, roots) for v in x]
    if not isinstance(x, dict):
        return mask_text(x, bindir, roots) if isinstance(x, str) else x
    key = x.get("key") if isinstance(x.get("key"), str) else ""
    out = {}
    for k, v in x.items():
        if isinstance(v, (dict, list)):
            out[k] = mask_json(v, bindir, roots)
        elif k == "value" and key == "tool.version":
            out[k] = "V"
        elif _num_mask(v, k) is not None:
            out[k] = _num_mask(v, k)
        elif k == "value" and _num_mask(v, key) is not None:
            out[k] = _num_mask(v, key)
        elif isinstance(v, str):
            out[k] = mask_text(v, bindir, roots)
        else:
            out[k] = v
    return out


def dump(x):
    """Canonical text of a masked record: compact (spacing is masked), a
    string quoted, a number as written."""
    if isinstance(x, Num):
        return x.text
    if isinstance(x, list):
        return "[" + ",".join(dump(v) for v in x) + "]"
    if isinstance(x, dict):
        return "{" + ",".join(json.dumps(k) + ":" + dump(v) for k, v in x.items()) + "}"
    return json.dumps(x)


def parse_record(line):
    """The record of a JSON-object line, or None (not JSON, not an object,
    a duplicate key: the line is then compared as text)."""
    try:
        r = json.loads(
            line,
            parse_float=lambda t: Num(t, False),
            parse_int=lambda t: Num(t, True),
            object_pairs_hook=_object,
        )
    except (json.JSONDecodeError, DuplicateKey):
        return None
    return r if isinstance(r, dict) else None


def mask_lines(text, bindir, raw_text=False, roots=()):
    """Text with every JSON-object line masked as a record, the other
    lines as text (jsonl stdout, and the jsonl log events on stderr), or
    as they are (raw_text: the query of --smt2)."""
    lines = []
    for line in text.splitlines():
        r = parse_record(line) if line.startswith("{") else None
        if r is not None:
            lines.append(dump(mask_json(r, bindir, roots)))
        else:
            lines.append(line if raw_text else mask_text(line, bindir, roots))
    return "".join(x + "\n" for x in lines)


def normalize(stdout, stderr, smt2, bindir, roots=()):
    """(stdout, stderr) as compared. --smt2: stdout is the query, kept as
    it is; the jsonl records among its lines (the stat records) are masked."""
    return (
        mask_lines(stdout, bindir, raw_text=smt2, roots=roots),
        mask_lines(stderr, bindir, roots=roots),
    )


def stdout_texts(stdout, fmt):
    """The text lines of stdout: jsonl records' `text` fields (split at
    newlines), other lines as they are."""
    if fmt != "jsonl":
        return stdout.splitlines()
    out = []
    for line in stdout.splitlines():
        try:
            r = json.loads(line)
        except json.JSONDecodeError:
            out.append(line)
            continue
        if isinstance(r, dict) and isinstance(r.get("text"), str):
            out += r["text"].split("\n")
        else:
            out.append(line)
    return out


def keys(stdout, fmt):
    """(Counter of stat keys, Counter of BRUNCH_STAT keys) of stdout."""
    stat, brunch = collections.Counter(), collections.Counter()
    for line in stdout_texts(stdout, fmt):
        m = BRUNCH.match(line)
        if m:
            brunch[m.group(1)] += 1
            continue
        m = KEY.match(line)
        if m:
            stat[m.group(1)] += 1
    return stat, brunch


def key_diff(old, new):
    """`+k` for keys NEW has more often, `-k` for keys OLD has more often."""
    d = [f"+{k}" for k in sorted(new) if new[k] > old.get(k, 0)]
    d += [f"-{k}" for k in sorted(old) if old[k] > new.get(k, 0)]
    return d


def first_diff(a, b, n=3):
    """The first differing lines of a and b (unified diff, n lines)."""
    out = []
    for line in difflib.unified_diff(
        a.splitlines(), b.splitlines(), "old", "new", n=0, lineterm=""
    ):
        if line.startswith(("---", "+++")):
            continue
        out.append(line)
        if len(out) >= n * 2 + 1:
            break
    return out


# ------------------------------------------------------------------- matrix
class Entry:
    def __init__(self, name, tool, flags, args):
        self.name, self.tool, self.flags, self.args = name, tool, flags, args

    @property
    def heavy(self):
        return "heavy" in self.flags

    def formats(self, formats):
        only = [f for f in ("text", "jsonl") if f in self.flags]
        return [f for f in formats if not only or f in only]

    def __str__(self):
        head = " ".join([self.name, self.tool] + self.flags)
        return f"{head}: {' '.join(self.args)}"


def parse_entry(line):
    head, sep, args = line.partition(":")
    words = head.split()
    if not sep or len(words) < 2:
        raise ValueError(f"matrix entry {line!r}: expected `NAME TOOL [FLAGS]: ARGS`")
    name, tool, flags = words[0], words[1], words[2:]
    if tool not in TOOLS:
        raise ValueError(f"matrix entry {name}: tool {tool!r} is not one of {TOOLS}")
    bad = [f for f in flags if f not in ("heavy", "text", "jsonl")]
    if bad:
        raise ValueError(f"matrix entry {name}: unknown flag(s) {bad}")
    return Entry(name, tool, flags, args.split())


def parse_matrix(text):
    out = []
    for line in text.splitlines():
        line = line.split("#", 1)[0].strip()
        if line:
            out.append(parse_entry(line))
    names = [e.name for e in out]
    dup = sorted({n for n in names if names.count(n) > 1})
    if dup:
        raise ValueError(f"matrix: duplicate entry names {dup}")
    return out


HELP_OPT = re.compile(r"^\s+--([A-Za-z0-9][\w-]*)", re.M)


def known_options(binary):
    p = subprocess.run(
        [binary, "--help-hidden"], capture_output=True, text=True, timeout=60
    )
    return set(HELP_OPT.findall(p.stdout + p.stderr))


def check_flags(matrix, sides, common):
    """Messages for the matrix flags some binary does not accept."""
    errors = []
    for tool in TOOLS:
        entries = [e for e in matrix if e.tool == tool]
        if not entries:
            continue
        for side, bindir in sides:
            path = os.path.join(bindir, tool)
            if not os.access(path, os.X_OK):
                errors.append(f"{side}: no executable {path}")
                continue
            opts = known_options(path)
            for e in entries:
                for a in e.args + common[tool]:
                    if not a.startswith("--"):
                        continue
                    name = a[2:].split("=", 1)[0]
                    if name not in opts:
                        errors.append(
                            f"{side}: {tool} does not accept --{name} (entry {e.name})"
                        )
    return sorted(set(errors))


# ------------------------------------------------------------------- corpus
SPLIT = re.compile(r"^//( -----|---)", re.M)


def standalone(path):
    try:
        text = open(path, errors="replace").read()
    except OSError:
        return False
    return "sea.program" in text and not SPLIT.search(text)


def collect(inputs):
    """[(job name, path)] of the inputs: files as given, directories
    recursively (standalone programs only)."""
    jobs = []
    for i in inputs:
        if os.path.isdir(i):
            root = os.path.abspath(i)
            tag = os.path.basename(root.rstrip("/"))
            for f in sorted(
                glob.glob(os.path.join(root, "**", "*.mlir"), recursive=True)
            ):
                if standalone(f):
                    rel = os.path.relpath(f, root)[: -len(".mlir")]
                    jobs.append((f"{tag}/{rel}", f))
        elif os.path.isfile(i):
            jobs.append((os.path.basename(i).removesuffix(".mlir"), os.path.abspath(i)))
        else:
            raise ValueError(f"no input {i}")
    return jobs


def bench_root():
    suites = os.environ.get("SEA_BENCH_SUITES")
    return os.path.realpath(suites) + os.sep if suites else None


def is_bench(path):
    """Whether the input lies under $SEA_BENCH_SUITES (the bench corpus)."""
    root = bench_root()
    return bool(root) and (os.path.realpath(path) + os.sep).startswith(root)


def _is_root(d):
    return os.path.isdir(os.path.join(d, "test", "VC")) and os.path.isdir(
        os.path.join(d, "test", "Interp")
    )


def build_tree(bindir):
    """(build dir, source dir) of the CMakeCache.txt at most two levels
    above bindir, or (None, None)."""
    d = os.path.abspath(bindir) if bindir else None
    for _ in range(3 if d else 0):
        cache = os.path.join(d, "CMakeCache.txt")
        if os.path.isfile(cache):
            for line in open(cache, errors="replace"):
                if line.startswith("CMAKE_HOME_DIRECTORY:"):
                    return d, line.split("=", 1)[1].strip()
            return d, None
        d = os.path.dirname(d)
    return None, None


def frame_roots(bindir):
    """The masks of a side's backtrace paths: [(dir, tag)], the build dir
    first (it lies inside the source tree)."""
    build, src = build_tree(bindir)
    return [(p, t) for p, t in ((build, "<build>"), (src, "<src>")) if p]


def repo_root(bindirs):
    """The source tree of the default inputs: the one the --new (then
    --old) build was configured from (CMAKE_HOME_DIRECTORY of the
    CMakeCache.txt above its bin directory), else the tree of the working
    directory (the nearest parent with test/VC), else the one of this
    script. The inputs belong to the build under test, not to wherever the
    script is run from."""
    for b in bindirs:
        home = build_tree(b)[1]
        if home and _is_root(home):
            return home
    d = os.getcwd()
    while True:
        if _is_root(d):
            return d
        if os.path.dirname(d) == d:
            return SRC
        d = os.path.dirname(d)


def default_inputs(root):
    suites = os.environ.get("SEA_BENCH_SUITES")
    vcc = os.path.join(suites, "vcc") if suites else None
    if not vcc or not os.path.isdir(vcc):
        return None
    return [vcc, os.path.join(root, "test", "VC"), os.path.join(root, "test", "Interp")]


# ----------------------------------------------------------------- programs
# What sea-vc and sea-run say for a module of several programs without
# --program: both sides fail alike, which would compare identical.
PICK_ONE = "several programs; pick one with --program"
# the option of each tool that picks one program of several
PROGRAM_OPTION = {"sea-vc": "--program", "sea-run": "--program"}
# a top-level op of the module as sea-opt prints it (nested ops are
# indented deeper): the tools take the programs among the module's
# top-level ops
PROGRAM_LINE = re.compile(r"^  sea\.program @(\S+?)(?=[ {]|$)", re.M)
BARE_NAME = re.compile(r"[A-Za-z_][\w$.]*")


def maybe_several(path):
    """Whether the text of path may hold several programs: `sea.program`
    occurs at least twice (one occurrence or none: one program at most)."""
    try:
        return open(path, errors="replace").read().count("sea.program") > 1
    except OSError:
        return False


def list_programs(bindir, path, timeout):
    """The programs of path as this build sees them: the names of the
    top-level sea.program ops of the module that its sea-opt parses and
    prints. (names, None), or (None, why) when sea-opt fails."""
    try:
        p = subprocess.run(
            [os.path.join(bindir, "sea-opt"), path],
            capture_output=True,
            text=True,
            errors="replace",
            timeout=timeout,
            stdin=subprocess.DEVNULL,
        )
    except subprocess.TimeoutExpired:
        return None, "sea-opt-timeout"
    except OSError as e:
        return None, str(e).replace(" ", "_")
    if p.returncode:
        return None, f"sea-opt-rc={p.returncode}"
    names = PROGRAM_LINE.findall(p.stdout)
    odd = [n for n in names if not BARE_NAME.fullmatch(n)]
    if odd:
        # a quoted symbol name: not read back here; never guessed
        return None, "quoted-program-name=" + odd[0]
    return names, None


def programs_of(path, sides, timeout):
    """(programs, error) of an input: None for one job without --program
    (neither build lists two programs or more: one program at most, or
    sea-opt does not parse it, and a PICK_ONE answer of both sides is then
    an error of the job); a list of two or more names for one job per
    program; an error when the builds list different programs and one of
    them two or more."""
    if not maybe_several(path):
        return None, None
    got = {side: list_programs(bindir, path, timeout) for side, bindir in sides}
    (old, why_o), (new, why_n) = got["old"], got["new"]
    if why_o or why_n:
        # a refused listing (a quoted name, a sea-opt failure) with several
        # programs in the text: no job, never one job that hides the reason
        what = lambda n, w: ",".join(n) if n is not None else w
        return None, f"program-lists old={what(old, why_o)} new={what(new, why_n)}"
    if all(n is None or len(n) < 2 for n in (old, new)):
        # one job; where the builds differ, the job's comparison shows it
        return None, None
    if old != new:
        what = lambda n, w: ",".join(n) if n is not None else w
        return None, f"program-lists old={what(old, why_o)} new={what(new, why_n)}"
    return old, None


# --------------------------------------------------------------------- jobs
def run_side(bindir, tool, path, args, timeout):
    """(rc, stdout, stderr, seconds) or (None, ..) on a timeout. The run is a
    session of its own: its child sea-vc processes (--split-asserts,
    --check-inb, --unroll-check-cuts) end with it, on a timeout and when it
    crashed and left them running."""
    t = time.monotonic()
    try:
        with run_group.LIVE_LOCK:
            p = subprocess.Popen(
                [os.path.join(bindir, tool), path] + args,
                stdin=subprocess.DEVNULL,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                text=True,
                errors="replace",
                start_new_session=True,
            )
            run_group.LIVE_GROUPS.add(p.pid)
    except OSError as e:
        return "error", "", str(e), time.monotonic() - t
    try:
        out, err = p.communicate(timeout=timeout)
        return p.returncode, out, err, time.monotonic() - t
    except subprocess.TimeoutExpired:
        # SIGTERM first: sea-vc's handler removes its job directories
        run_group.kill_group(p.pid, signal.SIGTERM)
        try:
            p.communicate(timeout=run_group.KILL_GRACE)
        except subprocess.TimeoutExpired:
            pass
        run_group.kill_group(p.pid, signal.SIGKILL)
        p.communicate()
        return None, "", "", time.monotonic() - t
    finally:
        # the children that are left; none in a run that ended as it should.
        # The leader is reaped already (communicate), so in theory its pid can
        # be reused and the signal reach another group: the small window that
        # run_group.py describes
        run_group.kill_group(p.pid, signal.SIGKILL)
        with run_group.LIVE_LOCK:
            run_group.LIVE_GROUPS.discard(p.pid)


def signal_name(rc):
    """The signal of a return code rc < 0: SIGSEGV for -11."""
    try:
        return signal.Signals(-rc).name
    except ValueError:  # a real-time signal has no name
        return f"SIG{-rc}"


def one(task, a):
    (job, path, program), entry, fmt = task
    args = entry.args + a.common[entry.tool] + [f"--format={fmt}"]
    if program is not None:
        args = [f"{PROGRAM_OPTION[entry.tool]}={program}"] + args
    smt2 = "--smt2" in entry.args
    sides = {}
    sides["old"] = run_side(a.old, entry.tool, path, args, a.timeout)
    if sides["old"][0] is None:
        # nothing to compare: do not spend another timeout on NEW
        sides["new"] = ("skipped", "", "", 0.0)
    else:
        sides["new"] = run_side(a.new, entry.tool, path, args, a.timeout)
    (rc_o, out_o, err_o, t_o), (rc_n, out_n, err_n, t_n) = sides["old"], sides["new"]
    r = {"job": job, "entry": entry, "fmt": fmt, "details": [], "lines": []}
    r["secs"] = (t_o, t_n)
    if "error" in (rc_o, rc_n):
        r["cls"] = "error"
        r["details"] = [
            "why=" + (err_o if rc_o == "error" else err_n).replace(" ", "_")
        ]
        return r
    # an end that is a failure even when both sides agree on it
    ended = [(s, rc) for s, rc in (("old", rc_o), ("new", rc_n)) if type(rc) is int]
    undoc = [f"{s}:{rc}" for s, rc in ended if exit_status.undocumented(entry.tool, rc)]
    sigs = [f"{s}:{signal_name(rc)}" for s, rc in ended if rc < 0]
    r["undocumented"], r["signal"] = bool(undoc), bool(sigs)
    odd = ["undocumented-status=" + ",".join(undoc)] if undoc else []
    odd += ["signal=" + ",".join(sigs)] if sigs else []
    if rc_o is None or rc_n is None:
        r["cls"] = "timeout"
        r["details"] = ["side=old (new not run)" if rc_o is None else "side=new"]
        r["details"] += odd
        return r
    if PICK_ONE in out_o + err_o and PICK_ONE in out_n + err_n:
        # both sides refuse alike: nothing was compared (one side alone: a
        # DIFF below)
        r["cls"] = "error"
        r["details"] = ["why=several-programs"]
        return r
    no, eo = normalize(out_o, err_o, smt2, a.old, a.roots["old"])
    nn, en = normalize(out_n, err_n, smt2, a.new, a.roots["new"])
    # --smt2: stdout is the query; the stat lines are on stderr (text), or
    # records among the stdout lines (jsonl)
    stat_err = smt2 and fmt != "jsonl"
    ko, bo = keys(err_o if stat_err else out_o, fmt)
    kn, bn = keys(err_n if stat_err else out_n, fmt)
    kd, bd = key_diff(ko, kn), key_diff(bo, bn)
    r["keys_diff"], r["brunch_diff"] = bool(kd), bool(bd)
    r["rc"] = rc_o
    same = no == nn and eo == en and rc_o == rc_n and not kd and not bd
    if same and not odd:
        r["cls"] = "identical"
        if rc_o:
            r["details"] = [f"rc={rc_o}"]
        return r
    r["cls"] = "DIFF" if not same else "SIGNAL" if sigs else "UNDOCUMENTED"
    d = r["details"]
    if no != nn:
        d.append("stdout")
    if eo != en:
        d.append("stderr")
    if rc_o != rc_n:
        d.append(f"rc={rc_o}/{rc_n}")
    if kd:
        d.append("keys=" + ",".join(kd))
    if bd:
        d.append("brunch=" + ",".join(bd))
    d += odd
    if no != nn:
        r["lines"] += ["stdout " + x for x in first_diff(no, nn)]
    if eo != en:
        r["lines"] += ["stderr " + x for x in first_diff(eo, en)]
    if a.keep:
        base = os.path.join(a.keep, f"{job}.{entry.name}.{fmt}".replace("/", "__"))
        os.makedirs(a.keep, exist_ok=True)
        for tag, text in (
            ("old.out", out_o),
            ("old.err", err_o),
            ("new.out", out_n),
            ("new.err", err_n),
        ):
            with open(f"{base}.{tag}", "w") as fh:
                fh.write(text)
    return r


# ---------------------------------------------------------------- self-test
def self_test():
    ok = True

    def check(what, got, want):
        nonlocal ok
        if got != want:
            ok = False
            print(f"self-test: FAIL {what}: got {got!r} want {want!r}")

    # text masks: the jsonl-check ones, -mb keys, the version, the bin dir
    t1 = (
        "tool.version: sea-mlir 0.1.0 (abc)\nvc-time: 0.061\n"
        "log: vc.phase end phase=lower time=0.002 rss-mb=45 vm-mb=88 peak-rss-mb=45\n"
        "BRUNCH_STAT vc-time 0.061\nfuzz.trials: 50 time=0.003 execs/s=19129\n"
        "solver.peak-mb: 120\ntimeout: 300\n/x/old/sea-vc: error\n"
    )
    t2 = t1.replace("abc", "def").replace("0.061", "1.500").replace("45", "46")
    t2 = t2.replace("19129", "7").replace("120", "99").replace("/x/old/", "/y/new/")
    check("text mask", mask_text(t1, "/x/old"), mask_text(t2, "/y/new"))
    check("timeout kept", "timeout: 300" in mask_text(t1), True)
    check("count kept", mask_text("vc.reads: 12"), "vc.reads: 12")
    f1 = " #0 0x00005aa9d1551a1b llvm::sys::PrintStackTrace() (sea-vc+0x8f5a1b)"
    f2 = f1.replace("5aa9d1551a1b", "5937c34c6a1b")
    check("crash frame", mask_text(f1), mask_text(f2))
    # the module offset differs between two builds: masked, the module kept
    check("frame offset", mask_text(f1), mask_text(f1.replace("8f5a1b", "8f5a1c")))
    f3 = " #4 0x0000584f2c6a1b1b main (<bin>/sea-vc+0x9c1b1b)\n"
    check(
        "frame bin offset",
        mask_text(f3),
        mask_text(
            f3.replace("9c1b1b", "7d0002").replace("584f2c6a1b1b", "5937c34c6a1b")
        ),
    )
    check(
        "frame module kept",
        mask_text(f1) != mask_text(f1.replace("(sea-vc+", "(libc.so.6+")),
        True,
    )
    m1 = "3  sea-vc  0x0000000104a3c1b0 llvm::sys::RunSignalHandlers() + 56\n"
    check("mac frame", mask_text(m1), mask_text(m1.replace("104a3c1b0", "1042f01b0")))
    check(
        "mac frame symbol kept",
        mask_text(m1) != mask_text(m1.replace("RunSignal", "PrintStack")),
        True,
    )
    check("offset elsewhere kept", mask_text("x+0x10\n"), "x+0x10\n")
    # a frame's source path: the compile dir of another checkout (ccache)
    b1 = (
        " #5 0x000055d1 sea::Interp::step() /w/sea-a/build/../lib/Interp/X.cpp:187:48\n"
    )
    b2 = b1.replace("/w/sea-a/", "/w/sea-other/").replace("55d1", "77e2")
    check("frame path", mask_text(b1), mask_text(b2))
    check("frame path form", "<src>/lib/Interp/X.cpp:187:48" in mask_text(b1), True)
    check(
        "frame line kept",
        mask_text(b1) != mask_text(b1.replace(":187:", ":188:")),
        True,
    )
    check(
        "frame file kept",
        mask_text(b1) != mask_text(b1.replace("X.cpp", "Y.cpp")),
        True,
    )
    b3 = b1.replace("/build/../lib/", "/build/../../llvm-project/mlir/lib/")
    check("frame path up", "<src>/../llvm-project/mlir/" in mask_text(b3), True)
    # a side's own trees (a build with absolute source paths)
    a1 = " #2 0x1 f() /w/sea-a/lib/X.cpp:3:1\n"
    ra, rb = (
        [("/w/sea-a/build", "<build>"), ("/w/sea-a", "<src>")],
        [
            ("/w/sea-b/b2", "<build>"),
            ("/w/sea-b", "<src>"),
        ],
    )
    check(
        "frame own root",
        mask_text(a1, None, ra),
        mask_text(a1.replace("sea-a", "sea-b"), None, rb),
    )
    check(
        "frame own root = compile dir",
        mask_text(a1, None, ra),
        mask_text(
            b1.replace(
                " #5 0x000055d1 sea::Interp::step() /w/sea-a/build/../lib/Interp/X.cpp:187:48",
                " #2 0x1 f() /w/sea-a/build/../lib/X.cpp:3:1",
            )
        ),
    )
    nf = "error: /w/sea-a/build/../in.mlir:3:1\n"
    check("path outside frames kept", mask_text(nf, None, ra), nf)
    # the programs of a module as sea-opt prints it: top-level ones only
    printed = (
        "module {\n  sea.program @a {\n    sea.halt\n  }\n"
        "  sea.program @b.c1 attributes {x} {\n  }\n"
        "  builtin.module {\n    sea.program @inner {\n    }\n  }\n}\n"
    )
    check("program names", PROGRAM_LINE.findall(printed), ["a", "b.c1"])
    # jsonl: string fields, time-named decimals, stat values by key
    j1 = (
        '{"kind":"stat","key":"tool.version","value":"sea-mlir 0.1.0 (a)",'
        '"text":"tool.version: sea-mlir 0.1.0 (a)"}\n'
        '{"kind":"stat","key":"vc-time","value":0.061,"text":"vc-time: 0.061"}\n'
        '{"kind":"result","value":"unsat","vc_time":0.5,"timeout":300,"text":"result: unsat"}\n'
        '{"kind":"stat","key":"x-mb","value":12,"text":"x-mb: 12"}\n'
    )
    j2 = j1.replace("(a)", "(b)").replace("0.061", "0.071").replace("0.5", "0.7")
    j2 = j2.replace("12", "13")
    check(
        "jsonl mask",
        normalize(j1, "", False, None),
        normalize(j2, "", False, None),
    )
    j3 = j1.replace('"timeout":300', '"timeout":301')
    check(
        "jsonl timeout kept",
        normalize(j1, "", False, None) != normalize(j3, "", False, None),
        True,
    )
    # the job records of --check-inb / --split-asserts: times as strings
    p1 = (
        '{"kind":"check-inb.part","part":0,"result":"unsat","status":0,"time":"0.012",'
        '"solve_time":"0.001","text":"check-inb.part: 0 result=unsat status=0 '
        'time=0.012 solve-time=0.001"}\n'
        '{"kind":"split-asserts.parts","total":2,"unsat":2,"median_time":"0.012",'
        '"max_time":"0.012","solve_time":"0.001","time":"0.012",'
        '"text":"split-asserts.parts: total=2 unsat=2 median-time=0.012"}\n'
    )

    def part(a, b):
        assert a in p1
        return normalize(p1, "", False, None) == normalize(
            p1.replace(a, b), "", False, None
        )

    check("string time", part("0.012", "1.345"), True)
    check("string solve_time", part("0.001", "0.020"), True)
    # field by field: the text is left as it is, so only the field differs
    check("string verdict kept", part('"result":"unsat"', '"result":"sat"'), False)
    check("string status kept", part('"status":0', '"status":3'), False)
    check("string count kept", part('"unsat":2', '"unsat":1'), False)
    check("string time digits", part('"time":"0.012"', '"time":"0.01"'), False)
    check("string time not a number", part('"time":"0.012"', '"time":"-"'), False)
    check("string time vs number", part('"time":"0.012"', '"time":0.012'), False)
    other = {"at": "0.5", "timeout": "2.5"}
    check("decimal string of another name kept", mask_json(other), other)
    # jsonl log events on stderr
    e1 = '{"log":"vc.phase","time":0.002,"rss-mb":14,"ops":8,"text":"log: time=0.002"}'
    e2 = e1.replace("0.002", "0.004").replace("14", "15")
    check(
        "jsonl stderr", normalize("", e1, False, None), normalize("", e2, False, None)
    )
    e3 = e1.replace('"ops":8', '"ops":9')
    check(
        "jsonl count kept",
        normalize("", e1, False, None) != normalize("", e3, False, None),
        True,
    )

    # the masks keep the shape: a time that changes its form is a difference
    def same(a, b):
        return normalize(a, "", False, None) == normalize(b, "", False, None)

    def diff(what, a, b):
        check(what, same(a, b), False)

    check("shape same", mask_text("vc-time: 0.061"), mask_text("vc-time: 1.500"))
    diff("fraction digits", "vc-time: 0.061\n", "vc-time: 0.061000\n")
    diff("time= int vs decimal", "x time=0.002\n", "x time=2\n")
    diff("sign", "vc-time: -0.1\n", "vc-time: 0.1\n")
    check("sign shape", mask_text("vc-time: -0.1"), "vc-time: -T.1")
    diff("json fraction digits", '{"vc_time":0.061}\n', '{"vc_time":0.061000}\n')
    diff("json time int vs decimal", '{"time":2}\n', '{"time":0.002}\n')
    diff("json number vs string", '{"value":3}\n', '{"value":"3"}\n')
    diff("json mb string", '{"x-mb":"12"}\n', '{"x-mb":12}\n')
    diff("json duplicate key", '{"k":1,"k":2}\n', '{"k":2,"k":1}\n')
    diff("json duplicate key vs one", '{"k":1,"k":2}\n', '{"k":2}\n')
    check(
        "json spacing masked",
        same('{"a": 1, "b":[1, 2]}\n', '{"a":1,"b":[1,2]}\n'),
        True,
    )
    # smt2: the query unmasked; jsonl stat records among its lines masked
    s = "; time 0.5\n(check-sat)\n"
    check("smt2 raw", normalize(s, "", True, None)[0], s)
    r1 = '{"kind":"stat","key":"vc-time","value":0.061,"text":"vc-time: 0.061"}\n'
    r2 = r1.replace("0.061", "0.172")
    check(
        "smt2 jsonl stat masked",
        normalize(s + r1, "", True, None),
        normalize(s + r2, "", True, None),
    )
    check(
        "smt2 jsonl query kept",
        normalize(s + r1, "", True, None)
        != normalize(s.replace("0.5", "0.6") + r1, "", True, None),
        True,
    )
    check(
        "smt2 jsonl shape kept",
        normalize(r1, "", True, None)
        != normalize(r1.replace("0.061", "0.06"), "", True, None),
        True,
    )
    # the repository root: the build's CMAKE_HOME_DIRECTORY, not the script's
    import tempfile

    with tempfile.TemporaryDirectory() as tmp:
        src = os.path.join(tmp, "src")
        os.makedirs(os.path.join(src, "test", "VC"))
        os.makedirs(os.path.join(src, "test", "Interp"))
        bindir = os.path.join(tmp, "build", "bin")
        os.makedirs(bindir)
        with open(os.path.join(tmp, "build", "CMakeCache.txt"), "w") as fh:
            fh.write(f"CMAKE_HOME_DIRECTORY:INTERNAL={src}\n")
        check("root of a build", repo_root((bindir, None)), src)
        check("root of the second build", repo_root((None, bindir)), src)
        check("root of no build: a tree", _is_root(repo_root((None, None))), True)
    # keys, text and jsonl alike
    txt = "program: @main\nvc.reads: 3\nBRUNCH_STAT vc.reads 3\nobject: a\nobject: b\n"
    k, b = keys(txt, "text")
    check(
        "text keys",
        (dict(k), dict(b)),
        ({"program": 1, "vc.reads": 1, "object": 2}, {"vc.reads": 1}),
    )
    js = "".join(
        json.dumps({"kind": "stat", "text": x}) + "\n" for x in txt.splitlines()
    )
    check("jsonl keys", keys(js, "jsonl"), (k, b))
    k2, _ = keys(txt + "extra.key: 1\n", "text")
    check("key diff", key_diff(k, k2), ["+extra.key"])
    check("key count diff", key_diff(k2, k), ["-extra.key"])
    # the matrix
    m = parse_matrix(DEFAULT_MATRIX)
    check("matrix tools", {e.tool for e in m}, set(TOOLS))
    check(
        "smt2 text only",
        [e.formats(["text", "jsonl"]) for e in m if e.name == "smt2"],
        [["text"]],
    )
    for bad in ("x sea-vc", "x sea-xx: --a", "x sea-vc odd: --a"):
        try:
            parse_entry(bad)
            check(f"reject {bad!r}", "accepted", "ValueError")
        except ValueError:
            pass
    print("self-test: pass" if ok else "self-test: fail")
    return 0 if ok else 1


# --------------------------------------------------------------------- main
def main():
    if "--agent" in sys.argv:
        print(AGENT, end="")
        return 0
    ap = argparse.ArgumentParser(
        description=__doc__.split("\n\n", 1)[0],
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    ap.add_argument("--old", help="bin directory of the OLD build")
    ap.add_argument("--new", help="bin directory of the NEW build")
    ap.add_argument("inputs", nargs="*")
    ap.add_argument("--matrix", help="matrix file (default: the built-in matrix)")
    ap.add_argument(
        "--entry",
        action="append",
        default=[],
        help="a matrix entry `NAME TOOL [FLAGS]: ARGS` (repeatable; replaces the matrix)",
    )
    ap.add_argument("--select", help="comma-separated entry names to run")
    ap.add_argument(
        "--quick",
        action="store_true",
        help="skip the heavy entries for the inputs of $SEA_BENCH_SUITES",
    )
    ap.add_argument(
        "--include-nonterminating",
        action="store_true",
        help="also run the jobs of NONTERMINATING (up to 96 GB each, never end)",
    )
    ap.add_argument("--formats", default="text,jsonl")
    ap.add_argument("--vc-common", default=VC_COMMON)
    ap.add_argument("--run-common", default="")
    ap.add_argument("--par", type=int, default=2, help="jobs at once (default: 2)")
    ap.add_argument(
        "--timeout",
        type=int,
        default=None,
        help="seconds per run of one side (default: 300; 30 with --quick)",
    )
    ap.add_argument("--jobs", help="regex: only the inputs whose job name matches")
    ap.add_argument(
        "--exclude",
        default=r"^VC/limits/",
        help="regex: skip the inputs whose job name matches (default: %(default)s,"
        " the --timeout tests, which run for minutes without one)",
    )
    ap.add_argument("--sample", type=int, default=0, help="every N-th input only")
    ap.add_argument(
        "--keep", help="write both sides' output of non-identical jobs here"
    )
    ap.add_argument("--quiet", action="store_true", help="no lines for identical jobs")
    ap.add_argument("--print-matrix", action="store_true")
    ap.add_argument("--self-test", action="store_true")
    a = ap.parse_args()
    if a.self_test:
        return self_test()
    try:
        if a.entry:
            matrix = parse_matrix("\n".join(a.entry))
        elif a.matrix:
            matrix = parse_matrix(open(a.matrix).read())
        else:
            matrix = parse_matrix(DEFAULT_MATRIX)
    except (ValueError, OSError) as e:
        print(f"error: {e}", file=sys.stderr)
        return 2
    if a.select:
        want = a.select.split(",")
        missing = [n for n in want if n not in {e.name for e in matrix}]
        if missing:
            print(f"error: --select: no entries {missing}", file=sys.stderr)
            return 2
        matrix = [e for e in matrix if e.name in want]
    if a.print_matrix:
        for e in matrix:
            print(f"matrix: {e}")
        return 0
    if not a.old or not a.new:
        print("error: --old and --new are required", file=sys.stderr)
        return 2
    a.old, a.new = os.path.abspath(a.old), os.path.abspath(a.new)
    a.common = {"sea-vc": a.vc_common.split(), "sea-run": a.run_common.split()}
    formats = [f for f in a.formats.split(",") if f]
    if not formats or any(f not in ("text", "jsonl") for f in formats):
        print(f"error: --formats {a.formats}: text and/or jsonl", file=sys.stderr)
        return 2
    inputs = a.inputs or default_inputs(repo_root((a.new, a.old)))
    if not inputs:
        print(
            "error: no inputs and no $SEA_BENCH_SUITES/vcc (just bench-connect)",
            file=sys.stderr,
        )
        return 2
    try:
        jobs = collect(inputs)
    except ValueError as e:
        print(f"error: {e}", file=sys.stderr)
        return 2
    if a.jobs:
        jobs = [j for j in jobs if re.search(a.jobs, j[0])]
    if a.exclude:
        jobs = [j for j in jobs if not re.search(a.exclude, j[0])]
    if a.sample > 1:
        jobs = jobs[:: a.sample]
    if not jobs:
        print("error: no inputs selected", file=sys.stderr)
        return 2
    sides = (("old", a.old), ("new", a.new))
    errors = check_flags(matrix, sides, a.common)
    if errors:
        for e in errors:
            print(f"error: {e}", file=sys.stderr)
        return 2
    if a.timeout is None:
        a.timeout = QUICK_TIMEOUT if a.quick else 300
    a.roots = {side: frame_roots(bindir) for side, bindir in sides}
    # the programs of each input: one job per program when it has several
    candidates = [j for j in jobs if maybe_several(j[1])]
    if candidates:
        missing = [
            os.path.join(b, "sea-opt")
            for _, b in sides
            if not os.access(os.path.join(b, "sea-opt"), os.X_OK)
        ]
        if missing:
            for m in missing:
                print(
                    f"error: no executable {m} (it lists the programs of "
                    f"{len(candidates)} inputs with several)",
                    file=sys.stderr,
                )
            return 2
    with cf.ThreadPoolExecutor(a.par) as ex:
        listed = dict(
            zip(
                [j[0] for j in candidates],
                ex.map(lambda j: programs_of(j[1], sides, a.timeout), candidates),
            )
        )
    tot = collections.Counter()
    multi = {}
    for job, (names, why) in listed.items():
        if why:
            print(f"programs: {job} error why={why.replace(' ', '_')}")
            tot["error"] += 1
        elif names:
            multi[job] = names
    jobs = [j for j in jobs if not listed.get(j[0], (None, None))[1]]
    pins = {
        e.name: any(
            x == "--program" or x.startswith("--program=")
            for x in e.args + a.common[e.tool]
        )
        for e in matrix
    }
    if multi:
        errors = check_flags(
            [
                Entry(
                    e.name, e.tool, e.flags, [PROGRAM_OPTION.get(e.tool, "--program")]
                )
                for e in matrix
                if not pins[e.name]
            ],
            sides,
            {t: [] for t in TOOLS},
        )
        if errors:
            for e in errors:
                print(f"error: {e} (one job per program)", file=sys.stderr)
            return 2
    print(
        f"output-diff: old={a.old} new={a.new} inputs={len(jobs)} "
        f"entries={len(matrix)} formats={','.join(formats)} par={a.par}",
        flush=True,
    )
    print(
        f"programs: inputs={len(jobs)} multi={len(multi)} "
        f"programs={sum(len(multi.get(j[0], [None])) for j in jobs)}",
        flush=True,
    )
    tasks, skipped = [], collections.Counter()
    excluded = collections.defaultdict(list)
    nonterm = collections.defaultdict(list)
    for e in matrix:
        for j in jobs:
            # --quick: a heavy entry is dropped for the bench corpus only
            if a.quick and e.heavy and is_bench(j[1]):
                skipped[e.name] += len(e.formats(formats))
                continue
            if a.quick and j[0] in QUICK_SLOW and e.name not in QUICK_LIGHT:
                skipped[e.name] += len(e.formats(formats))
                excluded[j[0]].append(e.name)
                continue
            if not a.include_nonterminating and (e.name, j[0]) in NONTERMINATING:
                nonterm[j[0]].append(e.name)
                continue
            if j[0] not in multi or pins[e.name]:
                # one program, or the entry names its program itself
                runs = [(j[0], j[1], None)]
            elif e.tool not in PROGRAM_OPTION:
                print(f"programs: {j[0]} {e.name} error why=no-program-option")
                tot["error"] += 1
                continue
            else:
                runs = [(f"{j[0]}@{n}", j[1], n) for n in multi[j[0]]]
            tasks += [(r, e, f) for r in runs for f in e.formats(formats)]
    # the runs are not in this process group: Ctrl-C has to be passed on
    run_group.forward_signals()
    t0 = time.monotonic()
    per = {e.name: collections.Counter() for e in matrix}
    with cf.ThreadPoolExecutor(a.par) as ex:
        for r in ex.map(lambda t: one(t, a), tasks):
            e = r["entry"]
            c = per[e.name]
            c["jobs"] += 1
            c["secs"] += sum(r["secs"])
            c[r["cls"]] += 1
            tot["jobs"] += 1
            tot[r["cls"]] += 1
            c["rc-nonzero"] += r["cls"] == "identical" and bool(r.get("rc"))
            tot["keys-diff"] += bool(r.get("keys_diff"))
            tot["brunch-diff"] += bool(r.get("brunch_diff"))
            for k in ("undocumented", "signal"):
                c[k] += bool(r.get(k))
                tot[k] += bool(r.get(k))
            if r["cls"] == "identical" and a.quiet:
                continue
            print(" ".join([r["job"], e.name, r["fmt"], r["cls"]] + r["details"]))
            for x in r["lines"]:
                print("  " + x)
            sys.stdout.flush()
    allfailed = []
    for e in matrix:
        c = per[e.name]
        if c["jobs"] and c["rc-nonzero"] == c["jobs"]:
            allfailed.append(e.name)
        extra = "".join(
            f" {k}={c[k]}"
            for k in ("timeout", "error", "undocumented", "signal")
            if c[k]
        )
        print(
            f"entry: {e.name} tool={e.tool} jobs={c['jobs']} identical={c['identical']} "
            f"diff={c['DIFF']} rc-nonzero={c['rc-nonzero']}{extra} "
            f"secs={c['secs']:.0f}"
        )
        if e.name in allfailed:
            print(f"entry: {e.name} all-failed")
    print(
        f"total: jobs={tot['jobs']} identical={tot['identical']} diff={tot['DIFF']} "
        f"keys-diff={tot['keys-diff']} brunch-diff={tot['brunch-diff']} "
        f"timeout={tot['timeout']} error={tot['error']} "
        f"undocumented={tot['undocumented']} signal={tot['signal']}"
    )
    if a.quick:
        for j, names in excluded.items():
            print(f"quick-excluded: {j} entries={','.join(names)}")
        print("skipped: " + (",".join(f"{k}={v}" for k, v in skipped.items()) or "-"))
    for j, names in nonterm.items():
        print(f"nonterminating-skipped: {j} entries={','.join(names)}")
    print(f"skipped-nonterminating: {sum(len(v) for v in nonterm.values())}")
    print(f"wall: {time.monotonic() - t0:.0f}")
    if tot["DIFF"] or tot["undocumented"] or tot["signal"]:
        status, rc = "fail", 1
    elif tot["timeout"] or tot["error"] or allfailed:
        status, rc = "incomplete", 2
    else:
        status, rc = "pass", 0
    print(f"status: {status}")
    return rc


if __name__ == "__main__":
    sys.exit(main())
