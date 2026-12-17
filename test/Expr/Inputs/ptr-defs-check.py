# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""The meaning of the pointer operators under the layer ptr-erasure
(utils/arena-check.py PTR_DEFS) against the solver boundary's erasures, on
term files that sea-ptr-erase-test writes with the rewrite log's writer:
flat (SeaMRewriter::expandPtrIndex, the boundary of a sea-vc --rewrite-log
run) and arith (PtrIndexExpander's own arithmetic, the boundary without a
rewriter; include/sea/Expr/ExprOpPtr.hh).

  gen <dir>          writes <dir>/cases (the grid, one term per line) and
                     <dir>/reject.cases (overlap sizes below 1; the driver
                     must refuse each, Expr's type checker does)
                     <dir>/rj.<i>.in.terms (the same, as term files)
  check <checker> <terms> <cases> --z3 <z3> [--rlimit N]
                     for each case i, roots R_i (the term as written), F_i
                     and E_i (its flat and arith erasures): the integer
                     arguments as written read back as the case's integers
                     (ptr_int), and z3 proves erase(R_i) = F_i and
                     erase(R_i) = E_i with PTR_DEFS
  reject <checker> <terms>...
                     each file is refused while loading: d.sort

Prints `key: value` lines; exit status 1 on a disagreement."""

import importlib.util
import os
import random
import re
import subprocess
import sys

OPS_INDEX = ("ptr-index", "ptr-index-nusw", "ptr-index-nuw")
MARKERS = ("addr", "ptr-to-int", "ptr-from-int", "ptr-to-bits", "ptr-from-bits")
POINTER_OPS = OPS_INDEX + ("offset", "ptr-diff", "ptr-eq", "overlap") + MARKERS
WIDTHS = (1, 8, 16, 32, 64)


def ints_of(w):
    """Integer arguments for width w: small, around the printer's switch
    to hex (65535), around 2^w, negative, above 2^64."""
    m = 1 << w
    return sorted(
        {0, 1, -1, 2, 3, -3, 8, 65534, 65535, -65534, -65535, m - 1, m, m + 1}
        | {-m, -m - 1, m >> 1, 3 * m + 5, (1 << 64) + 7, -(1 << 70) + 3}
    )


def ptr_leaf(w, name, rnd):
    """A pointer argument: a constant, or a pointer made from a numeral."""
    if rnd.random() < 0.2:
        return "(ptr-from-int n:%d:%d)" % (w, rnd.randrange(1 << w))
    return "p:%d:%s" % (w, name)


def idx_leaf(w, name, rnd):
    if rnd.random() < 0.15:
        return "n:%d:%d" % (w, rnd.randrange(1 << w))
    return "x:%d:%s" % (w, name)


def index_args(w, k, rnd, vals, base=True):
    out = [ptr_leaf(w, "b", rnd)] if base else []
    for j in range(k):
        out += [idx_leaf(w, "i%d" % j, rnd), str(rnd.choice(vals))]
    return out + [str(rnd.choice(vals)), str(rnd.choice(vals))]


def gen(d):
    rnd = random.Random(20261217)
    cases = []
    for w in WIDTHS:
        vals = ints_of(w)
        for op in OPS_INDEX:
            for k in range(4):
                for _ in range(4):
                    cases.append(
                        "(%s %s)" % (op, " ".join(index_args(w, k, rnd, vals)))
                    )
            # stride 1 (the index itself), c + K = 0 (no numeral addend)
            cases.append("(%s p:%d:b x:%d:i 1 5 -5)" % (op, w, w))
            cases.append("(%s p:%d:b 7 -7)" % (op, w))
            cases.append(
                "(%s p:%d:b x:%d:i %d 0 %d)" % (op, w, w, (1 << w) + 1, -(1 << w))
            )
        for k in range(1, 4):
            for _ in range(4):
                a = index_args(w, k, rnd, vals, base=False)
                cases.append("(offset %s)" % " ".join(a))
        cases.append("(offset x:%d:i 1 3 -3)" % w)
        m = 1 << w
        sizes = sorted({1, 2, 3, m - 1, m, m + 1, 3 * m})
        for n in sizes:
            for k in sizes:
                cases.append("(overlap p:%d:p %d p:%d:q %d)" % (w, n, w, k))
        cases.append("(overlap p:%d:p 2 p:%d:p 2)" % (w, w))
        cases.append("(ptr-diff p:%d:p p:%d:q)" % (w, w))
        cases.append("(ptr-eq p:%d:p p:%d:q)" % (w, w))
        for op in ("addr", "ptr-to-int", "ptr-to-bits"):
            cases.append("(%s p:%d:p)" % (op, w))
        for op in ("ptr-from-int", "ptr-from-bits"):
            cases.append("(%s x:%d:v)" % (op, w))
            cases.append("(%s n:%d:%d)" % (op, w, m - 1))
        # nested: the operators over each other's results
        a = index_args(w, 2, rnd, vals)
        b = index_args(w, 1, rnd, vals)
        cases.append("(ptr-index (ptr-index-nusw %s) x:%d:j -2 1 0)" % (" ".join(a), w))
        cases.append(
            "(ptr-diff (ptr-index %s) (ptr-index-nuw %s))" % (" ".join(a), " ".join(b))
        )
        cases.append(
            "(ptr-eq (ptr-index %s) (ptr-from-int (ptr-to-int (ptr-index %s))))"
            % (" ".join(a), " ".join(b))
        )
        cases.append(
            "(overlap (ptr-index %s) 4 (ptr-from-bits (ptr-to-bits p:%d:q)) 2)"
            % (" ".join(a), w)
        )
        cases.append("(ptr-from-int (offset x:%d:i 4 x:%d:j -8 3 1))" % (w, w))
        cases.append(
            "(addr (ptr-index (ptr-from-int (ptr-diff p:%d:p p:%d:q)) %s))"
            % (w, w, " ".join(b[1:]))
        )
    with open(os.path.join(d, "cases"), "w") as f:
        f.write("\n".join(cases) + "\n")
    # outside the domain of PTR_DEFS and refused by Expr's type checker, so
    # the driver cannot build them: the term files are written here
    sizes = ((0, 1), (1, 0), (0, 0), (-1, 2), (2, -5))
    rej = ["(overlap p:8:p %d p:8:q %d)" % nm for nm in sizes]
    with open(os.path.join(d, "reject.cases"), "w") as f:
        f.write("\n".join(rej) + "\n")
    for i, (n, m) in enumerate(sizes):
        with open(os.path.join(d, "rj.%d.in.terms" % i), "w") as f:
            f.write(
                'sea-terms 2 bv ptr-erasure\n0 atom bv8 "p"\n'
                '1 atom other "%d"\n2 atom bv8 "q"\n3 atom other "%d"\n'
                '4 app bool "overlap" 0 1 2 3\nassert 4\n' % (n, m)
            )
    print("generated: %d cases, %d reject cases" % (len(cases), len(rej)))


def load_checker(path):
    sys.path.insert(0, os.path.dirname(os.path.abspath(path)))
    spec = importlib.util.spec_from_file_location("arena_check", path)
    ac = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(ac)
    return ac


def load(ac, path):
    ext = set()
    with open(path, "rb") as f:
        steps, roots = ac.read_terms(f.read(), path, ext)
    chk = ac.Checker()
    chk.ext = ext
    ac.load_terms(chk, steps)
    return chk, roots


def spec_ints(line):
    """The integer arguments of the case's pointer operators, in the order
    of a left-to-right walk (a leaf with ':' is a constant or numeral)."""
    toks = line.replace("(", " ").replace(")", " ").split()
    return [int(t) for t in toks if re.fullmatch(r"-?[0-9]+", t)]


def file_ints(ac, chk, n):
    out = []

    def walk(m):
        op = chk.op[m]
        name = op[len("opaque:") :] if op.startswith("opaque:") else None
        for a in chk.dargs[m]:
            if name in ac.PTR_DEFS and chk.sort[a] == "other":
                out.append(ac.int_of_name(chk.param[a]))
            else:
                walk(a)

    walk(n)
    return out


def check(argv):
    ac = load_checker(argv[0])
    terms, cases_path = argv[1], argv[2]
    z3 = argv[argv.index("--z3") + 1]
    rlimit = int(argv[argv.index("--rlimit") + 1]) if "--rlimit" in argv else 5000000
    with open(cases_path) as f:
        cases = [ln.split("#")[0].strip() for ln in f]
    cases = [c for c in cases if c]
    chk, roots = load(ac, terms)
    if len(roots) != 3 * len(cases):
        print("error: %d roots for %d cases" % (len(roots), len(cases)))
        return 1
    oracle = ac.Oracle(z3, rlimit, 0, False)
    queries, bad, by_op = [], 0, {}
    for i, case in enumerate(cases):
        r, f, e = roots[3 * i], roots[3 * i + 1], roots[3 * i + 2]
        want, got = spec_ints(case), file_ints(ac, chk, r)
        if want != got:
            print(
                "error: case %d %s: integers written %r, read %r" % (i, case, want, got)
            )
            bad += 1
        try:
            er = ac.erase(chk, r, {})
        except ac.PtrUndefined as x:
            print("error: case %d %s: PTR_DEFS: %s" % (i, case, x))
            bad += 1
            continue
        for kind, b in (("flat", f), ("arith", e)):
            text, foreign = oracle.query(chk, er, b, None)
            if foreign:
                print("error: case %d %s: a foreign symbol after %s" % (i, case, kind))
                bad += 1
            queries.append((i, case, kind, text))
    # one z3 process, the queries separated by (reset)
    script = "".join(q[3] + "(reset)\n" for q in queries)
    res = subprocess.run(
        [z3, "-in", "-smt2"], input=script, capture_output=True, text=True
    )
    answers = [w for w in res.stdout.split() if w in ("sat", "unsat", "unknown")]
    if len(answers) != len(queries):
        print(
            "error: z3 answered %d of %d queries: %s"
            % (len(answers), len(queries), res.stdout[-400:])
        )
        return 1
    for (i, case, kind, _), a in zip(queries, answers):
        op = case.split()[0].lstrip("(")
        c = by_op.setdefault(op, {"flat": [0, 0], "arith": [0, 0]})[kind]
        c[0] += 1
        if a == "unsat":
            c[1] += 1
        else:
            print(
                "error: case %d %s: z3 says %s on erase(R) != %s" % (i, case, a, kind)
            )
            bad += 1
    for op in POINTER_OPS:
        c = by_op.get(op, {"flat": [0, 0], "arith": [0, 0]})
        words = []
        for kind in ("flat", "arith"):
            n, ok = c[kind]
            if n == 0 or ok != n:
                bad += 1
            words.append("%s=%s" % (kind, "agree" if n and ok == n else "FAIL"))
        print("op: %s cases=%d %s" % (op, c["flat"][0], " ".join(words)))
    print("cases: %d" % len(cases))
    print("disagree: %d" % bad)
    return 1 if bad else 0


def reject(argv):
    ac = load_checker(argv[0])
    bad = 0
    for path in argv[1:]:
        try:
            load(ac, path)
        except ac.Reject as x:
            if x.kind == "d.sort":
                continue
            print("error: %s: refused as %s, not d.sort" % (path, x.kind))
        else:
            print("error: %s: accepted" % path)
        bad += 1
    print("refused: %d of %d" % (len(argv) - 1 - bad, len(argv) - 1))
    return 1 if bad else 0


if __name__ == "__main__":
    if sys.argv[1] == "gen":
        gen(sys.argv[2])
        sys.exit(0)
    sys.exit({"check": check, "reject": reject}[sys.argv[1]](sys.argv[2:]))
