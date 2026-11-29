#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""arena-check: the forward checker of arena certificate logs.

Replays the log of an arena rewrite (docs/design/Arena.md, "Arena core",
"Log format") against the input and output queries, which it reads itself
from their SMT-LIB dumps. Trusted: this file only (the log reader, the
union-find with congruence closure, the rule classes, the SMT-LIB reader and
the presentation canonicalizer). The arena, its import and export, its rules
and heuristics are not trusted. Algorithm and trust base:
docs/design/Arena.md, "Forward checker". Run with --agent for the guide.
"""

import argparse
import json
import re
import sys
import threading

AGENT = """arena-check.py agent guide (plain, terse)

WHAT: checks the certificate log of an arena rewrite: every d / e / x / q
step in order, then that the log's claim (each input root equals its output
root) binds the input query to the output query, both read from their
SMT-LIB dumps (as sea-vc --smt2 prints them). A failed step names its log
line, the step, the rule and what differed.

WHY: the arena and its rules are not trusted; this checker is. An ok verdict
says: the output query is equivalent to the input query (the same
assignments of the free symbols satisfy them).

TYPICAL:
  arena-check.py run.log --input in.smt2 --output out.smt2
  arena-check.py run.log --unbound            # the log alone: partial
  arena-check.py run.log ... --allow-unchecked bv.comm   # trust one label
  arena-check.py run.log ... --nary-sums   # dumps of --solver-nary-sums
  sea-arena-test emit merge out/m && arena-check.py out/m.log \\
      --input out/m.in.smt2 --output out/m.out.smt2

RULE CLASSES (an e step's class: the rule label's first dot-separated
component, `cong`, `eval`, `ac(<op>)`, `lin`, `slice`, `bool`; the label is
otherwise untrusted): cong (a = b already follows by congruence and
transitivity), eval (both sides evaluate to the same constant: numerals mod
2^w, SMT-LIB semantics). ac, lin, slice, bool: not implemented yet (P3); an
e step of an unknown or unimplemented class fails unless its label is
given to --allow-unchecked (then counted and reported).

OUTPUT (stdout, `key: value` lines):
  steps: d=<n> e=<n> x=<n> merges=<n> patches=<n>
  rule.<class>: <n>                 e steps checked per class
  unchecked: <n> [<label>=<n> ...]  e steps trusted by --allow-unchecked
  bound: input=<file> output=<file> | no
  claim: input <=> output           (bound runs)
  verdict: ok | partial | rejected  partial: unbound or unchecked steps
  error: [<kind>] line <n> <step>: <what differed>     (rejected)
  detail: <text>                    (rejected; optional lines)
Kinds: log.format log.order d.redefined d.arity d.sort d.dead-arg
  e.dead e.fact e.sort e.rule-unknown e.rule-unimplemented e.cong e.eval
  x.dead x.merge x.used q.shape q.dead q.class q.bind-in q.bind-out q.not-bool
  q.cycle
  input.parse output.parse internal.

STEPS: x with "into" is a merge: the node and its survivor must be live
and equal by the log (x.merge otherwise); the node's uses move to the
survivor. x without "into" kills an unused node (x.used otherwise).

STATUS CODES: 0 ok or partial (and --agent, -h); 1 rejected, including
error: [internal] (a checker bug or exhausted memory); 2 usage error
(bad arguments, a missing file).
"""


class Reject(Exception):
    """A failed check: kind, message, optional detail lines."""

    def __init__(self, kind, msg, detail=()):
        super().__init__(msg)
        self.kind = kind
        self.msg = msg
        self.detail = list(detail)


# --------------------------------------------------------------------------
# The log reader: the only code that knows the log's format (JSON lines, the
# prototype format). The checker sees Step records.
# --------------------------------------------------------------------------


class Step:
    """One log step. kind: d e x q. line: its log line (1-based).

    d: id, op, sort, opaque (bool), text (atom), val (num: int as written),
       hi, lo (extract), args (tuple of ids)
    e: id (fact), a, b, rule, hints (tuple of fact ids), cls (optional class)
    x: id, into (the survivor of a merge, or None for a kill)
    q: ins, outs (tuples of ids)
    """

    __slots__ = (
        "kind",
        "line",
        "id",
        "op",
        "sort",
        "opaque",
        "text",
        "val",
        "hi",
        "lo",
        "args",
        "a",
        "b",
        "rule",
        "hints",
        "cls",
        "ins",
        "outs",
        "into",
    )

    def __init__(self, kind, line):
        self.kind = kind
        self.line = line
        for s in Step.__slots__[2:]:
            setattr(self, s, None)

    def name(self):
        return "%s %s" % (self.kind, self.id if self.kind != "q" else "")


def _int(o, key, lineno):
    v = o.get(key)
    if not isinstance(v, int) or isinstance(v, bool) or v < 0:
        raise Reject(
            "log.format", "line %d: field %r is not a natural number" % (lineno, key)
        )
    return v


def _ids(o, key, lineno):
    v = o.get(key)
    if not isinstance(v, list) or not all(
        isinstance(x, int) and not isinstance(x, bool) and x >= 0 for x in v
    ):
        raise Reject(
            "log.format", "line %d: field %r is not a list of ids" % (lineno, key)
        )
    return tuple(v)


def read_json_log(f):
    """Steps of a JSON-lines log (the header is checked, not yielded)."""
    header = False
    for lineno, raw in enumerate(f, 1):
        raw = raw.strip()
        if not raw:
            continue
        try:
            o = json.loads(raw)
        except ValueError as e:
            raise Reject("log.format", "line %d: not JSON: %s" % (lineno, e)) from None
        if not isinstance(o, dict):
            raise Reject("log.format", "line %d: not a JSON object" % lineno)
        t = o.get("t")
        if not header:
            if t != "arena" or type(o.get("version")) is not int or o["version"] != 1:
                raise Reject(
                    "log.format",
                    'line %d: no header {"t":"arena","version":1}' % lineno,
                )
            header = True
            continue
        s = Step(t, lineno)
        if t == "d":
            s.id = _int(o, "id", lineno)
            s.op = o.get("op")
            s.sort = o.get("sort")
            if not isinstance(s.op, str) or not isinstance(s.sort, str):
                raise Reject("log.format", "line %d: d needs op and sort" % lineno)
            s.opaque = o.get("opaque") is True
            s.args = _ids(o, "args", lineno)
            if s.op == "extract" and not s.opaque:
                s.hi, s.lo = _int(o, "hi", lineno), _int(o, "lo", lineno)
            if s.op == "num" and not s.opaque:
                v = o.get("val")
                try:
                    if isinstance(v, bool) or not isinstance(v, (str, int)):
                        raise TypeError
                    s.val = int(v)
                except (TypeError, ValueError):
                    raise Reject(
                        "log.format", "line %d: num without a decimal val" % lineno
                    ) from None
            if s.op == "atom" and not s.opaque:
                s.text = o.get("text")
                if not isinstance(s.text, str):
                    raise Reject("log.format", "line %d: atom without text" % lineno)
        elif t == "e":
            s.id = _int(o, "id", lineno)
            s.a, s.b = _int(o, "a", lineno), _int(o, "b", lineno)
            s.rule = o.get("rule")
            if not isinstance(s.rule, str):
                raise Reject("log.format", "line %d: e without rule" % lineno)
            s.hints = _ids(o, "hints", lineno)
            if isinstance(o.get("class"), str):
                s.cls = o["class"]
        elif t == "x":
            s.id = _int(o, "id", lineno)
            if "into" in o:
                s.into = _int(o, "into", lineno)
        elif t == "q":
            s.ins, s.outs = _ids(o, "in", lineno), _ids(o, "out", lineno)
        else:
            raise Reject("log.format", "line %d: unknown step %r" % (lineno, t))
        yield s
    if not header:
        raise Reject("log.format", "empty log")


# --------------------------------------------------------------------------
# Operators and sorts
# --------------------------------------------------------------------------

V = None  # variadic
# name -> (min arity, max arity, shape)
OPS = {
    "atom": (0, 0, "leaf"),
    "num": (0, 0, "leaf"),
    "true": (0, 0, "leaf"),
    "false": (0, 0, "leaf"),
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

# The operators z3 declares associative: its printer (pp.flat_assoc) writes
# an unshared argument of the same operator into its parent's argument list.
# concat is not one of them.
ASSOC = {"and", "or", "xor", "bvadd", "bvmul", "bvand", "bvor", "bvxor"}
# ExprToZ writes these with three or more arguments as a right-nested chain
# of binary applications (concat always, the others unless
# --solver-nary-sums)
NARY_BV = {"bvadd", "bvmul", "bvand", "bvor", "bvxor"}


def width(sort):
    """The width of a bit-vector sort string (bv<w>), else None."""
    if sort.startswith("bv") and sort[2:].isdigit() and int(sort[2:]) > 0:
        return int(sort[2:])
    return None


def known(sort):
    return sort == "bool" or width(sort) is not None


# --------------------------------------------------------------------------
# Evaluation (rule class eval): SMT-LIB semantics, values are Python bools
# and naturals below 2^w
# --------------------------------------------------------------------------


def _udiv(a, b, m):
    return m if b == 0 else a // b


def _urem(a, b):
    return a if b == 0 else a % b


def eval_op(op, w, vals, ws, param=None):
    """The value of op over vals. w: the result width (bv results), ws: the
    argument widths. None if op has no evaluation here."""
    m = (1 << w) - 1 if w else 0
    if op == "not":
        return not vals[0]
    if op == "and":
        return all(vals)
    if op == "or":
        return any(vals)
    if op == "xor":
        return sum(1 for v in vals if v) % 2 == 1
    if op == "=>":
        return (not vals[0]) or vals[1]
    if op in ("iff", "="):
        return vals[0] == vals[1]
    if op == "distinct":
        return vals[0] != vals[1]
    if op == "bvnot":
        return ~vals[0] & m
    if op == "bvneg":
        return -vals[0] & m
    if op == "bvadd":
        return sum(vals) & m
    if op == "bvmul":
        r = 1
        for v in vals:
            r = (r * v) & m
        return r
    if op == "bvand":
        r = m
        for v in vals:
            r &= v
        return r
    if op == "bvor":
        r = 0
        for v in vals:
            r |= v
        return r
    if op == "bvxor":
        r = 0
        for v in vals:
            r ^= v
        return r
    if op == "concat":
        r = 0
        for v, vw in zip(vals, ws):
            r = (r << vw) | v
        return r
    if op == "extract":
        return (vals[0] >> param[1]) & m
    if op == "zero_extend":
        return vals[0]
    if op == "sign_extend":
        aw = ws[0]
        return vals[0] | (m ^ ((1 << aw) - 1)) if vals[0] >> (aw - 1) else vals[0]
    if op in ("bvult", "bvule", "bvugt", "bvuge", "bvslt", "bvsle", "bvsgt", "bvsge"):
        a, b = vals
        if op[2] == "s":
            aw = ws[0]
            a = a - (1 << aw) if a >> (aw - 1) else a
            b = b - (1 << aw) if b >> (aw - 1) else b
        return {"lt": a < b, "le": a <= b, "gt": a > b, "ge": a >= b}[op[3:]]
    a, b = vals[0], vals[-1]
    neg = lambda x: -x & m  # noqa: E731
    msb = lambda x: x >> (w - 1)  # noqa: E731
    if op == "bvsub":
        return (a - b) & m
    if op == "bvudiv":
        return _udiv(a, b, m)
    if op == "bvurem":
        return _urem(a, b)
    if op == "bvsdiv":
        sa, sb = msb(a), msb(b)
        if not sa and not sb:
            return _udiv(a, b, m)
        if sa and not sb:
            return neg(_udiv(neg(a), b, m))
        if not sa and sb:
            return neg(_udiv(a, neg(b), m))
        return _udiv(neg(a), neg(b), m)
    if op == "bvsrem":
        sa, sb = msb(a), msb(b)
        if not sa and not sb:
            return _urem(a, b)
        if sa and not sb:
            return neg(_urem(neg(a), b))
        if not sa and sb:
            return _urem(a, neg(b))
        return neg(_urem(neg(a), neg(b)))
    if op == "bvsmod":
        sa, sb = msb(a), msb(b)
        u = _urem(neg(a) if sa else a, neg(b) if sb else b)
        if u == 0 or (not sa and not sb):
            return u
        if sa and not sb:
            return (neg(u) + b) & m
        if not sa and sb:
            return (u + b) & m
        return neg(u)
    if op == "bvshl":
        return 0 if b >= w else (a << b) & m
    if op == "bvlshr":
        return 0 if b >= w else a >> b
    if op == "bvashr":
        if msb(a):
            return m if b >= w else ((a | (~m)) >> b) & m
        return 0 if b >= w else a >> b
    return None


# --------------------------------------------------------------------------
# The canonical form of the binding: concrete terms modulo presentation
# --------------------------------------------------------------------------


class Canon:
    """Interned terms (op, params, args), each id one term. mk applies only
    presentation identities, each a semantic identity: iff is =; a binary
    distinct is (not (= a b)). Numerals are their value mod 2^w, extensions
    name their target width, atoms are (name, sort) with every non-Boolean,
    non-bit-vector sort written `other`, a foreign operator is its name (the
    callers build those parameters). No flattening here: printed_terms
    splices associative arguments as z3's printer does."""

    def __init__(self):
        self.table = {}
        self.nodes = []

    def mk(self, op, params, args):
        if op == "iff":
            op = "="
        if op == "distinct":
            return self.mk("not", (), [self.mk("=", (), args)])
        key = (op, params, tuple(args))
        c = self.table.get(key)
        if c is None:
            c = len(self.nodes)
            self.nodes.append(key)
            self.table[key] = c
        return c

    def conjuncts(self, roots):
        """The set of conjuncts of the conjunction of roots: every `and`
        reached from the roots through `and`s is opened (associativity,
        commutativity, idempotence), each node once; true is dropped, and a
        false conjunct is the whole set."""
        out, seen, todo = set(), set(), list(roots)
        while todo:
            c = todo.pop()
            if c in seen:
                continue
            seen.add(c)
            op, _, args = self.nodes[c]
            if op == "and":
                todo.extend(args)
            elif op == "false":
                return {c}
            elif op != "true":
                out.add(c)
        return out

    def show(self, c, budget=160):
        parts = []

        def go(c):
            if sum(len(p) for p in parts) > budget:
                parts.append("...")
                return
            op, params, args = self.nodes[c]
            if op == "atom":
                parts.append(params[0])
            elif op == "num":
                parts.append("(_ bv%d %d)" % (params[0], params[1]))
            elif not args:
                parts.append(op)
            else:
                head = (
                    op
                    if not params
                    else "(_ %s %s)" % (op, " ".join(str(p) for p in params))
                )
                parts.append("(" + head)
                for a in args:
                    parts.append(" ")
                    go(a)
                parts.append(")")

        go(c)
        s = "".join(parts)
        return s if len(s) <= budget + 20 else s[:budget] + "..."


# --------------------------------------------------------------------------
# SMT-LIB reader: the dumps (z3's printer, as sea-vc --smt2 writes them)
# --------------------------------------------------------------------------

_TOK = re.compile(r'\s+|;[^\n]*|\(|\)|\|[^|]*\||"(?:[^"]|"")*"|[^\s()|";]+')


class Quoted(str):
    """A |quoted| symbol: never a literal or keyword."""


def sexprs(text, kind):
    stack = [[]]
    pos = 0
    for m in _TOK.finditer(text):
        if m.start() != pos:
            raise Reject(kind, "unreadable text at offset %d" % pos)
        pos = m.end()
        t = m.group()
        if t[0].isspace() or t[0] == ";":
            continue
        if t == "(":
            stack.append([])
        elif t == ")":
            if len(stack) == 1:
                raise Reject(kind, "unbalanced ')' at offset %d" % m.start())
            done = stack.pop()
            stack[-1].append(done)
        elif t[0] == "|":
            stack[-1].append(Quoted(t[1:-1]))
        else:
            stack[-1].append(t)
    if pos != len(text):
        raise Reject(kind, "unreadable text at offset %d" % pos)
    if len(stack) != 1:
        raise Reject(kind, "unbalanced '('")
    return stack[0]


def sort_key(s):
    """The log's spelling of a dump sort: bool, bv<w>, other."""
    if s == "bool" or (isinstance(s, str) and s.startswith("bv")):
        return s
    return "other"


class Dump:
    """The asserted formulas of a dump, as canonical terms."""

    def __init__(self, canon, text, kind):
        self.canon = canon
        self.kind = kind
        self.decls = {}  # name -> sort
        self.env = {}  # let / define-fun names -> (cid, sort)
        self.asserts = []
        for cmd in sexprs(text, kind):
            self.command(cmd)

    def err(self, msg):
        raise Reject(self.kind, msg)

    def sort(self, s):
        if s == "Bool":
            return "bool"
        if (
            isinstance(s, list)
            and len(s) == 3
            and s[0] == "_"
            and s[1] == "BitVec"
            and s[2].isdigit()
            and int(s[2]) > 0
        ):
            return "bv" + s[2]
        if isinstance(s, list) and len(s) == 3 and s[0] == "Array":
            return ("array", self.sort(s[1]), self.sort(s[2]))
        self.err("unsupported sort %s" % show_sexpr(s))

    def command(self, c):
        if not isinstance(c, list) or not c or not isinstance(c[0], str):
            self.err("not a command: %s" % show_sexpr(c))
        h = c[0]
        if h in ("set-logic", "set-info", "set-option", "check-sat", "exit"):
            return
        if h in ("declare-fun", "declare-const"):
            if h == "declare-fun" and (len(c) != 4 or c[2] != []):
                self.err(
                    "declare-fun with arguments is not supported: %s" % show_sexpr(c)
                )
            name = c[1]
            if name in self.decls:
                self.err("symbol %s declared twice" % name)
            self.decls[name] = self.sort(c[-1])
            return
        if h == "define-fun":
            if len(c) != 5 or c[2] != []:
                self.err(
                    "define-fun with arguments is not supported: %s"
                    % show_sexpr(c)[:120]
                )
            self.env[c[1]] = self.term(c[4])
            return
        if h == "assert":
            if len(c) != 2:
                self.err("malformed assert")
            cid, s = self.term(c[1])
            if s != "bool":
                self.err("assert of a non-Boolean term")
            self.asserts.append(cid)
            return
        self.err("unsupported command %s" % h)

    def term(self, t):
        canon = self.canon
        if isinstance(t, str):
            if not isinstance(t, Quoted):
                if t in ("true", "false"):
                    return canon.mk(t, (), ()), "bool"
                if t.startswith("#x"):
                    if not re.fullmatch(r"[0-9a-fA-F]+", t[2:]):
                        self.err("bad numeral %s" % t)
                    return self.num(int(t[2:], 16), 4 * (len(t) - 2))
                if t.startswith("#b"):
                    if not re.fullmatch(r"[01]+", t[2:]):
                        self.err("bad numeral %s" % t)
                    return self.num(int(t[2:], 2), len(t) - 2)
            if t in self.env:
                return self.env[t]
            if t in self.decls:
                s = self.decls[t]
                return canon.mk("atom", (str(t), sort_key(s)), ()), s
            self.err("unknown symbol %s" % t)
        if not t:
            self.err("empty application")
        h = t[0]
        if h == "let" and not isinstance(h, Quoted):
            if len(t) != 3 or not isinstance(t[1], list):
                self.err("malformed let")
            vals = []
            for b in t[1]:
                if not isinstance(b, list) or len(b) != 2:
                    self.err("malformed let binding")
                vals.append((b[0], self.term(b[1])))
            saved = [(n, self.env.get(n)) for n, _ in vals]
            for n, v in vals:
                self.env[n] = v
            try:
                return self.term(t[2])
            finally:
                for n, old in reversed(saved):
                    if old is None:
                        self.env.pop(n, None)
                    else:
                        self.env[n] = old
        if isinstance(h, list):
            if not (h and h[0] == "_"):
                self.err("unsupported head %s" % show_sexpr(h))
            args = [self.term(a) for a in t[1:]]
            return self.indexed(h, args)
        if (
            isinstance(h, str)
            and h == "_"
            and len(t) == 3
            and t[1].startswith("bv")
            and t[1][2:].isdigit()
            and t[2].isdigit()
        ):
            return self.num(int(t[1][2:]), int(t[2]))
        if h in self.decls or h in self.env:
            self.err("application of a declared symbol %s is not supported" % h)
        args = [self.term(a) for a in t[1:]]
        return self.app(str(h), args)

    def num(self, v, w):
        if w <= 0:
            self.err("numeral of width 0")
        return self.canon.mk("num", (v % (1 << w), w), ()), "bv%d" % w

    def indexed(self, h, args):
        name = h[1]
        try:
            idx = [int(x) for x in h[2:]]
        except ValueError:
            self.err("unsupported indexed operator %s" % show_sexpr(h))
        if len(args) != 1:
            self.err("%s with %d arguments" % (show_sexpr(h), len(args)))
        ((a, s),) = args
        w = width(s) if isinstance(s, str) else None
        if name == "extract" and len(idx) == 2:
            hi, lo = idx
            if w is None or not (lo <= hi < w):
                self.err("ill-sorted %s" % show_sexpr(h))
            return self.canon.mk("extract", (hi, lo), [a]), "bv%d" % (hi - lo + 1)
        if name in ("zero_extend", "sign_extend") and len(idx) == 1:
            if w is None:
                self.err("cannot infer the width under %s" % show_sexpr(h))
            target = w + idx[0]
            return self.canon.mk(name, (target,), [a]), "bv%d" % target
        self.err("unsupported indexed operator %s" % show_sexpr(h))

    def app(self, h, args):
        ids = [a for a, _ in args]
        sorts = [s for _, s in args]
        if h == "select" and len(args) == 2:
            s = sorts[0]
            r = s[2] if isinstance(s, tuple) else "?"
            return self.canon.mk("opaque:select", (), ids), r
        if h == "store" and len(args) == 3:
            return self.canon.mk("opaque:store", (), ids), sorts[0]
        info = OPS.get(h)
        if info is None or info[2] == "leaf":
            # a foreign operator: a function symbol of that name; it matches
            # a log node of the same opaque name only
            return self.canon.mk("opaque:" + h, (), ids), "?"
        lo, hi, shape = info
        if len(args) < lo or (hi is not None and len(args) > hi):
            self.err("%s with %d arguments" % (h, len(args)))
        if shape in ("bool", "eq", "cmp"):
            return self.canon.mk(h, (), ids), "bool"
        if shape == "ite":
            return self.canon.mk(h, (), ids), sorts[1]
        if shape == "bv":
            s = next((x for x in sorts if isinstance(x, str) and width(x)), "?")
            return self.canon.mk(h, (), ids), s
        if shape == "concat":
            ws = [width(x) if isinstance(x, str) else None for x in sorts]
            if None in ws:
                self.err("cannot infer the width of a concat")
            return self.canon.mk(h, (), ids), "bv%d" % sum(ws)
        self.err("unsupported operator %s" % h)


def show_sexpr(s):
    if isinstance(s, list):
        return "(" + " ".join(show_sexpr(x) for x in s) + ")"
    return "|%s|" % s if isinstance(s, Quoted) else str(s)


# --------------------------------------------------------------------------
# The checker
# --------------------------------------------------------------------------


class Checker:
    def __init__(self, allow_unchecked=()):
        # nodes (by log id), immutable as defined by d
        self.op, self.sort, self.param, self.dargs, self.dline = {}, {}, {}, {}, {}
        self.killed = {}  # id -> line of its x
        # current structure (patches derived from e and merges)
        self.cur = {}  # id -> list of current args (live nodes)
        self.users = {}  # id -> {user: [slots]} (live users)
        # union-find + congruence closure over the d structure
        self.parent, self.size, self.uses, self.const = {}, {}, {}, {}
        self.csort = {}  # class root -> its known sort (bool / bv<w>), or None
        self.sigtab = {}
        self.facts = {}  # fact id -> line
        self.value_memo = {}
        self.allow = set(allow_unchecked)
        self.n = {"d": 0, "e": 0, "x": 0, "merges": 0, "patches": 0}
        self.by_class = {}
        self.unchecked = {}
        self.query = None  # the q step
        self.step = None

    # ---- union-find and congruence -------------------------------------
    def find(self, a):
        p = self.parent
        r = a
        while p[r] != r:
            r = p[r]
        while p[a] != r:
            p[a], a = r, p[a]
        return r

    def head(self, n):
        """The operator part of a node's signature."""
        op, s, prm = self.op[n], self.sort[n], self.param[n]
        if op == "atom":
            return ("atom", prm, s)
        if op == "num":
            w = width(s)
            return ("num", prm % (1 << w), w)
        if op == "iff":
            return ("=",)
        if op in ("extract", "zero_extend", "sign_extend"):
            return (op, prm)
        return (op,)

    def sig(self, n):
        return (self.head(n),) + tuple(self.find(a) for a in self.dargs[n])

    def congruence_add(self, n):
        self.parent[n] = n
        self.size[n] = 1
        self.uses[n] = []
        self.const[n] = self.literal(n)
        self.csort[n] = self.sort[n] if known(self.sort[n]) else None
        for a in set(self.find(x) for x in self.dargs[n]):
            self.uses[a].append(n)
        s = self.sig(n)
        m = self.sigtab.get(s)
        if m is None:
            self.sigtab[s] = n
        else:
            self.union(n, m)

    def literal(self, n):
        op = self.op[n]
        if op == "num":
            return self.param[n] % (1 << width(self.sort[n]))
        if op in ("true", "false"):
            return op == "true"
        return None

    def union(self, a, b):
        pending = [(a, b)]
        while pending:
            a, b = pending.pop()
            ra, rb = self.find(a), self.find(b)
            if ra == rb:
                continue
            if self.size[ra] > self.size[rb]:
                ra, rb = rb, ra
            moved = self.uses[ra]
            for u in moved:
                s = self.sig(u)
                if self.sigtab.get(s) == u:
                    del self.sigtab[s]
            ca, cb = self.const[ra], self.const[rb]
            if ca is not None and cb is not None and ca != cb:
                raise Reject(
                    "internal",
                    "two distinct constants were "
                    "proved equal (%r, %r): a rule class is unsound" % (ca, cb),
                )
            sa, sb = self.csort[ra], self.csort[rb]
            if sa is not None and sb is not None and sa != sb:
                # an e step checks its sides' sorts; this is congruence
                # through foreign operators whose d steps disagree on a sort
                self.fail(
                    "e.sort",
                    "nodes %d (%s) and %d (%s) are equal by the log but of "
                    "different sorts" % (a, sa, b, sb),
                )
            self.parent[ra] = rb
            self.size[rb] += self.size[ra]
            if cb is None:
                self.const[rb] = ca
            if sb is None:
                self.csort[rb] = sa
            for u in moved:
                s = self.sig(u)
                m = self.sigtab.get(s)
                if m is None:
                    self.sigtab[s] = u
                elif self.find(m) != self.find(u):
                    pending.append((u, m))
            self.uses[rb].extend(moved)
            self.uses[ra] = []

    # ---- current structure ----------------------------------------------
    def patch(self, a, b):
        """Every current use of a becomes a use of b (a ~ b is proved)."""
        ua = self.users[a]
        self.users[a] = {}
        ub = self.users[b]
        for u, slots in ua.items():
            for i in slots:
                self.cur[u][i] = b
            self.n["patches"] += len(slots)
            ub.setdefault(u, []).extend(slots)

    # ---- steps ------------------------------------------------------------
    def fail(self, kind, msg, detail=()):
        s = self.step
        where = "line %d %s" % (s.line, s.name().strip()) if s else "end"
        raise Reject(kind, "%s: %s" % (where, msg), detail)

    def live(self, n, kind, role):
        if n not in self.op:
            self.fail(kind, "%s %d is not defined" % (role, n))
        if n in self.killed:
            self.fail(kind, "%s %d was killed at line %d" % (role, n, self.killed[n]))

    def run(self, steps):
        for s in steps:
            self.step = s
            if self.query is not None:
                self.fail("log.order", "a step after q (line %d)" % self.query.line)
            getattr(self, "do_" + s.kind)(s)
        self.step = None
        if self.query is None:
            raise Reject("log.order", "the log has no q step: it claims nothing")

    def do_d(self, s):
        n = s.id
        if n in self.op:
            self.fail(
                "d.redefined",
                "node %d is already defined at line %d" % (n, self.dline[n]),
            )
        op = s.op
        if s.opaque:
            op = "opaque:" + op
        elif op not in OPS:
            self.fail("d.arity", "unknown operator %r" % op)
        else:
            lo, hi, _ = OPS[op]
            if len(s.args) < lo or (hi is not None and len(s.args) > hi):
                self.fail("d.arity", "%s with %d arguments" % (op, len(s.args)))
        for a in s.args:
            self.live(a, "d.dead-arg", "argument")
        self.check_sort(s, op)
        self.op[n], self.sort[n] = op, s.sort
        self.param[n] = {"atom": s.text, "num": s.val, "extract": (s.hi, s.lo)}.get(op)
        if op in ("zero_extend", "sign_extend"):
            self.param[n] = width(s.sort)
        self.dargs[n] = s.args
        self.dline[n] = s.line
        self.cur[n] = list(s.args)
        self.users[n] = {}
        for i, a in enumerate(s.args):
            self.users[a].setdefault(n, []).append(i)
        self.congruence_add(n)
        self.n["d"] += 1

    def check_sort(self, s, op):
        srt = s.sort
        args = [self.sort[a] for a in s.args]

        def bad(why):
            self.fail(
                "d.sort",
                "%s of sort %s: %s (arguments: %s)"
                % (op, srt, why, " ".join(args) or "none"),
            )

        if not (srt in ("bool", "other", "?") or width(srt)):
            bad("not a sort")
        if op.startswith("opaque:"):
            return
        if srt == "?" and op != "atom":
            bad("only atoms and foreign operators may have the unknown sort ?")
        shape = OPS[op][2]
        ws = [width(a) for a in args]
        if op == "num":
            if width(srt) is None:
                bad("a numeral needs a bit-vector sort")
        elif op in ("true", "false") or shape in ("bool", "eq", "cmp"):
            if srt != "bool":
                bad("the sort is bool")
            if shape == "bool" and any(known(a) and a != "bool" for a in args):
                bad("arguments must be bool")
            if (
                shape in ("eq",)
                and known(args[0])
                and known(args[1])
                and args[0] != args[1]
            ):
                bad("arguments of different sorts")
            if shape == "cmp" and (
                any(known(a) and width(a) is None for a in args)
                or len(set(w for w in ws if w)) > 1
            ):
                bad("arguments must be bit-vectors of one width")
        elif shape == "ite":
            if known(args[0]) and args[0] != "bool":
                bad("the condition must be bool")
            for a in args[1:]:
                if known(a) and known(srt) and a != srt:
                    bad("a branch differs from the sort")
        elif shape == "bv":
            w = width(srt)
            if w is None or any(known(a) and x != w for a, x in zip(args, ws)):
                bad("arguments and result must be bit-vectors of one width")
        # an argument of unknown sort (a foreign operator's) passes; the
        # result's own sort is still checked
        elif shape == "concat":
            if (
                any(known(a) and w is None for a, w in zip(args, ws))
                or width(srt) is None
                or (None not in ws and width(srt) != sum(ws))
            ):
                bad("the width must be the sum of the argument widths")
        elif shape == "extract":
            w = ws[0]
            if (
                (known(args[0]) and w is None)
                or s.lo > s.hi
                or (w is not None and s.hi >= w)
                or width(srt) != s.hi - s.lo + 1
            ):
                bad("needs lo <= hi < width and the width hi - lo + 1")
        elif shape == "ext":
            w, t = ws[0], width(srt)
            if (known(args[0]) and w is None) or t is None or (w is not None and t < w):
                bad("needs an argument width at most the result width")

    def do_e(self, s):
        self.live(s.a, "e.dead", "a")
        self.live(s.b, "e.dead", "b")
        if s.id in self.facts:
            self.fail(
                "e.fact",
                "fact %d is already stated at line %d" % (s.id, self.facts[s.id]),
            )
        for h in s.hints:
            if h not in self.facts:
                self.fail("e.fact", "hint %d is not an earlier fact" % h)
        sa, sb = self.sort[s.a], self.sort[s.b]
        if known(sa) and known(sb) and sa != sb:
            self.fail("e.sort", "a %d is %s, b %d is %s" % (s.a, sa, s.b, sb))
        cls, param = rule_class(s)
        check = RULE_CLASSES.get(cls, "unknown")
        if check is None or check == "unknown":
            if s.rule not in self.allow:
                if check == "unknown":
                    self.fail(
                        "e.rule-unknown",
                        "rule %s has no rule class "
                        "(--allow-unchecked %s trusts it)" % (s.rule, s.rule),
                    )
                self.fail(
                    "e.rule-unimplemented",
                    "rule %s: class %s is not implemented yet" % (s.rule, cls),
                )
            self.unchecked[s.rule] = self.unchecked.get(s.rule, 0) + 1
        else:
            why = check(self, s, param)
            if why:
                self.fail(
                    "e." + cls, "rule %s [%s]: %s" % (s.rule, cls, why[0]), why[1:]
                )
            self.by_class[cls] = self.by_class.get(cls, 0) + 1
        self.facts[s.id] = s.line
        self.union(s.a, s.b)
        self.patch(s.a, s.b)
        self.n["e"] += 1

    def do_x(self, s):
        n, v = s.id, s.into
        self.live(n, "x.dead", "node")
        if v is not None:
            # a merge: n and its survivor v are equal by the log (congruence
            # and the facts so far); n's current uses move to v
            self.live(v, "x.dead", "survivor")
            if v == n:
                self.fail("x.merge", "node %d is merged into itself" % n)
            if self.find(n) != self.find(v):
                self.fail(
                    "x.merge",
                    "node %d and its survivor %d are not equal by the log" % (n, v),
                    [
                        "current structure of %d: %s %s" % (m, self.op[m], self.cur[m])
                        for m in (n, v)
                    ],
                )
            self.patch(n, v)
            self.n["merges"] += 1
        elif self.users[n]:
            users = sorted(self.users[n])
            self.fail(
                "x.used",
                "node %d is used (by %s) and the x names no survivor"
                % (n, ", ".join(map(str, users[:5]))),
            )
        for a in set(self.cur[n]):
            self.users[a].pop(n, None)
        self.killed[n] = s.line
        self.n["x"] += 1

    def do_q(self, s):
        if len(s.ins) != len(s.outs):
            self.fail(
                "q.shape", "%d input roots, %d output roots" % (len(s.ins), len(s.outs))
            )
        for n in s.ins:
            if n not in self.op:
                self.fail("q.shape", "input root %d is not defined" % n)
        for n in s.outs:
            self.live(n, "q.dead", "output root")
        for i, (a, b) in enumerate(zip(s.ins, s.outs)):
            if self.find(a) != self.find(b):
                self.fail(
                    "q.class",
                    "root %d: input %d and output %d are "
                    "not equal by the log" % (i, a, b),
                )
        self.query = s

    # ---- evaluation ---------------------------------------------------------
    def value(self, n):
        """The constant n denotes (bool or natural), or None."""
        memo = self.value_memo
        stack = [n]
        while stack:
            m = stack[-1]
            if m in memo:
                stack.pop()
                continue
            c = self.const[self.find(m)]
            if c is not None:
                memo[m] = c
                stack.pop()
                continue
            op, args = self.op[m], self.dargs[m]
            if op == "ite":
                c = memo.get(args[0], self.const[self.find(args[0])])
                if c is None:
                    if self.blocked(args[0]):
                        return None
                    stack.append(args[0])
                    continue
                pick = args[1] if c else args[2]
                if pick in memo:
                    memo[m] = memo[pick]
                    stack.pop()
                elif self.blocked(pick):
                    return None
                else:
                    stack.append(pick)
                continue
            if not args or op.startswith("opaque:") or op not in OPS:
                return None
            todo = [a for a in args if a not in memo]
            if todo:
                # the d structure is acyclic (arguments are defined
                # earlier), so the walk ends
                if any(self.blocked(a) for a in todo):
                    return None
                stack.extend(todo)
                continue
            w = width(self.sort[m])
            ws = [width(self.sort[a]) for a in args]
            if (self.sort[m] != "bool" and w is None) or None in [
                x for x, a in zip(ws, args) if self.sort[a] != "bool"
            ]:
                return None
            v = eval_op(op, w, [memo[a] for a in args], ws, self.param[m])
            if v is None:
                return None
            memo[m] = v
            stack.pop()
        return memo[n]

    def blocked(self, n):
        """n is a leaf without a value: evaluation stops there."""
        return not self.dargs[n] and self.const[self.find(n)] is None

    def describe(self, n):
        return "node %d (%s %s)" % (n, self.op[n], self.sort[n])


def rule_class(s):
    """The rule class of an e step and its parameter: the step's own class
    field, else the label's first dot-separated component (`ac(bvadd)`
    gives ac and bvadd), else the table of labels."""
    label = s.cls or s.rule.split(".")[0]
    m = re.fullmatch(r"([a-z]+)(?:\(([^()]*)\))?", label)
    if m and m.group(1) in RULE_CLASSES:
        return m.group(1), m.group(2)
    return RULE_TABLE.get(s.rule, (None, None))


def check_cong(chk, s, param):
    """a = b already follows by congruence and transitivity."""
    if chk.find(s.a) == chk.find(s.b):
        return None
    a, b = s.a, s.b
    why = ["%s and %s are in different classes" % (chk.describe(a), chk.describe(b))]
    if chk.head(a) != chk.head(b) or len(chk.dargs[a]) != len(chk.dargs[b]):
        return ["the operators differ (%s vs %s)" % (chk.op[a], chk.op[b])] + why
    for i, (x, y) in enumerate(zip(chk.dargs[a], chk.dargs[b])):
        if chk.find(x) != chk.find(y):
            return ["argument %d differs: %d vs %d are not equal" % (i, x, y)] + why
    return why


def check_eval(chk, s, param):
    """Both sides evaluate to one constant (SMT-LIB semantics; numerals are
    their value mod 2^w, so -1 and 255 are one bv8 value)."""
    va, vb = chk.value(s.a), chk.value(s.b)
    if va is None or vb is None:
        side = s.a if va is None else s.b
        return ["%s has no constant value (not ground)" % chk.describe(side)]
    if va != vb:
        return [
            "a = %s evaluates to %r, b = %s to %r"
            % (chk.describe(s.a), va, chk.describe(s.b), vb)
        ]
    return None


# The rule classes (docs/design/Arena.md, "Rule classes"): name -> check, or
# None for a class not implemented yet. A check takes (checker, step,
# parameter) and returns None (the fact holds) or a list of strings (what
# differed, then detail lines). It reads the checker's state only (find,
# value, the d structure); it never changes it.
RULE_CLASSES = {
    "cong": check_cong,
    "eval": check_eval,
    "ac": None,  # P3: ac(op): equal as multisets of argument classes
    "lin": None,  # P3: equal linear forms mod 2^w
    "slice": None,  # P3: equal extract / concat / extension segment lists
    "bool": None,  # P3: equal small truth tables
}
# Labels that do not start with a class name -> (class, parameter); P3
# fills it for the rewriter's rule names.
RULE_TABLE = {}


# --------------------------------------------------------------------------
# Binding: the log's roots against the dumps
# --------------------------------------------------------------------------


def raw_dag(chk, raw, roots, args_of, nary):
    """The terms of roots (through args_of: d or current arguments) as the
    solver holds them: interned in raw (hash-consed modulo the presentation
    identities, as z3's terms are), with the chains ExprToZ writes for
    concat and, unless nary, for n-ary bit-vector operators. Each log node is
    visited once."""
    memo = {}
    stack = list(roots)
    open_ = set()  # nodes whose arguments are being visited
    while stack:
        m = stack[-1]
        if m in memo:
            stack.pop()
            continue
        args = args_of(m)
        todo = [a for a in args if a not in memo]
        if todo:
            if m in open_:
                raise Reject(
                    "q.cycle",
                    "node %d contains itself through its current arguments" % m,
                )
            open_.add(m)
            stack.extend(todo)
            continue
        stack.pop()
        open_.discard(m)
        op, srt, prm = chk.op[m], chk.sort[m], chk.param[m]
        kids = [memo[a] for a in args]
        if op == "atom":
            memo[m] = raw.mk("atom", (prm, srt), ())
        elif op == "num":
            w = width(srt)
            memo[m] = raw.mk("num", (prm % (1 << w), w), ())
        elif op == "extract":
            memo[m] = raw.mk(op, prm, kids)
        elif op in ("zero_extend", "sign_extend"):
            memo[m] = raw.mk(op, (prm,), kids)
        elif len(kids) > 2 and (op == "concat" or (op in NARY_BV and not nary)):
            c = kids[-1]
            for k in reversed(kids[:-1]):
                c = raw.mk(op, (), [k, c])
            memo[m] = c
        else:
            memo[m] = raw.mk(op, (), kids)
    return [memo[r] for r in roots]


def printed_terms(raw, roots, canon):
    """The terms z3's printer writes for the conjunction of roots (raw ids),
    interned in canon. The printed term is ExprOpBool's land of the roots:
    true dropped, a false root is the whole term, two equal roots are one,
    otherwise one root or the `and` of all. Its sharing is counted in raw
    (an argument occurrence per parent, each parent once). An argument of an
    associative operator is written into its parent's argument list when it
    has the same operator and occurs once (z3's pp.flat_assoc, shared_occs);
    every other node is a term of its own. A spliced node has one parent, so
    the walk is linear in the size of raw."""
    top = [r for r in roots if raw.nodes[r][0] != "true"]
    if any(raw.nodes[r][0] == "false" for r in top):
        top = [next(r for r in top if raw.nodes[r][0] == "false")]
    elif len(top) == 2 and top[0] == top[1]:
        top = top[:1]
    occ = {}
    parent_op = {}
    for r in top:
        occ[r] = occ.get(r, 0) + (1 if len(top) > 1 else 0)
        parent_op[r] = "and" if len(top) > 1 else None
    seen = set()
    todo = list(top)
    while todo:
        c = todo.pop()
        if c in seen:
            continue
        seen.add(c)
        op, _, args = raw.nodes[c]
        for a in args:
            occ[a] = occ.get(a, 0) + 1
            parent_op[a] = op
            todo.append(a)

    def spliced(a):
        op = raw.nodes[a][0]
        return op in ASSOC and occ[a] == 1 and parent_op[a] == op

    final = {}
    for c in range(len(raw.nodes)):  # ids grow along edges: arguments first
        if c not in seen or spliced(c):
            continue
        op, params, args = raw.nodes[c]
        out, st = [], list(reversed(args))
        while st:
            a = st.pop()
            if spliced(a):
                st.extend(reversed(raw.nodes[a][2]))
            else:
                out.append(final[a])
        final[c] = canon.mk(op, params, out)
    out, st = [], list(reversed(top))
    while st:
        a = st.pop()
        if spliced(a):
            st.extend(reversed(raw.nodes[a][2]))
        else:
            out.append(final[a])
    return out


def bind(chk, canon, dump, roots, args_of, kind, side, nary):
    for i, r in enumerate(roots):
        if chk.sort[r] != "bool":
            raise Reject(
                "q.not-bool",
                "%s root %d (node %d) is %s, not an "
                "assertion" % (side, i, r, chk.sort[r]),
            )
    raw = Canon()
    terms = printed_terms(raw, raw_dag(chk, raw, roots, args_of, nary), canon)
    mine = canon.conjuncts(terms)
    theirs = canon.conjuncts(dump.asserts)
    if mine == theirs:
        return
    detail = []
    for c in sorted(mine - theirs)[:3]:
        detail.append("only in the log: " + canon.show(c))
    for c in sorted(theirs - mine)[:3]:
        detail.append("only in the dump: " + canon.show(c))
    raise Reject(
        kind,
        "the %s roots of q are not the %s query (%d "
        "conjuncts in the log, %d in the dump, %d in common)"
        % (side, side, len(mine), len(theirs), len(mine & theirs)),
        detail,
    )


def check(args):
    chk = Checker(args.allow_unchecked)
    with open(args.log) as f:
        chk.run(read_json_log(f))
    q = chk.query
    bound = None
    if not args.unbound:
        canon = Canon()
        with open(args.input) as f:
            din = Dump(canon, f.read(), "input.parse")
        with open(args.output) as f:
            doubt = Dump(canon, f.read(), "output.parse")
        chk.step = q
        try:
            nary = args.nary_sums
            bind(
                chk,
                canon,
                din,
                q.ins,
                lambda m: chk.dargs[m],
                "q.bind-in",
                "input",
                nary,
            )
            bind(
                chk,
                canon,
                doubt,
                q.outs,
                lambda m: chk.cur[m],
                "q.bind-out",
                "output",
                nary,
            )
        except Reject as r:
            if r.kind.startswith("q."):
                chk.fail(r.kind, r.msg, r.detail)
            raise
        bound = (args.input, args.output)
    return chk, bound


def main(argv=None):
    ap = argparse.ArgumentParser(
        description="Forward checker of arena certificate logs (--agent: the guide)."
    )
    ap.add_argument("log", nargs="?")
    ap.add_argument("--input", help="the input query (SMT-LIB dump)")
    ap.add_argument("--output", help="the output query (SMT-LIB dump)")
    ap.add_argument(
        "--unbound", action="store_true", help="check the log alone (verdict partial)"
    )
    ap.add_argument(
        "--allow-unchecked",
        action="append",
        default=[],
        metavar="RULE",
        help="trust e steps with this label "
        "when no rule class checks them (repeatable)",
    )
    ap.add_argument(
        "--nary-sums",
        action="store_true",
        help="the dumps were written with sea-vc --solver-nary-sums",
    )
    ap.add_argument("--agent", action="store_true")
    a = ap.parse_args(argv)
    if a.agent:
        print(AGENT, end="")
        return 0
    if not a.log or (not a.unbound and not (a.input and a.output)):
        ap.print_usage(sys.stderr)
        print(
            "arena-check: a log and --input / --output (or --unbound)", file=sys.stderr
        )
        return 2
    try:
        chk, bound = check(a)
    except OSError as e:
        print("arena-check: %s" % e, file=sys.stderr)
        return 2
    except Reject as r:
        print("error: [%s] %s" % (r.kind, r.msg))
        for d in r.detail:
            print("detail: %s" % d)
        print("verdict: rejected")
        return 1
    n = chk.n
    print(
        "steps: d=%d e=%d x=%d merges=%d patches=%d"
        % (n["d"], n["e"], n["x"], n["merges"], n["patches"])
    )
    for c in sorted(chk.by_class):
        print("rule.%s: %d" % (c, chk.by_class[c]))
    nun = sum(chk.unchecked.values())
    print(
        "unchecked: %d%s"
        % (nun, "".join(" %s=%d" % kv for kv in sorted(chk.unchecked.items())))
    )
    if bound:
        print("bound: input=%s output=%s" % bound)
        print("claim: input <=> output")
    else:
        print("bound: no")
    print("verdict: %s" % ("ok" if bound and not nun else "partial"))
    return 0


def run_with_stack(fn):
    """Runs fn in a thread with a large stack (the SMT-LIB reader recurses
    on term depth). Its exit status: fn's result; argparse's own (2 for a
    usage error, 0 for -h); 1 for any other exception, reported as an
    internal error (a checker bug or exhausted resources: never an ok)."""
    sys.setrecursionlimit(1 << 20)
    threading.stack_size(512 << 20)
    box = []

    def body():
        try:
            box.append(fn())
        except SystemExit as e:
            box.append(e.code if isinstance(e.code, int) else 2)
        except BaseException as e:  # noqa: B036 (MemoryError, RecursionError)
            sys.stdout.flush()
            print("error: [internal] %s: %s" % (type(e).__name__, e))
            print("verdict: rejected")
            box.append(1)

    t = threading.Thread(target=body)
    t.start()
    t.join()
    return box[0] if box else 1


if __name__ == "__main__":
    sys.exit(run_with_stack(main))
