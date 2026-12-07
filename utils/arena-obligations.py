#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""Proof obligations of the arena's rule programs (docs/design/Arena.md,
"The matching machine"). --agent prints the guide."""

import argparse
import itertools
import json
import os
import re
import subprocess
import sys
import tempfile

AGENT = """arena-obligations.py agent guide (plain, terse)

WHAT: turns each rule program of an arena rule file (a rewrite rule or a
lemma; builtins have none) into proof obligations and discharges them with
z3: for every instance of the program's pattern at fixed widths, the
pattern's structure, its guards, the facts it cites and the premises it
assumes imply its conclusion (lhs = rhs for a rewrite, the atom for a
lemma). Search-only instructions are not hypotheses: soundness never rests
on them. A rule's status: smt-bounded (every instance unsat at every
width and arity up to the bound), smt-sampled (every instance unsat, but
the arity bound is not justified or the cap dropped some), failed (a
counterexample), unknown (z3 gave up within the rlimit),
vacuous (no instance at any width, or none whose hypotheses are
satisfiable: each instance is also checked without the goal),
unsupported (an instruction the generator does not model). smt-bounded
is bounded, not a proof for every width: that is a Lean obligation (P6a).

WHY: the checker replays a step as an instance of its rule; the rule's own
soundness is this obligation, proved once per program (hash).

INSTANCES: the pattern is enumerated: free sorts (an ite's, an equation's
sides: Bool or bv(W)), n-ary arities 1..A, pick indices, extract bounds,
extension and concat widths, the lindiff modulus t (every 0..w). A is
derived per program, (P + 1)(2C + 2) + P for P picks and C the largest
constant (iconst, arg / arity immediates); it suffices when every list
index is an anchor (0, a pick, a length) plus a constant and every spliced
list goes back into its own associative operator (docs/design/Arena.md,
"Obligations"); otherwise the status is smt-sampled. Widths: W in
--widths (default 1-8,16,32,64); every sub-width and extract bound for
W <= 8; above, a sample (widths 1, 2, W/2, W-1, W; bounds 0, 1, middle,
last; three concat partitions per arity). At most --max-instances per rule
and width (the rest dropped: smt-sampled). Numerals
are symbolic (any value); a shift by a numeral's value forks over every
amount up to the bound an earlier guard states (amount < c or <= c, c
concrete), and is unsupported without one. Int registers are two's complement bit-vectors
of a width interval bounds show is never exceeded (SMT integers only when a
bound is unknown: a range fact's bounds).

TYPICAL:
  sea-arena-test rules-json out/rules.json dag
  arena-obligations.py out/rules.json --z3 $SEA_Z3            # report
  arena-obligations.py out/rules.json --emit-table lib/Expr/ArenaObligations.def
  arena-obligations.py out/rules.json --statuses   # the file's own, no z3
  arena-obligations.py out/rules.json --check-table lib/Expr/ArenaObligations.def
  arena-obligations.py out/rules.json --only ne.diff --widths 1-4 --dump DIR
  arena-obligations.py edited.json --ignore-hash   # a hand-edited rule file

OUTPUT (stdout, key: value):
  obligation: <id> <name> <status> instances=<n> [why=arity<=A ...]
  discharge: <smt-bounded>/<programs> (<percent>%) failed=<n> unknown=<n>
    vacuous=<n> unsupported=<n>
  table: current | <problem> ... (--check-table; exit 1 on a problem)
  status: <id> <name> <status recorded in the rule file> | stale (...)
    (--statuses; stale: the recorded hash is not the canonical one)
EXIT: 0 every rule smt-bounded (or --statuses / --report-only); 1 some rule
not discharged; 2 usage error. z3 runs with an rlimit (--rlimit), never a
time limit.
"""

V = None
# op -> (min arity, max arity, kind)
OPS = {
    "atom": (0, 0, "leaf"),
    "num": (0, 0, "num"),
    "true": (0, 0, "bool0"),
    "false": (0, 0, "bool0"),
    "not": (1, 1, "bool"),
    "and": (1, V, "bool"),
    "or": (1, V, "bool"),
    "xor": (1, V, "bool"),
    "=>": (2, 2, "bool"),
    "iff": (2, 2, "bool"),
    "ite": (3, 3, "ite"),
    "=": (2, 2, "eq"),
    "distinct": (2, 2, "eq"),
    "concat": (1, V, "concat"),
    "extract": (1, 1, "extract"),
    "zero_extend": (1, 1, "ext"),
    "sign_extend": (1, 1, "ext"),
}
for _o in ("bvnot", "bvneg"):
    OPS[_o] = (1, 1, "bv")
for _o in ("bvadd", "bvmul", "bvand", "bvor", "bvxor"):
    OPS[_o] = (1, V, "bv")
for _o in (
    "bvsub",
    "bvudiv",
    "bvsdiv",
    "bvurem",
    "bvsrem",
    "bvsmod",
    "bvshl",
    "bvlshr",
    "bvashr",
):
    OPS[_o] = (2, 2, "bv")
for _o in ("bvult", "bvule", "bvugt", "bvuge", "bvslt", "bvsle", "bvsgt", "bvsge"):
    OPS[_o] = (2, 2, "cmp")
SEARCH_OPS = ("nsame", "notop", "opin2", "keylt")
# operators whose argument list may be cut into segments and spliced back:
# associative, so a segment is one argument (its fold) on both sides
ASSOC = {"and", "or", "xor", "bvadd", "bvmul", "bvand", "bvor", "bvxor", "concat"}


def arity_bound(rule):
    """The arities an instance needs (1..A) and whether the small-model
    argument holds for the program (docs/design/Arena.md, "The matching
    machine", "Obligations"): every list index or length the program uses is an
    anchor (0, a pick, a length) plus a constant c, |c| <= C; every list
    spliced by mk is a segment of an argument list of an associative
    operator spliced into that operator. Then a segment of more than 2C + 1
    arguments decides every guard as one of 2C + 1 does, and (by
    associativity) one argument stands for a segment of any positive
    length; A = (P + 1)(2C + 2) + P for P picks realizes every path with
    every segment length. Returns (A, None) or (A, why it does not hold)."""
    C, P = 0, 0
    why = None
    kind = {}  # Int register -> "const" | "struct" | "other"
    nodeop = {}  # node register -> operator a test fixed
    listop = {}  # list register -> the operator of the node it came from
    for ins in rule["code"]:
        op, x = ins["i"], ins.get("x", [])
        if op in ("arg", "arity"):
            C = max(C, abs(ins.get("imm", 0)))
        if op == "iconst":
            C = max(C, abs(ins["imm"]))
            kind[x[0]] = "const"
        elif op == "op":
            nodeop[x[0]] = ins["op"]
        elif op in ("pick", "len"):
            P += op == "pick"
            kind[x[1]] = "struct"
        elif op == "args":
            listop[x[1]] = nodeop.get(x[0])
        elif op == "sub":
            listop[x[3]] = listop.get(x[0])
        elif op in ("iadd", "isub"):
            ka, kb = kind.get(x[1], "other"), kind.get(x[2], "other")
            ks = {ka, kb}
            if ks == {"const"}:
                kind[x[0]] = "const"
            elif ks == {"struct", "const"}:
                kind[x[0]] = "struct"
            elif "struct" in ks:
                why = why or "an index combined with another index or a value"
                kind[x[0]] = "other"
            else:
                kind[x[0]] = "other"
        elif op in ("imul", "ishl", "ishr", "ineg", "imod", "isext"):
            ins_regs = x[1:] if op != "ineg" else x[1:2]
            if any(kind.get(r) == "struct" for r in ins_regs):
                why = why or "%s of an index" % op
            kind[x[0]] = "other"
        elif op in ("width", "hi", "lo", "num"):
            kind[x[1]] = "other"
        elif op == "lindiff":
            kind[x[2]] = kind[x[3]] = "other"
        elif op == "fact.diff":
            kind[x[2]] = "other"
        elif op == "fact.range":
            kind[x[1]] = kind[x[2]] = "other"
        elif op in ("ieq", "ine", "ilt", "ile"):
            ks = {kind.get(x[0], "other"), kind.get(x[1], "other")}
            if ks == {"struct", "other"}:
                why = why or "an index compared with a value"
        if op in ("argi", "elem") and kind.get(x[1], "other") == "other":
            why = why or "%s by a value, not an index" % op
        if op == "sub" and "other" in (kind.get(x[1]), kind.get(x[2])):
            why = why or "sub by a value, not an index"
        if op == "mk":
            for rk, r in ins.get("refs", []):
                if rk != "l":
                    continue
                src = listop.get(r)
                if src is None or src != ins["op"] or src not in ASSOC:
                    why = why or "a list of %s spliced into %s" % (src, ins["op"])
    return max(4, (P + 1) * (2 * C + 2) + P), why


BOOL = ("bool",)


def bv(w):
    return ("bv", w)


def smt_sort(s):
    return "Bool" if s == BOOL else "(_ BitVec %d)" % s[1]


class Infeasible(Exception):
    """The path is not an instance (a structural test or a guard on
    concrete values fails): no obligation."""


class Unsupported(Exception):
    pass


class PNode:
    """A node of the pattern: sort known at creation, operator and
    arguments as the program fixes them."""

    __slots__ = ("id", "sort", "op", "args", "hi", "lo")

    def __init__(self, nid, sort):
        self.id, self.sort, self.op, self.args = nid, sort, None, None
        self.hi = self.lo = None


class Built:
    """A right-hand-side term."""

    __slots__ = ("op", "sort", "args", "hi", "lo", "val")

    def __init__(self, op, sort, args, hi=None, lo=None, val=None):
        self.op, self.sort, self.args = op, sort, args
        self.hi, self.lo, self.val = hi, lo, val


class State:
    def __init__(self):
        self.nodes = []
        self.N = [None] * 16
        self.I = [None] * 16
        self.L = [None] * 4
        self.hyps = []  # deferred: functions of the finished state -> smt
        self.ints = []  # declared Int symbols
        self.goal = None
        self.hint = 0

    def copy(self):
        s = State.__new__(State)
        memo = {}
        s.nodes = []
        for n in self.nodes:
            m = PNode(n.id, n.sort)
            m.op, m.hi, m.lo = n.op, n.hi, n.lo
            memo[id(n)] = m
            s.nodes.append(m)
        for n, m in zip(self.nodes, s.nodes):
            m.args = None if n.args is None else [memo[id(a)] for a in n.args]

        def tr(v):
            if isinstance(v, PNode):
                return memo[id(v)]
            if isinstance(v, Built):
                return Built(v.op, v.sort, [tr(a) for a in v.args], v.hi, v.lo, v.val)
            if isinstance(v, list):
                return [tr(a) for a in v]
            if isinstance(v, tuple):
                return tuple(tr(a) for a in v)
            return v

        s.N = [tr(v) for v in self.N]
        s.I = [tr(v) for v in self.I]
        s.L = [tr(v) for v in self.L]
        s.hyps = [tr(h) for h in self.hyps]
        s.ints = list(self.ints)
        s.goal = tr(self.goal)
        s.hint = self.hint
        s.memo_tr = tr
        return s


class Gen:
    """Enumerates the instances of one program at base width W."""

    def __init__(self, rule, premises, W, cap, arity):
        self.rule, self.premises, self.W, self.cap = rule, premises, W, cap
        self.arities = range(1, arity + 1)
        self.out = []
        self.dropped = 0
        self.code = rule["code"]
        self.lemma = rule["kind"] == "lemma"

    # ---- choices -------------------------------------------------------
    def widths(self, lo=1, hi=None):
        W = self.W
        hi = W if hi is None else hi
        if W <= 8:
            return [w for w in range(lo, hi + 1)]
        return sorted({w for w in (1, 2, W // 2, W - 1, W) if lo <= w <= hi})

    def bounds(self, k):
        """offsets 0..k"""
        if self.W <= 8:
            return list(range(0, k + 1))
        return sorted({0, 1, k // 2, k} & set(range(0, k + 1)))

    def compositions(self, total, k):
        if k == 1:
            return [[total]] if total >= 1 else []
        if self.W <= 8:
            out = []
            for cut in itertools.combinations(range(1, total), k - 1):
                b = (0,) + cut + (total,)
                out.append([b[i + 1] - b[i] for i in range(k)])
            return out
        if total < k:
            return []
        eq = [total // k] * k
        eq[-1] += total - sum(eq)
        first = [total - (k - 1)] + [1] * (k - 1)
        last = [1] * (k - 1) + [total - (k - 1)]
        return [list(c) for c in {tuple(eq), tuple(first), tuple(last)}]

    # ---- the walk ------------------------------------------------------
    def run(self):
        roots = []
        W = self.W
        if self.lemma:
            nin = 1 if self.rule["atom"] == "range" else 2
            st = State()
            for k in range(nin):
                n = PNode(k, bv(W))
                st.nodes.append(n)
                st.N[k] = n
            roots.append(st)
        else:
            op = self.rule["root"]
            kind = OPS[op][2]
            # W is the largest width of an instance: an extract's result
            # is any narrower width of an argument of width at most W
            sorts = (
                [BOOL, bv(W)]
                if kind == "ite"
                else [BOOL]
                if kind in ("bool", "eq", "cmp", "bool0")
                else [bv(r) for r in self.widths(1, W)]
                if kind == "extract"
                else [bv(W)]
            )
            for so in sorts:
                st = State()
                n = PNode(0, so)
                st.nodes.append(n)
                st.N[0] = n
                roots.append(st)
        for st in roots:
            self.step(st, 0)
            if len(self.out) >= self.cap:
                break

    def emit(self, st):
        if len(self.out) >= self.cap:
            self.dropped += 1
            return
        self.out.append(st)

    def fork(self, st, pc, choices, apply):
        for ch in choices:
            s2 = st.copy()
            try:
                apply(s2, ch)
            except Infeasible:
                continue
            self.step(s2, pc)

    def newnode(self, st, sort):
        n = PNode(len(st.nodes), sort)
        st.nodes.append(n)
        return n

    def set_op(self, st, pc, n, op, after):
        """Gives node n operator op (forking over its free choices), then
        continues with after(state) at pc."""
        if n.op is not None:
            if n.op != op:
                return  # not an instance
            after(st)
            self.step(st, pc)
            return
        lo, hi, kind = OPS[op]
        if kind in ("bool", "eq", "cmp", "bool0") and n.sort != BOOL:
            return
        if kind in ("bv", "concat", "extract", "ext", "num") and n.sort == BOOL:
            return
        if kind == "leaf":
            raise Unsupported("a test of op atom")
        choices = []
        if kind == "extract":
            r = n.sort[1]
            for wa in self.widths(r, max(self.W, r)):
                for lo_ in self.bounds(wa - r):
                    choices.append(("x", wa, lo_ + r - 1, lo_))
        elif kind == "ext":
            r = n.sort[1]
            # an extension by 0 bits included
            for wa in self.widths(1, r):
                choices.append(("e", wa))
        elif hi is V:
            for k in self.arities:
                if kind == "concat":
                    for parts in self.compositions(n.sort[1], k):
                        choices.append(("c", k, parts))
                else:
                    choices.append(("n", k))
        elif kind == "eq" or kind == "cmp":
            if kind == "eq":
                choices.append(("s", BOOL))
            choices.append(("s", bv(self.W)))
        else:
            choices.append(("-",))

        def apply(s2, ch):
            m = s2.nodes[n.id]
            m.op = op
            if op in ("num", "true", "false"):
                m.args = []
            elif ch[0] == "x":
                m.hi, m.lo = ch[2], ch[3]
                m.args = [self.newnode(s2, bv(ch[1]))]
            elif ch[0] == "e":
                m.args = [self.newnode(s2, bv(ch[1]))]
            elif ch[0] == "c":
                m.args = [self.newnode(s2, bv(w)) for w in ch[2]]
            elif ch[0] == "n":
                so = BOOL if kind == "bool" else m.sort
                m.args = [self.newnode(s2, so) for _ in range(ch[1])]
            elif ch[0] == "s":
                m.args = [self.newnode(s2, ch[1]) for _ in range(2)]
            elif kind == "ite":
                m.args = [
                    self.newnode(s2, BOOL),
                    self.newnode(s2, m.sort),
                    self.newnode(s2, m.sort),
                ]
            elif kind == "bool":
                m.args = [self.newnode(s2, BOOL) for _ in range(lo)]
            elif kind == "bv":
                m.args = [self.newnode(s2, m.sort) for _ in range(lo)]
            else:
                raise Unsupported("operator %s" % op)
            after(s2)

        self.fork(st, pc, choices, apply)

    def ival(self, st, r):
        v = st.I[r]
        if v is None:
            raise Unsupported("an unset Int register i%d" % r)
        return v

    def conc(self, st, r, what):
        v = self.ival(st, r)
        if not isinstance(v, int):
            raise Unsupported("a symbolic %s" % what)
        return v

    def shift_bound(self, st, kv):
        """The largest shift amount the hypotheses allow for the symbolic
        value kv, a numeral's value (so never below 0): a guard kv < c or
        kv <= c with c a concrete Int (at most 4096); any other symbolic
        amount is unsupported."""
        if not (isinstance(kv, tuple) and kv[0] == "bv2nat"):
            raise Unsupported("a symbolic shift")
        best = None
        for h in st.hyps:
            if h[0] != "cmp" or h[1] not in ("ilt", "ile") or h[2] != kv:
                continue
            if not isinstance(h[3], int):
                continue
            k = h[3] - 1 if h[1] == "ilt" else h[3]
            best = k if best is None else min(best, k)
        if best is None or best > 4096:
            raise Unsupported("a symbolic shift")
        return best

    def step(self, st, pc):
        code = self.code
        while pc < len(code):
            ins = code[pc]
            op, x = ins["i"], ins.get("x", [])
            pc += 1
            N, I, L = st.N, st.I, st.L
            if bool(ins.get("search")) != (op in SEARCH_OPS):
                raise Unsupported("the search flag of %s disagrees" % op)
            if op in SEARCH_OPS:
                continue
            if op == "op":
                n = N[x[0]]
                return self.set_op(st, pc, n, ins["op"], lambda s: None)
            if op == "num":
                n, r = N[x[0]], x[1]

                def after(s, n=n, r=r):
                    s.I[r] = ("bv2nat", s.nodes[n.id])

                return self.set_op(st, pc, n, "num", after)
            if op in ("hi", "lo"):
                n, r = N[x[0]], x[1]

                def after(s, n=n, r=r, op=op):
                    m = s.nodes[n.id]
                    s.I[r] = m.hi if op == "hi" else m.lo

                return self.set_op(st, pc, n, "extract", after)
            if op == "arity":
                n = N[x[0]]
                if n.args is None:
                    raise Unsupported("arity of a node of unknown operator")
                if len(n.args) != ins["imm"]:
                    return
                continue
            if op in ("arg", "argi", "args", "pick"):
                n = N[x[0]]
                if n.op is None or n.args is None:
                    if n.op is None:
                        raise Unsupported("%s of a node of unknown operator" % op)
                if op == "arg":
                    k = ins["imm"]
                    if not 0 <= k < len(n.args):
                        return
                    N[x[1]] = n.args[k]
                elif op == "argi":
                    k = self.conc(st, x[1], "argument index")
                    if not 0 <= k < len(n.args):
                        return
                    N[x[2]] = n.args[k]
                elif op == "args":
                    L[x[1]] = list(n.args)
                else:
                    r = x[1]

                    def ap(s, k, r=r):
                        s.I[r] = k

                    return self.fork(st, pc, range(len(n.args)), ap)
                continue
            if op == "width":
                n = N[x[0]]
                if n.sort == BOOL:
                    return
                I[x[1]] = n.sort[1]
                continue
            if op == "same":
                a, b = N[x[0]], N[x[1]]
                if a is not b:
                    if a.sort != b.sort:
                        return
                    st.hyps.append(("eq", a, b))
                continue
            if op == "len":
                I[x[1]] = len(L[x[0]])
                continue
            if op == "sub":
                i1 = self.conc(st, x[1], "list index")
                i2 = self.conc(st, x[2], "list index")
                lst = L[x[0]]
                if not 0 <= i1 <= i2 <= len(lst):
                    return
                L[x[3]] = lst[i1:i2]
                continue
            if op == "elem":
                k = self.conc(st, x[1], "list index")
                if not 0 <= k < len(L[x[0]]):
                    return
                N[x[2]] = L[x[0]][k]
                continue
            if op == "iconst":
                I[x[0]] = ins["imm"]
                continue
            if op in ("iadd", "isub", "imul"):
                a, b = self.ival(st, x[1]), self.ival(st, x[2])
                if isinstance(a, int) and isinstance(b, int):
                    I[x[0]] = (
                        a + b if op == "iadd" else a - b if op == "isub" else a * b
                    )
                else:
                    I[x[0]] = ({"iadd": "+", "isub": "-", "imul": "*"}[op], a, b)
                continue
            if op in ("ishl", "ishr"):
                a = self.ival(st, x[1])

                def shifted(a, k, op=op):
                    if isinstance(a, int):
                        return a << k if op == "ishl" else a >> k
                    return ("*" if op == "ishl" else "div", a, 1 << k)

                kv = self.ival(st, x[2])
                if not isinstance(kv, int):
                    # a symbolic amount below a concrete bound that a guard
                    # (an earlier hypothesis) states: every amount 0..K
                    K = self.shift_bound(st, kv)
                    d = x[0]

                    def ap(s, k, kv=kv, a=a, d=d):
                        tr = s.memo_tr
                        s.hyps.append(("cmp", "ieq", tr(kv), k))
                        s.I[d] = shifted(tr(a), k)

                    return self.fork(st, pc, range(0, K + 1), ap)
                k = kv
                if k < 0 or k > 4096:
                    return
                I[x[0]] = shifted(a, k)
                continue
            if op == "ineg":
                a = self.ival(st, x[1])
                I[x[0]] = -a if isinstance(a, int) else ("-", 0, a)
                continue
            if op in ("imod", "isext"):
                a = self.ival(st, x[1])
                w = self.conc(st, x[2], "modulus width")
                if w < 0 or w > 4096 or (op == "isext" and w == 0):
                    return
                if isinstance(a, int):
                    v = a % (1 << w)
                    if op == "isext" and v >> (w - 1):
                        v -= 1 << w
                    I[x[0]] = v
                else:
                    I[x[0]] = ("mod", a, 1 << w) if op == "imod" else ("sext", a, w)
                continue
            if op in ("ieq", "ine", "ilt", "ile"):
                a, b = self.ival(st, x[0]), self.ival(st, x[1])
                if isinstance(a, int) and isinstance(b, int):
                    ok = {"ieq": a == b, "ine": a != b, "ilt": a < b, "ile": a <= b}[op]
                    if not ok:
                        return
                else:
                    st.hyps.append(("cmp", op, a, b))
                continue
            if op == "lindiff":
                a, b = N[x[0]], N[x[1]]
                if a.sort == BOOL or a.sort != b.sort:
                    return
                w = a.sort[1]
                c = "c%d" % len(st.ints)
                st.ints.append((c, w))
                tr, cr = x[2], x[3]

                def ap(s, t, a=a, b=b, w=w, c=c, tr=tr, cr=cr):
                    s.I[tr] = t
                    s.I[cr] = ("sym", c)
                    if t:
                        s.hyps.append(("congr", s.nodes[a.id], s.nodes[b.id], c, w, t))

                # every modulus 0..w, at every width
                return self.fork(st, pc, range(0, w + 1), ap)
            if op in ("fact.ne", "fact.diff", "fact.range"):
                kind = op.split(".")[1]
                a = N[x[0]]
                if a.sort == BOOL:
                    return
                w = a.sort[1]
                if kind == "ne":
                    b = N[x[1]]
                    if b.sort != a.sort:
                        return
                    st.hyps.append(("ne", a, b))
                elif kind == "diff":
                    b = N[x[1]]
                    if b.sort != a.sort:
                        return
                    c = "c%d" % len(st.ints)
                    st.ints.append((c, w))
                    I[x[2]] = ("sym", c)
                    st.hyps.append(("congr", a, b, c, w, w))
                else:
                    lo_, hi_ = "c%d" % len(st.ints), "c%d" % (len(st.ints) + 1)
                    st.ints += [(lo_, None), (hi_, None)]
                    I[x[1]], I[x[2]] = ("sym", lo_), ("sym", hi_)
                    st.hyps.append(("range", a, lo_, hi_))
                continue
            if op in ("assume", "oblige"):
                p = self.premises.get(ins.get("premise"))
                if p is None:
                    raise Unsupported("premise %r" % ins.get("premise"))
                st.hyps.append(("premise", p["smt"], [N[r] for r in ins["refs"]]))
                continue
            if op == "mk":
                args = []
                for kind, r in ins["refs"]:
                    args.extend(L[r] if kind == "l" else [N[r]])
                if not args:
                    raise Unsupported("mk with no argument")
                if ins.get("collapse") and len(args) == 1:
                    N[x[0]] = args[0]
                    continue
                o = ins["op"]
                prm = [self.conc(st, p, "mk parameter") for p in ins.get("params", [])]
                N[x[0]] = self.build(o, args, prm)
                if N[x[0]] is None:
                    return
                continue
            if op == "mknum":
                w = self.conc(st, x[2], "numeral width")
                if w <= 0:
                    return
                N[x[0]] = Built("num", bv(w), [], val=self.ival(st, x[1]))
                continue
            if op == "mkbool":
                N[x[0]] = Built("true" if ins["imm"] else "false", BOOL, [])
                continue
            if op == "result":
                if N[x[0]].sort != st.N[0].sort:
                    st.goal = ("sort", st.N[0].sort, N[x[0]].sort)
                else:
                    st.goal = ("eq", st.N[0], N[x[0]])
                continue
            if op in ("concl.ne", "concl.diff", "concl.range"):
                kind = op.split(".")[1]
                if kind == "ne":
                    st.goal = ("ne", N[x[0]], N[x[1]])
                elif kind == "diff":
                    st.goal = ("diff", N[x[0]], N[x[1]], self.ival(st, x[2]))
                else:
                    st.goal = (
                        "range",
                        N[x[0]],
                        self.ival(st, x[1]),
                        self.ival(st, x[2]),
                    )
                continue
            raise Unsupported("instruction %s" % op)
        if st.goal is None:
            raise Unsupported("no result")
        self.emit(st)

    def build(self, o, args, prm):
        """The sort of o(args); None: ill-sorted on this path."""
        if o not in OPS:
            raise Unsupported("mk %s" % o)
        lo, hi, kind = OPS[o]
        so = [a.sort for a in args]
        if kind in ("bool", "eq", "cmp"):
            sort = BOOL
            if kind == "bool" and any(s != BOOL for s in so):
                return None
            if kind in ("eq", "cmp") and (len(so) != 2 or so[0] != so[1]):
                return None
        elif kind == "ite":
            if so[0] != BOOL or so[1] != so[2]:
                return None
            sort = so[1]
        elif kind == "bv":
            if BOOL in so or len(set(so)) != 1:
                return None
            sort = so[0]
        elif kind == "concat":
            if BOOL in so:
                return None
            sort = bv(sum(s[1] for s in so))
        elif kind == "extract":
            h, l_ = prm
            if so[0] == BOOL or not 0 <= l_ <= h < so[0][1]:
                return None
            return Built(o, bv(h - l_ + 1), args, hi=h, lo=l_)
        elif kind == "ext":
            if so[0] == BOOL or prm[0] < so[0][1]:
                return None
            return Built(o, bv(prm[0]), args, val=prm[0])
        else:
            raise Unsupported("mk %s" % o)
        return Built(o, sort, args)


# ---- SMT-LIB ---------------------------------------------------------------


class Smt:
    """The SMT-LIB script of one instance. Int registers are encoded as
    two's complement bit-vectors of one width WW wide enough that no
    operation of the instance overflows (interval bounds), so the query is
    pure bit-vector (z3 decides it by bit-blasting; mixing bv2nat / int2bv
    with integer arithmetic made z3 give up on the numeral folds). If some
    Int is unbounded (a range fact's bounds), the Int theory is used."""

    def __init__(self, st):
        self.st = st
        self.decls = []
        self.seen = set()
        self.width = {c: w for c, w in st.ints}
        self.ww = None
        # at least every width an Int is cut to or read from
        bits = [8] + [w + 1 for _, w in st.ints if w is not None]
        bits += [n.sort[1] + 1 for n in st.nodes if n.sort != BOOL]
        bits += [w + 1 for w in self.cut_widths()]
        try:
            for v in self.int_values():
                lo, hi = self.bound(v)
                bits.append(max(abs(lo), abs(hi)).bit_length() + 2)
            self.ww = max(bits)
        except Unbounded:
            self.ww = None

    def cut_widths(self):
        out = []

        def walk(t):
            if isinstance(t, Built):
                if t.sort != BOOL:
                    out.append(t.sort[1])
                for a in t.args:
                    walk(a)

        g = self.st.goal
        if g[0] == "eq":
            walk(g[2])
        return out

    def int_values(self):
        st = self.st
        out = []

        def walk(t):
            if isinstance(t, Built):
                if t.op == "num":
                    out.append(t.val)
                for a in t.args:
                    walk(a)

        for h in st.hyps:
            if h[0] == "cmp":
                out += [h[2], h[3]]
        g = st.goal
        if g[0] == "eq":
            walk(g[2])
        elif g[0] == "diff":
            out.append(g[3])
        elif g[0] == "range":
            out += [g[2], g[3]]
        return out

    def bound(self, v):
        if isinstance(v, int):
            return v, v
        tag = v[0]
        if tag == "sym":
            w = self.width.get(v[1])
            if w is None:
                raise Unbounded
            return 0, (1 << w) - 1
        if tag == "bv2nat":
            return 0, (1 << v[1].sort[1]) - 1
        if tag == "sext":
            w = v[2]
            return -(1 << (w - 1)), (1 << (w - 1)) - 1
        if tag == "mod":
            return 0, v[2] - 1
        a, b = self.bound(v[1]), self.bound(v[2])
        if tag == "+":
            return a[0] + b[0], a[1] + b[1]
        if tag == "-":
            return a[0] - b[1], a[1] - b[0]
        if tag in ("*", "div"):
            if tag == "div":  # by a positive constant
                return min(a[0], 0), max(a[1], 0)
            ps = [x * y for x in a for y in b]
            return min(ps), max(ps)
        raise Unbounded

    def var(self, n):
        name = ("k%d" if n.op == "num" else "v%d") % n.id
        if name not in self.seen:
            self.seen.add(name)
            self.decls.append("(declare-fun %s () %s)" % (name, smt_sort(n.sort)))
        return name

    def term(self, t):
        if isinstance(t, PNode):
            if t.op is None or t.op == "num":
                return self.var(t)
            return self.app(t.op, t.sort, t.args, t.hi, t.lo)
        if t.op == "num":
            return self.tobv(t.val, t.sort[1])
        if t.op in ("true", "false"):
            return t.op
        return self.app(t.op, t.sort, t.args, t.hi, t.lo)

    def app(self, op, sort, args, hi, lo):
        if op in ("true", "false"):
            return op
        a = [self.term(x) for x in args]
        if op == "extract":
            return "((_ extract %d %d) %s)" % (hi, lo, a[0])
        if op in ("zero_extend", "sign_extend"):
            return "((_ %s %d) %s)" % (op, sort[1] - args[0].sort[1], a[0])
        if len(a) == 1 and OPS[op][1] is V:
            return a[0]  # a unary n-ary operator is its argument
        head = "=" if op == "iff" else op
        return "(%s %s)" % (head, " ".join(a))

    # ---- Int registers ---------------------------------------------------
    def lit(self, v):
        if self.ww is None:
            return str(v) if v >= 0 else "(- %d)" % -v
        return "(_ bv%d %d)" % (v % (1 << self.ww), self.ww)

    def ext(self, t, w):
        """a w-bit unsigned value as an Int register"""
        if self.ww is None:
            return "(bv2nat %s)" % t
        return t if w == self.ww else "((_ zero_extend %d) %s)" % (self.ww - w, t)

    def tobv(self, v, w):
        """an Int register mod 2^w as a w-bit vector"""
        if self.ww is None:
            return "((_ int2bv %d) %s)" % (w, self.int(v))
        return "((_ extract %d 0) %s)" % (w - 1, self.int(v))

    def int(self, v):
        if isinstance(v, int):
            return self.lit(v)
        tag = v[0]
        if tag == "sym":
            w = self.width.get(v[1])
            return v[1] if w is None or self.ww is None else self.ext(v[1], w)
        if tag == "bv2nat":
            return self.ext(self.var(v[1]), v[1].sort[1])
        if tag == "sext":
            w = v[2]
            if self.ww is None:
                m = "(mod %s %d)" % (self.int(v[1]), 1 << w)
                return "(ite (>= %s %d) (- %s %d) %s)" % (
                    m,
                    1 << (w - 1),
                    m,
                    1 << w,
                    m,
                )
            return "((_ sign_extend %d) ((_ extract %d 0) %s))" % (
                self.ww - w,
                w - 1,
                self.int(v[1]),
            )
        a, b = self.int(v[1]), self.int(v[2])
        if self.ww is None:
            return "(%s %s %s)" % (tag, a, b)
        if tag == "mod":  # by 2^w
            w = v[2].bit_length() - 1
            if w == 0:
                return self.lit(0)
            return self.ext("((_ extract %d 0) %s)" % (w - 1, a), w)
        op = {"+": "bvadd", "-": "bvsub", "*": "bvmul", "div": "bvsdiv"}[tag]
        if tag == "div":  # floor division by 2^k: an arithmetic shift
            k = v[2].bit_length() - 1
            return "(bvashr %s %s)" % (a, self.lit(k))
        return "(%s %s %s)" % (op, a, b)

    def hyp(self, h):
        k = h[0]
        if k == "eq":
            return "(= %s %s)" % (self.term(h[1]), self.term(h[2]))
        if k == "ne":
            return "(not (= %s %s))" % (self.term(h[1]), self.term(h[2]))
        if k == "cmp":
            a, b = self.int(h[2]), self.int(h[3])
            if h[1] == "ine":
                return "(not (= %s %s))" % (a, b)
            if self.ww is None:
                o = {"ieq": "=", "ilt": "<", "ile": "<="}[h[1]]
            else:
                o = {"ieq": "=", "ilt": "bvslt", "ile": "bvsle"}[h[1]]
            return "(%s %s %s)" % (o, a, b)
        if k == "congr":
            # a - b = c (mod 2^t)
            _, a, b, c, w, t = h
            d = "(bvsub %s %s)" % (self.term(a), self.term(b))
            cw = c if self.ww is not None else "((_ int2bv %d) %s)" % (w, c)
            return "(= ((_ extract %d 0) %s) ((_ extract %d 0) %s))" % (
                t - 1,
                d,
                t - 1,
                cw,
            )
        if k == "range":
            _, a, lo, hi = h
            v = "(bv2nat %s)" % self.term(a)
            return "(and (<= %s %s) (<= %s %s))" % (lo, v, v, hi)
        if k == "premise":
            s = h[1]
            for i, n in enumerate(h[2]):
                s = s.replace("$%d" % i, self.term(n))
            return s
        raise ValueError(h)

    def goal(self, g):
        k = g[0]
        if k == "sort":  # a replacement of another sort: never sound
            return "false"
        if k == "eq":
            return "(= %s %s)" % (self.term(g[1]), self.term(g[2]))
        if k == "ne":
            return "(not (= %s %s))" % (self.term(g[1]), self.term(g[2]))
        if k == "diff":
            w = g[1].sort[1]
            return "(= (bvsub %s %s) %s)" % (
                self.term(g[1]),
                self.term(g[2]),
                self.tobv(g[3], w),
            )
        if self.ww is not None:  # a range goal needs unbounded Ints
            raise Unsupported("a range conclusion")
        v = "(bv2nat %s)" % self.term(g[1])
        return "(and (<= %s %s) (<= %s %s))" % (self.int(g[2]), v, v, self.int(g[3]))

    def script(self):
        st = self.st
        body = []
        for c, w in st.ints:
            if self.ww is not None and w is not None:
                self.decls.append("(declare-fun %s () (_ BitVec %d))" % (c, w))
                continue
            self.decls.append("(declare-fun %s () Int)" % c)
            if w is not None:
                body.append("(assert (and (<= 0 %s) (< %s %d)))" % (c, c, 1 << w))
        hyps = [self.hyp(h) for h in st.hyps]
        goal = self.goal(st.goal)
        # every node of the pattern (leaf variables declared)
        for n in st.nodes:
            if n.op is None or n.op == "num":
                self.var(n)
        out = ["(push 1)"] + self.decls + body
        out += ["(assert %s)" % h for h in hyps]
        # the hypotheses alone (sat: the instance is not vacuous), then the
        # obligation (unsat: it holds)
        out += ["(check-sat)", "(assert (not %s))" % goal, "(check-sat)", "(pop 1)"]
        return "\n".join(out)


class Unbounded(Exception):
    pass


# ---- driver ----------------------------------------------------------------


def canon(rule, premises, machine):
    """The canonical text of a program (RuleSet::ruleCanon): sorted-key
    JSON of the machine version, root, atom, code and the premises it
    names. The machine version is in it, so a change of what an
    instruction means invalidates every recorded status."""
    used = []
    for ins in rule.get("code", []):
        if ins["i"] in ("assume", "oblige") and ins["premise"] not in used:
            used.append(ins["premise"])
    o = {
        "machine": machine,
        "root": rule.get("root", ""),
        "atom": rule.get("atom", ""),
        "code": rule["code"],
        "premises": [premises[n] for n in used],
    }
    return json.dumps(o, sort_keys=True, separators=(",", ":"))


def fnv(data):
    h = 0xCBF29CE484222325
    for c in data.encode():
        h = ((h ^ c) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return "fnv1a64:%016x" % h


ROW = re.compile(r'^\{"([^"]+)", "(fnv1a64:[0-9a-f]{16})", "([a-z-]+)"\},$')


def check_table(path, progs, premises, machine):
    """0 if the table at path is current for the programs, else 1 with one
    line per problem."""
    rows, bad = set(), []
    with open(path) as f:
        for k, line in enumerate(f, 1):
            line = line.strip()
            if not line or line.startswith("//"):
                continue
            m = ROW.match(line)
            if not m:
                bad.append("line %d: not a row of name, hash, status: %s" % (k, line))
                continue
            rows.add((m.group(1), m.group(2)))
    want = {(r["name"], fnv(canon(r, premises, machine))) for r in progs}
    for name, h in sorted(want - rows):
        bad.append("no row for %s %s (regenerate with --emit-table)" % (name, h))
    for name, h in sorted(rows - want):
        bad.append("a row for no program: %s %s" % (name, h))
    for b in bad:
        print("table: %s" % b)
    print("table: %s" % ("current" if not bad else "%d problem(s)" % len(bad)))
    return 1 if bad else 0


def parse_widths(s):
    out = []
    for part in s.split(","):
        if "-" in part:
            a, b = part.split("-")
            out.extend(range(int(a), int(b) + 1))
        else:
            out.append(int(part))
    return out


def discharge(rule, premises, widths, z3, rlimit, cap, dump):
    n_inst, dropped, done, live = 0, 0, [], 0
    arity, unjustified = arity_bound(rule)
    for W in widths:
        g = Gen(rule, premises, W, cap, arity)
        try:
            g.run()
        except Unsupported as e:
            return "unsupported", n_inst, str(e)
        dropped += g.dropped
        if not g.out:
            continue
        scripts = [Smt(st).script() for st in g.out]
        text = "(set-option :rlimit %d)\n(set-logic ALL)\n" % rlimit
        text += "\n".join(scripts) + "\n"
        if dump:
            path = os.path.join(dump, "%s-w%d.smt2" % (rule["name"], W))
            with open(path, "w") as f:
                f.write(text)
        with tempfile.NamedTemporaryFile("w", suffix=".smt2", delete=False) as f:
            f.write(text)
            tmp = f.name
        try:
            r = subprocess.run([z3, tmp], capture_output=True, text=True)
        finally:
            os.unlink(tmp)
        out = [ln.strip() for ln in r.stdout.splitlines() if ln.strip()]
        if len(out) != 2 * len(scripts) or any(
            x not in ("sat", "unsat", "unknown") for x in out
        ):
            bad = [x for x in out if x not in ("sat", "unsat", "unknown")]
            why = (bad[:1] or out[:1] or [r.stderr.strip()[:200]])[0]
            return "unsupported", n_inst, "z3: %s" % why
        live += sum(1 for x in out[0::2] if x == "sat")
        res = out[1::2]
        n_inst += len(res)
        done.append(W)
        if "sat" in res:
            k = res.index("sat")
            return (
                "failed",
                n_inst,
                "width %d instance %d: %s"
                % (
                    W,
                    k,
                    " ".join(scripts[k].split("\n")[1:-4])[:400],
                ),
            )
        if "unknown" in res:
            return "unknown", n_inst, "width %d instance %d" % (W, res.index("unknown"))
    if not n_inst:
        return "vacuous", 0, "no instance at any width"
    if not live:
        return "vacuous", n_inst, "no instance has satisfiable hypotheses"
    notes = ["arity<=%d" % arity]
    if dropped:
        notes.append("dropped=%d" % dropped)
    if unjustified:
        notes.append("arity bound not justified: %s" % unjustified)
    # every instance up to the arity bound and the cap, else a sample
    st = "smt-sampled" if dropped or unjustified else "smt-bounded"
    return st, n_inst, " ".join(notes)


def main(argv=None):
    ap = argparse.ArgumentParser(description="Proof obligations of arena rules")
    ap.add_argument("rules", nargs="?")
    ap.add_argument("--z3", default=os.environ.get("SEA_Z3", "z3"))
    ap.add_argument("--rlimit", type=int, default=5000000)
    ap.add_argument("--widths", default="1-8,16,32,64")
    ap.add_argument("--max-instances", type=int, default=20000)
    ap.add_argument("--only", action="append", default=[], metavar="NAME")
    ap.add_argument("--emit-table", metavar="FILE")
    ap.add_argument("--statuses", action="store_true")
    ap.add_argument(
        "--check-table",
        metavar="FILE",
        help="check a status table (lib/Expr/ArenaObligations.def) against "
        "the rule file: well-formed rows (fnv1a64:<16 hex digits>), a row for "
        "every program's canonical hash, no row for another; no z3",
    )
    ap.add_argument("--report-only", action="store_true")
    ap.add_argument("--dump", metavar="DIR")
    ap.add_argument(
        "--ignore-hash",
        action="store_true",
        help="do not require the rule file's obligation hashes to be the "
        "canonical ones (an edited rule file; no --emit-table then)",
    )
    ap.add_argument("--agent", action="store_true")
    a = ap.parse_args(argv)
    if a.agent:
        print(AGENT, end="")
        return 0
    if not a.rules:
        ap.print_usage(sys.stderr)
        return 2
    try:
        with open(a.rules) as f:
            o = json.load(f)
    except (OSError, ValueError) as e:
        print("arena-obligations: %s" % e, file=sys.stderr)
        return 2
    premises = {p["name"]: p for p in o.get("premises", [])}
    progs = [r for r in o["rules"] if r["kind"] in ("program", "lemma")]
    if a.only:
        progs = [r for r in progs if r["name"] in a.only]
    if a.check_table:
        return check_table(a.check_table, progs, premises, o["machine"])
    if a.statuses:
        # a status whose hash is not the program's canonical one is stale
        for r in progs:
            h = fnv(canon(r, premises, o["machine"]))
            st = r["obligation"]["status"] or "unproved"
            if h != r["obligation"]["hash"]:
                st = "stale (unproved: hash %s, canonical %s)" % (
                    r["obligation"]["hash"],
                    h,
                )
            print("status: %d %s %s" % (r["id"], r["name"], st))
        return 0
    if a.dump:
        os.makedirs(a.dump, exist_ok=True)
    widths = parse_widths(a.widths)
    counts = {}
    rows = []
    for r in progs:
        h = fnv(canon(r, premises, o["machine"]))
        if h != r["obligation"]["hash"] and not a.ignore_hash:
            print(
                "arena-obligations: rule %d %s: canonical hash %s, the rule file "
                "says %s" % (r["id"], r["name"], h, r["obligation"]["hash"]),
                file=sys.stderr,
            )
            return 2
        st, n, why = discharge(
            r, premises, widths, a.z3, a.rlimit, a.max_instances, a.dump
        )
        counts[st] = counts.get(st, 0) + 1
        rows.append((r["name"], h, st))
        print(
            "obligation: %d %s %s instances=%d%s"
            % (r["id"], r["name"], st, n, (" why=%s" % why) if why else "")
        )
        sys.stdout.flush()
    ok = counts.get("smt-bounded", 0)
    print(
        "discharge: %d/%d (%.0f%%) failed=%d unknown=%d vacuous=%d unsupported=%d"
        % (
            ok,
            len(progs),
            100.0 * ok / max(1, len(progs)),
            counts.get("failed", 0),
            counts.get("unknown", 0),
            counts.get("vacuous", 0),
            counts.get("unsupported", 0),
        )
    )
    print("widths: %s" % a.widths)
    if a.emit_table and a.ignore_hash:
        print("arena-obligations: --emit-table with --ignore-hash", file=sys.stderr)
        return 2
    if a.emit_table:
        lines = [
            # split so that REUSE does not read these lines as this file's
            "// SPDX-" + "FileCopyrightText: 2026 The sea-mlir Authors",
            "// SPDX-" + "License-Identifier: Apache-2.0 WITH LLVM-exception",
            "//",
            "// Generated by utils/arena-obligations.py --emit-table; do not edit.",
            "// The obligation status of each rule program (docs/design/Arena.md,",
            '// "The matching machine"): {name, obligation hash, status},',
            "// widths %s." % a.widths,
        ]
        lines.append("// clang-format off")
        for name, h, st in sorted(set(rows)):
            lines.append('{"%s", "%s", "%s"},' % (name, h, st))
        lines.append("// clang-format on")
        with open(a.emit_table, "w") as f:
            f.write("\n".join(lines) + "\n")
    if a.report_only:
        return 0
    return 0 if ok == len(progs) else 1


if __name__ == "__main__":
    sys.exit(main())
