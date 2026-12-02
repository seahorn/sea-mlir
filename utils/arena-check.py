#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""arena-check: the forward checker of arena certificate logs.

Replays the log of an arena rewrite (docs/design/Arena.md, "Arena core",
"Log format") against the input and output queries, which it reads itself
from their term files (docs/design/ArenaFormat.md) or, the legacy binding,
from their SMT-LIB dumps. Trusted: this file only (the log reader, the
union-find with congruence closure, the rule classes, the term reader and
binding, and for the legacy binding the SMT-LIB reader and the presentation
canonicalizer). The arena, its import and export, its rules
and heuristics are not trusted. Algorithm and trust base:
docs/design/Arena.md, "Forward checker". Run with --agent for the guide.
"""

import argparse
import hashlib
import json
import re
import sys
import threading

AGENT = """arena-check.py agent guide (plain, terse)

WHAT: checks the certificate log of an arena rewrite: every d / e / f / x /
q step in order, then that the log's claim (each input root equals its output
root) binds the input query to the output query, both read from their term
files (docs/design/ArenaFormat.md; files whose first line is `sea-terms 1`)
or, the legacy binding, from their SMT-LIB dumps (as sea-vc --smt2 prints
them). A failed step names its log line, the step, the rule and what
differed.

WHY: the arena and its rules are not trusted; this checker is. An ok verdict
says: the output file is equivalent to the input file (the same
interpretations of the free symbols and foreign functions satisfy them).

BINDINGS:
  terms  the input file's roots are, in order and as trees, the d structure
         of q.in; the output file's roots the current structure of q.out
         (ids and sharing ignored; numerals by value; a foreign app's
         result sort is part of its function symbol). The files fix the
         sort of every foreign node and atom of the log: ? becomes the
         files' sort of its tree (or the one result sort of its symbol),
         another sort is d.sort, and so is a ? the files do not fix.
  smt2   (legacy) conjunctions of canonical terms, modelling z3's printer
  A log whose header has "input" / "input-hash" refers to the input term
  file: it has no d step of the input; --input must be that file (its
  sha256 must match), its node lines are read as the first d steps.

TYPICAL:
  arena-check.py run.log --input run.in.terms --output run.out.terms
  arena-check.py run.log --input in.smt2 --output out.smt2
  arena-check.py run.log --unbound            # the log alone: partial
  arena-check.py run.log ... --allow-unchecked bv.comm   # trust one label
  arena-check.py run.log ... --nary-sums   # dumps of --solver-nary-sums
  arena-check.py run.log ... --rules run.rules.json   # replay rule programs
  sea-rewrite-bench --family=bytes --scale=30 --arena --arena-log=out/b
  sea-rewrite-bench q.smt2 --arena --arena-log=out/q --arena-dumps=terms \
      --arena-log-input-ref
  sea-arena-test emit merge out/m && arena-check.py out/m.log \\
      --input out/m.in.smt2 --output out/m.out.smt2

RULE CLASSES (an e step's class: the rule file's class of its rule id, else
its "class" field, else the label's first dot-separated component; the
label is otherwise untrusted; every class is a sound check on its own):
  cong   a = b already follows by congruence and transitivity
  eval   both sides evaluate to one constant (SMT-LIB, numerals mod 2^w)
  ac(op) equal by associativity, commutativity, unit, zero, idempotence
         (and or bvand bvor), pair cancellation (xor bvxor), x with not x
         (and or) and the fold of numerals; a witness (adv: positions of b's
         terms in a's one-level flattened arguments) must match
  lin    one linear form mod 2^w (bvadd bvsub bvneg, bvmul by a numeral);
         for an equation l = r: b true / false / an equation with the form
         of l - r up to sign; false also by low zero bits
  slice  one segment list (concat, extract, zero_ / sign_extend)
  bool   for an equation l = r: b is its push into the ites of l and r
         (cmp.ite-push: an ite tree over their conditions, each leaf the
         compare of its arms or that compare's decision); else agreement
         under every assignment of Boolean atoms (decision tree, ite of any
         sort, = by class; deeper nodes abstracted, depth 1..6, at most 4096
         assignments per depth)
An e step of an unknown class fails unless its label is given to
--allow-unchecked (then counted and reported).

FACTS (f steps, P3b): a lemma states an atom over bit-vector nodes of one
width: ne(a, b) a != b; diff(a, b, c) a - b = c mod 2^w; range(a, lo, hi).
Its class checks it (lin: the linear difference of a and b decides diff
and ne; range has no class yet), its program replays under --rules
(lindiff is the builtin linear difference; concl.* must be the step's
atom), and later steps cite it in "hints": a program's fact.* reads the
hints in order; the bool class decides a compare of two values by a cited
ne / diff fact. Premises: a program's assume / oblige instructions name a
premise of the rule file over nodes; a replayed step must list exactly the
premises its program used ("assume" / "oblige": [[name, node..]]), and q
must list every premise the steps used (q.premise otherwise); the claim
then holds under them.

RULE PROGRAMS (--rules <file>: the rule file, its hash must be the log
header's "rules"): an e step with a rule id ("rid") is replayed as an
instance of its rule: the program runs in check mode on a's current
structure (pick reads the advice "adv"; search-only instructions are
skipped; mk finds the defined node of that signature (a binary AC
operator in either argument order), it never builds;
result must be b's class), and its node registers must equal "bind". A
builtin's step is checked by its class (and its label). The class runs
too: it is the soundness check of the rule. --no-programs: classes only.
Each program and lemma carries its obligation status (utils/arena-
obligations.py); the checker recomputes the program's obligation hash and
reads a status recorded for another hash as stale. --require-proved
(needs --rules) makes the verdict partial when a step is not replayed or
uses a rule whose status is not smt-bounded: bounded-proved (fixed widths,
arities up to the program's bound), not a proof for every width; the
classes stay the soundness check of every step.

OUTPUT (stdout, `key: value` lines):
  steps: d=<n> e=<n> x=<n> merges=<n> patches=<n> f=<n>
  rule.<class>: <n>                 e steps checked per class
  rule.fact.<class>: <n>            f steps checked per class
  programs: replayed=<n> builtin=<n> unchecked=<n>   (--rules, or rule ids)
  obligations: <status>=<n> ...     (--rules) e / f steps by their rule's
                                    obligation status (builtin: none)
  unproved: <n>                     (--require-proved)
  premises: none | assume:<name>[<nodes>] oblige:<name>[<nodes>] ...
  unchecked: <n> [<label>=<n> ...]  e steps trusted by --allow-unchecked
  binding: terms | smt2             (bound runs)
  bound: input=<file> output=<file> | no
  claim: input <=> output [under the premises]   (bound runs)
  verdict: ok | partial | rejected  partial: unbound, unchecked steps, or
                                    unproved rules (--require-proved)
  error: [<kind>] line <n> <step>: <what differed>     (rejected)
  detail: <text>                    (rejected; optional lines)
Kinds: log.format log.order d.redefined d.arity d.sort d.dead-arg
  d.const-array
  e.dead e.fact e.sort e.rule-unknown e.cong e.eval
  e.ac e.lin e.slice e.bool e.program e.rule-id e.cycle rules.hash rules.format
  f.fact f.dead f.sort f.rule-id f.rule-unknown f.lin f.program q.premise
  x.dead x.merge x.used q.shape q.dead q.class q.bind-in q.bind-out q.not-bool
  q.cycle
  input.parse output.parse (smt2) terms.format log.input-hash (terms)
  internal.

ARRAYS: select, store and every other foreign operator are uninterpreted
(congruence only). A const-array node (Expr's CONST_ARRAY: a domain sort
atom bv(N), then the value) is the foreign operator const-array indexed by
its domain, and binds to ((as const (Array (_ BitVec N) R)) v) of a dump;
another first argument fails d.const-array.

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
    e: id (fact), a, b, rule, hints (tuple of fact ids), cls (optional class),
       rid (rule file index), bind (node registers), adv (advice tape), the
       last three present for a rule program's firing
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
        "rid",
        "bind",
        "adv",
        "atom",
        "ints",
        "premises",
        "src",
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


def _premises(o, lineno):
    """The premise uses of a step: a set of (kind, name, node ids)."""
    out = set()
    for kind in ("assume", "oblige"):
        v = o.get(kind, [])
        if not isinstance(v, list) or not all(
            isinstance(u, list)
            and u
            and isinstance(u[0], str)
            and all(isinstance(x, int) and not isinstance(x, bool) for x in u[1:])
            for u in v
        ):
            raise Reject(
                "log.format",
                "line %d: field %r is not a list of [name, node..]" % (lineno, kind),
            )
        out.update((kind, u[0], tuple(u[1:])) for u in v)
    return out


ATOMS = {"ne": (2, 0), "diff": (2, 1), "range": (1, 2)}  # nodes, ints


def _program_fields(s, o, lineno):
    if isinstance(o.get("class"), str):
        s.cls = o["class"]
    if "rid" in o:
        s.rid = _int(o, "rid", lineno)
    if "bind" in o:
        s.bind = _ids(o, "bind", lineno)
    if "adv" in o:
        v = o.get("adv")
        if not isinstance(v, list) or not all(
            isinstance(x, int) and not isinstance(x, bool) for x in v
        ):
            raise Reject(
                "log.format",
                "line %d: field 'adv' is not a list of ints" % lineno,
            )
        s.adv = tuple(v)
    s.premises = _premises(o, lineno)


_BVSORT = re.compile(r"bv[1-9][0-9]*")


def read_json_log(f, meta=None):
    """Steps of a JSON-lines log (the header is checked, not yielded; its
    rule-file hash goes to meta["rules"] if meta is a dict)."""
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
            ref = [o.get(k) for k in ("input", "input-hash")]
            if ref != [None, None] and not all(isinstance(v, str) for v in ref):
                raise Reject(
                    "log.format",
                    "line %d: input and input-hash are a pair of strings" % lineno,
                )
            if meta is not None:
                for k in ("rules", "input", "input-hash"):
                    if isinstance(o.get(k), str):
                        meta[k] = o[k]
            continue
        if t == "f":
            s = Step(t, lineno)
            s.id = _int(o, "id", lineno)
            s.atom = o.get("atom")
            if s.atom not in ATOMS:
                raise Reject("log.format", "line %d: f with an unknown atom" % lineno)
            s.args = _ids(o, "args", lineno)
            v = o.get("ints")
            try:
                if not isinstance(v, list) or any(isinstance(x, bool) for x in v):
                    raise TypeError
                s.ints = tuple(int(x) for x in v)
            except (TypeError, ValueError):
                raise Reject(
                    "log.format", "line %d: f ints are not decimals" % lineno
                ) from None
            if (len(s.args), len(s.ints)) != ATOMS[s.atom]:
                raise Reject(
                    "log.format",
                    "line %d: %s takes %d nodes and %d ints"
                    % ((lineno, s.atom) + ATOMS[s.atom]),
                )
            s.rule = o.get("rule")
            if not isinstance(s.rule, str):
                raise Reject("log.format", "line %d: f without rule" % lineno)
            s.hints = _ids(o, "hints", lineno)
            _program_fields(s, o, lineno)
            yield s
            continue
        s = Step(t, lineno)
        if t == "d":
            s.id = _int(o, "id", lineno)
            s.op = o.get("op")
            s.sort = o.get("sort")
            if not isinstance(s.op, str) or not isinstance(s.sort, str):
                raise Reject("log.format", "line %d: d needs op and sort" % lineno)
            if s.sort.startswith("bv") and not _BVSORT.fullmatch(s.sort):
                raise Reject(
                    "log.format",
                    "line %d: d sort %r is not canonical (bv<w>, w a natural "
                    "without leading zeros)" % (lineno, s.sort),
                )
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
            _program_fields(s, o, lineno)
        elif t == "x":
            s.id = _int(o, "id", lineno)
            if "into" in o:
                s.into = _int(o, "into", lineno)
        elif t == "q":
            s.ins, s.outs = _ids(o, "in", lineno), _ids(o, "out", lineno)
            s.premises = _premises(o, lineno)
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


# Expr's CONST_ARRAY, a foreign operator of the log indexed by its domain
# (Checker.const_array_domain, Dump.const_array)
CONST_ARRAY = "opaque:const-array"


def width(sort):
    """The width of a bit-vector sort string (bv<w>), else None."""
    if sort.startswith("bv") and sort[2:].isdigit() and int(sort[2:]) > 0:
        return int(sort[2:])
    return None


def known(sort):
    """A sort, not the log's unknown ?: bool, bv<w> or other (the one sort of
    every foreign value, ArenaFormat.md "Sorts")."""
    return sort in ("bool", "other") or width(sort) is not None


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
            if len(h) == 3 and h[0] == "as" and h[1] == "const":
                return self.const_array(h, [self.term(a) for a in t[1:]])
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

    def const_array(self, h, args):
        """((as const (Array D R)) v): the array of v at every index of D.
        Canonical term: the foreign operator const-array indexed by D, with
        v its one argument (the log's const-array node, its sort argument
        dropped: Checker.const_array_domain)."""
        s = self.sort(h[2])
        if not isinstance(s, tuple) or len(args) != 1:
            self.err("unsupported %s with %d arguments" % (show_sexpr(h), len(args)))
        ((v, vs),) = args
        if vs != "?" and vs != s[2]:
            self.err("%s of a value of sort %s" % (show_sexpr(h), vs))
        if not isinstance(s[1], str):
            self.err("unsupported const-array domain %s" % show_sexpr(h[2][1]))
        return self.canon.mk("opaque:const-array", (s[1],), [v]), s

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
    def __init__(self, allow_unchecked=(), rules=None, programs=True, closure=True):
        # nodes (by log id), immutable as defined by d
        self.op, self.sort, self.param, self.dargs, self.dline = {}, {}, {}, {}, {}
        self.killed = {}  # id -> line of its x
        # current structure (patches derived from e and merges)
        self.cur = {}  # id -> list of current args (live nodes)
        self.users = {}  # id -> {user: [slots]} (live users)
        # union-find + congruence closure over the d structure
        self.parent, self.size, self.uses, self.const = {}, {}, {}, {}
        self.csort = {}  # class root -> its known sort, or None
        self.sigtab = {}
        self.facts = {}  # fact id -> line
        self.atoms = {}  # fact id of an f step -> (atom, nodes, ints)
        self.premises = set()  # (kind, name, nodes) the steps used
        self.status = {}  # obligation status -> e / f steps of such rules
        self.value_memo = {}
        self.allow = set(allow_unchecked)
        self.n = {"d": 0, "e": 0, "f": 0, "x": 0, "merges": 0, "patches": 0}
        self.by_class = {}
        self.unchecked = {}
        self.query = None  # the q step
        self.step = None
        self.rules = rules  # the rule file's rules (by id), or None
        self.programs = programs  # run rule programs in check mode
        self.premise_defs = []  # the rule file's premises
        self.machine = None  # the rule file's machine version
        self.derived = set()  # premises a replayed program used
        self.n_prog = {"program": 0, "builtin": 0, "unchecked": 0}
        # congruence closure of the d steps (off for a term file's nodes:
        # only their d checks and structure are used)
        self.closure = closure
        # the terms binding: the term files' trees (Trees), which fix the
        # sort of each foreign node and atom of the log, and the tree id of
        # each log node in them (None: not a tree of the files)
        self.trees = None
        self.tid = {}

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
        if op.startswith("opaque:"):
            # the function symbol: name, result sort (and a const-array's
            # domain); the argument sorts are those of the argument classes
            return (op, s, prm)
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
    def reaches(self, src, dst):
        """dst is src or reachable from src through the current arguments."""
        seen, stack = set(), [src]
        while stack:
            n = stack.pop()
            if n == dst:
                return True
            if n in seen:
                continue
            seen.add(n)
            stack.extend(self.cur[n])
        return False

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
        if s and s.src:
            where = "%s:%s" % (s.src, where)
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
        if self.trees is not None and (s.opaque or op == "atom"):
            s.sort = self.trees.fix_sort(self, s, op)
        self.check_sort(s, op)
        self.op[n], self.sort[n] = op, s.sort
        self.param[n] = {"atom": s.text, "num": s.val, "extract": (s.hi, s.lo)}.get(op)
        if op in ("zero_extend", "sign_extend"):
            self.param[n] = width(s.sort)
        if op == CONST_ARRAY:
            self.param[n] = self.const_array_domain(s)
        self.dargs[n] = s.args
        self.dline[n] = s.line
        if self.trees is not None:
            self.tid[n] = self.trees.find(self, n, self.tid)
        self.cur[n] = list(s.args)
        self.users[n] = {}
        for i, a in enumerate(s.args):
            self.users[a].setdefault(n, []).append(i)
        if self.closure:
            self.congruence_add(n)
        self.n["d"] += 1

    def const_array_domain(self, s):
        """The domain sort D of a const-array node (Expr's CONST_ARRAY: the
        domain sort, imported as an atom of sort other named by its printed
        form, bv(N), then the value). The node stays a foreign operator,
        but one indexed by D: D is in its signature and in its canonical
        term, and its sort argument is not. Sound because every step the
        checker accepts holds for any function const-array_D(x, v), in
        particular for one that ignores x and returns the array of v over
        D; so the sort atom's class, or a patch of it, decides nothing."""
        if len(s.args) == 2:
            k = s.args[0]
            if self.op[k] == "atom" and self.sort[k] == "other":
                m = re.fullmatch(r"bv\((\d+)\)", str(self.param[k]))
                if m and int(m.group(1)) > 0:
                    return "bv" + m.group(1)
        self.fail(
            "d.const-array",
            "const-array needs a bit-vector domain sort atom bv(N) and a "
            "value: arguments %s"
            % " ".join(
                "%s(%s)" % (self.op[a], self.param.get(a) or self.sort[a])
                for a in s.args
            ),
        )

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
        rdef = None
        if self.rules is not None and s.rid is not None:
            if s.rid >= len(self.rules):
                self.fail("e.rule-id", "rule id %d is not in the rule file" % s.rid)
            rdef = self.rules[s.rid]
            if rdef["kind"] == "lemma":
                self.fail(
                    "e.rule-id", "rule %d (%s) is a lemma" % (s.rid, rdef["name"])
                )
            names = [rdef["name"]] + list(rdef.get("labels", ()))
            if s.cls is not None and rdef.get("class") and s.cls != rdef["class"]:
                self.fail(
                    "e.rule-id",
                    "step class %s is not the class %s of rule %d (%s)"
                    % (s.cls, rdef["class"], s.rid, rdef["name"]),
                )
            if s.rule not in names:
                self.fail(
                    "e.rule-id",
                    "label %s is not rule %d (%s)" % (s.rule, s.rid, rdef["name"]),
                )
            self.replay(s, rdef, "e.program")
        elif s.rid is not None or self.rules is not None:
            self.n_prog["unchecked"] += 1
        self.premises |= s.premises
        cls, param = rule_class(s, rdef)
        check = RULE_CLASSES.get(cls)
        if check is None:
            if s.rule not in self.allow:
                self.fail(
                    "e.rule-unknown",
                    "rule %s has no rule class "
                    "(--allow-unchecked %s trusts it)" % (s.rule, s.rule),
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
        if self.reaches(s.b, s.a):
            self.fail(
                "e.cycle",
                "b %d reaches a %d through the current structure: "
                "patching a to b would make a cycle" % (s.b, s.a),
            )
        self.patch(s.a, s.b)
        self.n["e"] += 1

    def replay(self, s, rdef, kind):
        """Runs the step's rule program in check mode (--rules), counts it
        and its obligation status; the premises it derives must be the
        step's."""
        if not self.programs:
            self.n_prog["unchecked"] += 1
            return
        st = (
            "builtin"
            if rdef["kind"] == "builtin"
            else rdef.get("obligation", {}).get("status") or "unproved"
        )
        if rdef["kind"] != "builtin" and st != "unproved":
            # the recorded status holds only for the program it was
            # recorded for: the hash is recomputed, not trusted
            h = canon_hash(rdef, self.premise_defs, self.machine)
            if h != rdef.get("obligation", {}).get("hash"):
                st = "stale"
        self.status[st] = self.status.get(st, 0) + 1
        self.derived = set()
        why = check_program(self, s, rdef)
        if why:
            self.fail(kind, "rule %d %s: %s" % (s.rid, rdef["name"], why[0]), why[1:])
        if rdef["kind"] != "builtin" and self.derived != s.premises:
            self.fail(
                kind,
                "rule %d %s: the step lists premises %s, the program used %s"
                % (s.rid, rdef["name"], sorted(s.premises), sorted(self.derived)),
            )
        self.n_prog["builtin" if rdef["kind"] == "builtin" else "program"] += 1

    def do_f(self, s):
        if s.id in self.facts:
            self.fail(
                "f.fact",
                "fact %d is already stated at line %d" % (s.id, self.facts[s.id]),
            )
        for h in s.hints:
            if h not in self.facts:
                self.fail("f.fact", "hint %d is not an earlier fact" % h)
        for n in s.args:
            self.live(n, "f.dead", "argument")
        ws = [node_width(self, n) for n in s.args]
        if None in ws or len(set(ws)) != 1:
            self.fail(
                "f.sort",
                "%s over nodes %s of widths %s: not bit-vectors of one width"
                % (s.atom, list(s.args), ws),
            )
        rdef = None
        if self.rules is not None and s.rid is not None:
            if s.rid >= len(self.rules):
                self.fail("f.rule-id", "rule id %d is not in the rule file" % s.rid)
            rdef = self.rules[s.rid]
            if rdef["kind"] != "lemma" or rdef.get("atom") != s.atom:
                self.fail(
                    "f.rule-id",
                    "rule %d (%s) is not a lemma of %s" % (s.rid, rdef["name"], s.atom),
                )
            if s.rule != rdef["name"]:
                self.fail(
                    "f.rule-id",
                    "label %s is not rule %d (%s)" % (s.rule, s.rid, rdef["name"]),
                )
            if s.cls is not None and rdef.get("class") and s.cls != rdef["class"]:
                self.fail(
                    "f.rule-id",
                    "step class %s is not the class %s of rule %d"
                    % (s.cls, rdef["class"], s.rid),
                )
            self.replay(s, rdef, "f.program")
        elif s.rid is not None or self.rules is not None:
            self.n_prog["unchecked"] += 1
        self.premises |= s.premises
        cls = (rdef or {}).get("class") or s.cls
        check = ATOM_CLASSES.get(cls)
        if check is None:
            if s.rule not in self.allow:
                self.fail(
                    "f.rule-unknown",
                    "lemma %s has no class that checks %s "
                    "(--allow-unchecked %s trusts it)" % (s.rule, s.atom, s.rule),
                )
            self.unchecked[s.rule] = self.unchecked.get(s.rule, 0) + 1
        else:
            why = check(self, s)
            if why:
                self.fail(
                    "f." + cls, "lemma %s [%s]: %s" % (s.rule, cls, why[0]), why[1:]
                )
            self.by_class["fact." + cls] = self.by_class.get("fact." + cls, 0) + 1
        self.facts[s.id] = s.line
        self.atoms[s.id] = (s.atom, s.args, s.ints)
        self.n["f"] += 1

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
        missing = self.premises - s.premises
        if missing:
            self.fail(
                "q.premise",
                "the steps used premises that q does not list: %s"
                % ", ".join("%s %s%s" % p for p in sorted(missing)),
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


def rule_class(s, rdef=None):
    """The rule class of an e step and its parameter: the rule file's class
    of the step's rule, else the step's own class field, else the label's
    first dot-separated component (`ac(bvadd)` gives ac and bvadd), else the
    table of labels. Which class a step names is untrusted and harmless:
    every class is a sound check of a = b on its own."""
    label = (rdef or {}).get("class") or s.cls or s.rule.split(".")[0]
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


# --------------------------------------------------------------------------
# Rule programs in check mode (docs/design/Arena.md, "P3: BV slice"): the
# instruction set of include/sea/Expr/Arena/Machine.hh. The program runs on
# a's current structure; pick reads the advice tape; search-only
# instructions are skipped (soundness never rests on a failed match); mk
# does not build: it finds the defined node of that signature (congruence),
# and result must be in b's class. The node registers must equal bind.
# --------------------------------------------------------------------------

NODE_REGS, INT_REGS, LIST_REGS = 16, 16, 4


def node_width(chk, n):
    """The width of a bit-vector node (its d sort, or its class's), or None."""
    w = width(chk.sort[n]) if known(chk.sort[n]) else None
    if w is None:
        cs = chk.csort[chk.find(n)]
        w = width(cs) if cs else None
    return w


def class_num(chk, n):
    """The numeral value of n's class (an int), or None."""
    c = chk.const[chk.find(n)]
    return c if isinstance(c, int) and not isinstance(c, bool) else None


def lookup(chk, head, args):
    """The class of the defined node head(args), or None. A binary
    associative-commutative operator (ASSOC) matches either argument order:
    the arena's mk orders the two arguments by its term order, which the
    log does not carry, and op(x, y) = op(y, x) holds for each of them."""
    cs = tuple(chk.find(a) for a in args)
    m = chk.sigtab.get((head,) + cs)
    if m is None and len(cs) == 2 and head[0] in ASSOC:
        m = chk.sigtab.get((head,) + cs[::-1])
    return m


# the instructions that only search (the checker reads the advice instead)
SEARCH_OPS = ("nsame", "notop", "opin2", "keylt")
# the right-hand side of a rewrite rule and a lemma's conclusion
RHS_OPS = ("mk", "mknum", "mkbool", "result", "concl.ne", "concl.diff", "concl.range")


def check_program(chk, s, rdef):
    """None if the step is an instance of the rule (a program run in check
    mode, a builtin's label), else what failed and detail lines."""
    if rdef["kind"] == "builtin":
        if s.rule not in rdef.get("labels", [rdef["name"]]):
            return ["label %s is not one of the builtin's" % s.rule]
        if s.bind is not None and (
            len(s.bind) != 1 or chk.find(s.bind[0]) != chk.find(s.a)
        ):
            return ["a builtin binds its root only"]
        return None
    if s.bind is None:
        return ["a program step needs bind"]
    lemma = rdef["kind"] == "lemma"
    want = len(s.args) if lemma else 1
    for ins in rdef["code"]:
        if ins["i"] in RHS_OPS:
            break
        x = ins.get("x", [])
        if ins["i"] == "arg":
            want = max(want, x[1] + 1)
        elif ins["i"] in ("argi", "elem"):
            want = max(want, x[2] + 1)
    if len(s.bind) != want:
        return [
            "the program binds %d node registers, the step %d" % (want, len(s.bind))
        ]
    N = [None] * NODE_REGS
    I = [None] * INT_REGS
    L = [None] * LIST_REGS
    if lemma:
        N[: len(s.args)] = s.args
    else:
        N[0] = s.a
    adv = list(s.adv or ())
    ai = 0
    hints = list(s.hints or ())
    hi = 0
    result = None
    premises = {p["name"]: p for p in chk.premise_defs}

    def bad(pc, ins, msg):
        regs = ["n%d=%s" % (k, v) for k, v in enumerate(N) if v is not None]
        regs += ["i%d=%s" % (k, v) for k, v in enumerate(I) if v is not None]
        return [
            "pc %d %s %s: %s" % (pc, ins["i"], ins.get("x"), msg),
            "registers: " + " ".join(regs),
        ]

    for pc, ins in enumerate(rdef["code"]):
        op, x = ins["i"], ins.get("x", [])
        if op in SEARCH_OPS:
            continue
        if ins.get("search"):
            return bad(pc, ins, "search flag on a checked instruction")
        try:
            if op == "op":
                if chk.op[N[x[0]]] != ins["op"]:
                    return bad(
                        pc,
                        ins,
                        "node %d is %s, not %s" % (N[x[0]], chk.op[N[x[0]]], ins["op"]),
                    )
            elif op == "arity":
                if len(chk.cur[N[x[0]]]) != ins["imm"]:
                    return bad(pc, ins, "arity differs")
            elif op == "arg":
                a = chk.cur[N[x[0]]]
                if not 0 <= ins["imm"] < len(a):
                    return bad(pc, ins, "no argument %d" % ins["imm"])
                N[x[1]] = a[ins["imm"]]
            elif op == "argi":
                a = chk.cur[N[x[0]]]
                if not 0 <= I[x[1]] < len(a):
                    return bad(pc, ins, "no argument %d" % I[x[1]])
                N[x[2]] = a[I[x[1]]]
            elif op == "args":
                L[x[1]] = list(chk.cur[N[x[0]]])
            elif op == "width":
                w = node_width(chk, N[x[0]])
                if w is None:
                    return bad(pc, ins, "not a bit-vector of known width")
                I[x[1]] = w
            elif op in ("hi", "lo"):
                n = N[x[0]]
                if chk.op[n] != "extract":
                    return bad(pc, ins, "not an extract")
                I[x[1]] = chk.param[n][0 if op == "hi" else 1]
            elif op == "num":
                v = class_num(chk, N[x[0]])
                if v is None:
                    return bad(pc, ins, "node %d is not a numeral" % N[x[0]])
                I[x[1]] = v
            elif op == "same":
                if chk.find(N[x[0]]) != chk.find(N[x[1]]):
                    return bad(
                        pc, ins, "nodes %d and %d are not equal" % (N[x[0]], N[x[1]])
                    )
            elif op == "len":
                I[x[1]] = len(L[x[0]])
            elif op == "sub":
                lst, i1, i2 = L[x[0]], I[x[1]], I[x[2]]
                if not 0 <= i1 <= i2 <= len(lst):
                    return bad(pc, ins, "bad range")
                L[x[3]] = lst[i1:i2]
            elif op == "elem":
                if not 0 <= I[x[1]] < len(L[x[0]]):
                    return bad(pc, ins, "bad index")
                N[x[2]] = L[x[0]][I[x[1]]]
            elif op == "pick":
                if ai >= len(adv):
                    return bad(pc, ins, "the advice tape is short")
                v = adv[ai]
                ai += 1
                if not 0 <= v < len(chk.cur[N[x[0]]]):
                    return bad(pc, ins, "advice %d is not an argument index" % v)
                I[x[1]] = v
            elif op == "iconst":
                I[x[0]] = ins["imm"]
            elif op in ("iadd", "isub", "imul"):
                a, b = I[x[1]], I[x[2]]
                I[x[0]] = a + b if op == "iadd" else a - b if op == "isub" else a * b
            elif op in ("ishl", "ishr"):
                a, b = I[x[1]], I[x[2]]
                if b < 0 or b > (1 << 24):
                    return bad(pc, ins, "bad shift")
                I[x[0]] = a << b if op == "ishl" else a >> b
            elif op == "ineg":
                I[x[0]] = -I[x[1]]
            elif op in ("imod", "isext"):
                a, w = I[x[1]], I[x[2]]
                if w < 0 or w > (1 << 24) or (op == "isext" and w == 0):
                    return bad(pc, ins, "bad width")
                v = a % (1 << w)
                if op == "isext" and v >> (w - 1):
                    v -= 1 << w
                I[x[0]] = v
            elif op in ("ieq", "ine", "ilt", "ile"):
                a, b = I[x[0]], I[x[1]]
                ok = {"ieq": a == b, "ine": a != b, "ilt": a < b, "ile": a <= b}[op]
                if not ok:
                    return bad(pc, ins, "%s %s %s fails" % (a, op, b))
            elif op == "mk":
                args = []
                for kind, r in ins["refs"]:
                    args.extend(L[r] if kind == "l" else [N[r]])
                if not args:
                    return bad(pc, ins, "no argument")
                if ins.get("collapse") and len(args) == 1:
                    N[x[0]] = args[0]
                    continue
                o = ins["op"]
                prm = [I[p] for p in ins.get("params", [])]
                if o == "extract":
                    head = ("extract", (prm[0], prm[1]))
                elif o in ("zero_extend", "sign_extend"):
                    head = (o, prm[0])
                elif o == "iff":
                    head = ("=",)
                else:
                    head = (o,)
                m = lookup(chk, head, args)
                if m is None:
                    return bad(
                        pc,
                        ins,
                        "no defined node %s(%s)" % (o, " ".join(map(str, args))),
                    )
                N[x[0]] = m
            elif op == "mknum":
                v, w = I[x[1]], I[x[2]]
                if w <= 0:
                    return bad(pc, ins, "bad width")
                m = lookup(chk, ("num", v % (1 << w), w), ())
                if m is None:
                    return bad(
                        pc, ins, "no defined numeral %d of width %d" % (v % (1 << w), w)
                    )
                N[x[0]] = m
            elif op == "mkbool":
                m = lookup(chk, ("true",) if ins["imm"] else ("false",), ())
                if m is None:
                    return bad(pc, ins, "no defined literal")
                N[x[0]] = m
            elif op == "result" and not lemma:
                result = N[x[0]]
                if chk.find(result) != chk.find(s.b):
                    return bad(pc, ins, "the result %d is not b = %d" % (result, s.b))
            elif op == "lindiff":
                r = lin_diff(chk, N[x[0]], N[x[1]])
                if r is None:
                    return bad(pc, ins, "not bit-vectors of one known width")
                I[x[2]], I[x[3]] = r
            elif op in ("fact.ne", "fact.diff", "fact.range"):
                if hi >= len(hints):
                    return bad(pc, ins, "the step cites no fact here (hints)")
                h = hints[hi]
                hi += 1
                at = chk.atoms.get(h)
                kind = op.split(".")[1]
                if at is None or at[0] != kind:
                    return bad(pc, ins, "hint %d is not a %s fact" % (h, kind))
                nregs = [x[0]] if kind == "range" else [x[0], x[1]]
                for r, n in zip(nregs, at[1]):
                    if chk.find(N[r]) != chk.find(n):
                        return bad(
                            pc,
                            ins,
                            "fact %d is over node %d, the register holds %d"
                            % (h, n, N[r]),
                        )
                if kind == "diff":
                    I[x[2]] = at[2][0]
                elif kind == "range":
                    I[x[1]], I[x[2]] = at[2]
            elif op in ("assume", "oblige"):
                p = premises.get(ins.get("premise"))
                refs = ins.get("refs", [])
                if p is None or p["kind"] != op or p["nodes"] != len(refs):
                    return bad(pc, ins, "no %s premise of that name and arity" % op)
                chk.derived.add((op, p["name"], tuple(N[r] for r in refs)))
            elif op in ("concl.ne", "concl.diff", "concl.range") and lemma:
                kind = op.split(".")[1]
                if kind != s.atom:
                    return bad(
                        pc, ins, "concludes %s, the step states %s" % (kind, s.atom)
                    )
                nregs = [x[0]] if kind == "range" else [x[0], x[1]]
                for r, n in zip(nregs, s.args):
                    if chk.find(N[r]) != chk.find(n):
                        return bad(
                            pc, ins, "concludes over %d, the step over %d" % (N[r], n)
                        )
                if kind == "diff":
                    w = node_width(chk, N[x[0]])
                    if (I[x[2]] - s.ints[0]) % (1 << w):
                        return bad(
                            pc,
                            ins,
                            "concludes the difference %d, the step %d"
                            % (I[x[2]], s.ints[0]),
                        )
                elif kind == "range" and (I[x[1]], I[x[2]]) != tuple(s.ints):
                    return bad(pc, ins, "concludes another range than the step")
                result = N[x[0]]
            else:
                return bad(pc, ins, "unknown instruction")
        except (TypeError, IndexError, KeyError) as e:
            return bad(pc, ins, "an unset register or a malformed instruction (%s)" % e)
    if result is None:
        return ["the program has no %s" % ("conclusion" if lemma else "result")]
    if ai != len(adv):
        return ["advice left over: %d of %d values read" % (ai, len(adv))]
    if hi != len(hints):
        return ["hints left over: %d of %d facts cited" % (hi, len(hints))]
    for k in range(len(s.bind)):
        if N[k] is None or chk.find(N[k]) != chk.find(s.bind[k]):
            return ["register n%d is %s, bind says %d" % (k, N[k], s.bind[k])]
    return None


def load_rules(path, want):
    """The rules of a rule file, after checking its hash against the log
    header's (want)."""
    with open(path, "rb") as f:
        data = f.read()
    h = 0xCBF29CE484222325
    for c in data:
        h = ((h ^ c) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    got = "fnv1a64:%016x" % h
    if want is None:
        raise Reject("rules.hash", "the log header names no rule file")
    if got != want:
        raise Reject(
            "rules.hash", "rule file %s has hash %s, the log %s" % (path, got, want)
        )
    try:
        o = json.loads(data)
        rules = o["rules"]
        if o.get("machine") not in (1, 2) or any(
            r["id"] != k for k, r in enumerate(rules)
        ):
            raise ValueError("ids or machine version")
        premises = o.get("premises", [])
        for p in premises:
            if p["kind"] not in ("assume", "oblige") or not isinstance(p["nodes"], int):
                raise ValueError("premise %r" % p)
    except (ValueError, KeyError, TypeError) as e:
        raise Reject("rules.format", "rule file %s: %s" % (path, e)) from None
    return rules, premises, o.get("machine")


# --------------------------------------------------------------------------
# Rule classes ac(op), lin, slice, bool. Each reads the current structure
# (each node's current arguments are equal to its d arguments by the proved
# facts, so op(cur) is the node) and the closed union-find; none needs the
# rule's own reasoning.
# --------------------------------------------------------------------------

AC_UNIT = {
    "and": True,
    "or": False,
    "xor": False,
    "bvadd": 0,
    "bvmul": 1,
    "bvor": 0,
    "bvxor": 0,
}
IDEMPOTENT = {"and", "or", "bvand", "bvor"}
PARITY = {"xor", "bvxor"}


def check_ac(chk, s, op):
    """a and b are equal by associativity and commutativity of op, its
    unit, its zero (and / bvand / bvmul: 0 or false; or / bvor: all ones or
    true), idempotence (and, or, bvand, bvor), cancellation of pairs (xor,
    bvxor), x with not x (and, or), and the fold of its numerals. Both sides
    are flattened through op. A witness (adv: positions of b's terms in a's
    one-level flattened arguments) must match when given."""
    if op is None:
        return ["class ac needs its operator: ac(<op>)"]
    if op not in AC_UNIT and op != "bvand":
        return ["ac(%s): not an AC operator" % op]
    a, b = s.a, s.b
    if chk.op[a] != op:
        return ["a %s is not a %s" % (chk.describe(a), op)]
    isbool = op in ("and", "or", "xor")
    w = None if isbool else node_width(chk, a)
    if not isbool and w is None:
        return ["a has no width"]
    m = 0 if isbool else (1 << w) - 1
    unit = m if op == "bvand" else AC_UNIT[op]

    def const(n):
        c = chk.const[chk.find(n)]
        if isbool:
            return c if isinstance(c, bool) else None
        return c if isinstance(c, int) and not isinstance(c, bool) else None

    def flat(n):
        # a node on the path of its own flattening is a cycle in the
        # current structure (the e.cycle check should have refused it)
        out, stack, onpath = [], [(n, False)], set()
        while stack:
            x, leave = stack.pop()
            if leave:
                onpath.discard(x)
            elif chk.op[x] == op:
                if x in onpath:
                    chk.fail("e.cycle", "node %d is its own argument" % x)
                onpath.add(x)
                stack.append((x, True))
                stack.extend((y, False) for y in reversed(chk.cur[x]))
            else:
                out.append(x)
        return out

    def fold(acc, c):
        if acc is None:
            return c
        if op == "and":
            return acc and c
        if op == "or":
            return acc or c
        if op == "xor":
            return acc != c
        if op == "bvadd":
            return (acc + c) & m
        if op == "bvmul":
            return (acc * c) & m
        if op == "bvand":
            return acc & c
        if op == "bvor":
            return acc | c
        return acc ^ c

    def absorbing(acc):
        if acc is None:
            return None
        if (
            op in ("and", "bvand", "bvmul")
            and acc in (False, 0)
            and not (isbool and acc is True)
        ):
            return acc
        if op == "or" and acc is True:
            return True
        if op == "bvor" and acc == m:
            return m
        return None

    def nf(items):
        acc, terms = None, []
        for n in items:
            c = const(n)
            if c is None:
                terms.append(n)
            else:
                acc = fold(acc, c)
        z = absorbing(acc)
        if z is not None:
            return ("const", z)
        cls = [chk.find(n) for n in terms]
        if op in ("and", "or"):
            cs = set(cls)
            for n in terms:
                if chk.op[n] == "not" and chk.find(chk.cur[n][0]) in cs:
                    return ("const", op == "or")
        if op in IDEMPOTENT:
            key = tuple(sorted(set(cls)))
        elif op in PARITY:
            cnt = {}
            for c in cls:
                cnt[c] = cnt.get(c, 0) + 1
            key = tuple(sorted(c for c, k in cnt.items() if k % 2))
        else:
            key = tuple(sorted(cls))
        if acc is not None and acc == unit:
            acc = None
        if not key:
            return ("const", unit if acc is None else acc)
        return ("terms", key, acc)

    fa, fb = flat(a), flat(b)
    if s.adv:
        f1 = []
        for c in chk.cur[a]:
            f1.extend(chk.cur[c] if chk.op[c] == op else [c])
        # b's terms: its arguments (or b), less the numeral the rewriter
        # appends last (a num node, not a class constant: a term may be
        # equal to a constant by the log and still be listed)
        bt = list(chk.cur[b]) if chk.op[b] == op else [b]
        if not isbool and bt and chk.op[bt[-1]] == "num":
            bt.pop()
        if len(bt) == 1 and const(bt[0]) is not None and chk.op[b] != op:
            bt = []
        if len(bt) != len(s.adv) or len(set(s.adv)) != len(s.adv):
            return ["the witness does not list b's %d terms once each" % len(bt)]
        for k, (t, i) in enumerate(zip(bt, s.adv)):
            if not 0 <= i < len(f1) or chk.find(f1[i]) != chk.find(t):
                return ["witness %d: position %d of a is not b's term %d" % (k, i, t)]
    na, nb = nf(fa), nf(fb)
    if na != nb:
        return ["a and b differ as %s terms: %r vs %r" % (op, na, nb)]
    return None


def lin_form(chk, n, w, memo):
    """n as a linear form mod 2^w: ({class: (coef, node)}, constant), read
    through bvadd, bvsub, bvneg and bvmul by a numeral; any other term is a
    leaf of coefficient 1."""
    m = (1 << w) - 1
    stack = [(n, False)]
    opened = set()
    while stack:
        x, done = stack.pop()
        if x in memo:
            continue
        c = class_num(chk, x)
        if c is not None:
            memo[x] = ({}, c & m)
            continue
        op, args = chk.op[x], chk.cur[x]
        lin = op in ("bvadd", "bvsub", "bvneg") or (
            op == "bvmul" and sum(1 for y in args if class_num(chk, y) is None) <= 1
        )
        if not lin or node_width(chk, x) != w:
            memo[x] = ({chk.find(x): (1, x)}, 0)
            continue
        if not done:
            if x in opened:
                chk.fail("e.cycle", "node %d is its own argument" % x)
            opened.add(x)
            stack.append((x, True))
            stack.extend((y, False) for y in args if y not in memo)
            continue
        if op == "bvmul":
            k, form = 1, ({}, 1)
            for y in args:
                cy = class_num(chk, y)
                if cy is None:
                    form = memo[y]
                else:
                    k = (k * cy) & m
            terms = {c: ((co * k) & m, nd) for c, (co, nd) in form[0].items()}
            memo[x] = (terms, (form[1] * k) & m)
            continue
        signs = [1] * len(args)
        if op == "bvsub":
            signs = [1, -1]
        elif op == "bvneg":
            signs = [-1]
        terms, const = {}, 0
        for y, sg in zip(args, signs):
            t, c = memo[y]
            const = (const + sg * c) & m
            for cl, (co, nd) in t.items():
                old = terms.get(cl, (0, nd))[0]
                terms[cl] = ((old + sg * co) & m, nd)
        memo[x] = (terms, const)
    return memo[n]


def lin_sub(f, g, w, sign=1):
    """f - sign * g, zero coefficients dropped: ({class: coef}, const, nodes)."""
    m = (1 << w) - 1
    terms, nodes = {}, {}
    for cl, (co, nd) in f[0].items():
        terms[cl] = co
        nodes[cl] = nd
    for cl, (co, nd) in g[0].items():
        terms[cl] = (terms.get(cl, 0) - sign * co) & m
        nodes.setdefault(cl, nd)
    terms = {cl: co for cl, co in terms.items() if co}
    return terms, (f[1] - sign * g[1]) & m, nodes


def tz(v, w):
    return w if v == 0 else min((v & -v).bit_length() - 1, w)


def lin_diff(chk, a, b):
    """The lindiff builtin: (t, c) with lin(a) - lin(b) = sum c_k x_k + c
    (mod 2^w) and t = min(w, tz(c_k)), so a - b = c (mod 2^t); None unless a
    and b are bit-vectors of one known width. As the arena's (Machine::
    linDiff), with leaves by class and class constants as numerals."""
    w = node_width(chk, a)
    if w is None or node_width(chk, b) != w:
        return None
    memo = {}
    terms, c, _ = lin_sub(lin_form(chk, a, w, memo), lin_form(chk, b, w, memo), w)
    return min([w] + [tz(co, w) for co in terms.values()]), c


def check_atom_lin(chk, s):
    """The lin class of a fact: diff(a, b, c) if a - b is the constant c mod
    2^w as linear forms; ne(a, b) if a - b = c (mod 2^t), t the least
    trailing-zero count of the variable coefficients (w without any), and c
    is not 0 mod 2^t."""
    if s.atom == "range":
        return ["the lin class does not decide a range"]
    t, c = lin_diff(chk, s.args[0], s.args[1])
    w = node_width(chk, s.args[0])
    if s.atom == "diff":
        if t < w:
            return ["a - b has a variable part: not a constant difference"]
        if (c - s.ints[0]) % (1 << w):
            return ["a - b is %d, the fact says %d" % (c, s.ints[0] % (1 << w))]
        return None
    if c % (1 << t) == 0:
        return ["a - b = %d (mod 2^%d): not a nonzero difference" % (c, t)]
    return None


ATOM_CLASSES = {"lin": check_atom_lin}
# obligation statuses that count as discharged (utils/arena-obligations.py):
# bounded-proved (fixed widths, arities up to the program's bound), not a
# proof for every width; the classes stay the soundness check of each step
PROVED_STATUSES = ("smt-bounded",)


def canon_hash(rule, premise_defs, machine):
    """The obligation hash of a program (utils/arena-obligations.py canon,
    RuleSet::ruleCanon): FNV-1a 64 of the sorted-key JSON of the machine
    version, root, atom, code and the premises it names."""
    byname = {p["name"]: p for p in premise_defs}
    used = []
    for ins in rule.get("code", []):
        if ins["i"] in ("assume", "oblige") and ins.get("premise") not in used:
            used.append(ins.get("premise"))
    o = {
        "machine": machine,
        "root": rule.get("root", ""),
        "atom": rule.get("atom", ""),
        "code": rule.get("code", []),
        "premises": [byname.get(n) for n in used],
    }
    h = 0xCBF29CE484222325
    for c in json.dumps(o, sort_keys=True, separators=(",", ":")).encode():
        h = ((h ^ c) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return "fnv1a64:%016x" % h


def zero_low(chk, n, w, memo):
    """A lower bound of the low bits of n that are zero in every value."""
    if n in memo:
        return memo[n]
    memo[n] = 0  # a cycle cannot occur; guards the recursion
    c = class_num(chk, n)
    op, args = chk.op[n], chk.cur[n]
    if c is not None:
        z = tz(c, w)
    elif op == "bvmul":
        z = min(w, sum(zero_low(chk, y, w, memo) for y in args))
    elif op in ("bvadd", "bvor", "bvxor"):
        z = min(zero_low(chk, y, w, memo) for y in args)
    elif op == "bvand":
        z = max(zero_low(chk, y, w, memo) for y in args)
    elif op == "ite":
        z = min(zero_low(chk, args[1], w, memo), zero_low(chk, args[2], w, memo))
    elif op == "bvshl" and class_num(chk, args[1]) is not None:
        k = class_num(chk, args[1])
        z = w if k >= w else min(w, k + zero_low(chk, args[0], w, memo))
    else:
        z = 0
    memo[n] = z
    return z


def check_lin(chk, s, param):
    """Bit-vector a and b have one linear form mod 2^w; or a is a
    bit-vector equation l = r and b is true (l - r is 0), false (l - r is a
    nonzero constant, or every term of l - r has z low zero bits and its
    constant does not), or an equation with the form of l - r up to sign."""
    a, b = s.a, s.b
    wa = node_width(chk, a)
    if wa is not None:
        memo = {}
        d = lin_sub(lin_form(chk, a, wa, memo), lin_form(chk, b, wa, memo), wa)
        if d[0] or d[1]:
            return [
                "a - b is not 0 as a linear form: %d terms, constant %d"
                % (len(d[0]), d[1])
            ]
        return None
    if chk.op[a] != "=":
        return ["a %s is not a bit-vector term or equation" % chk.describe(a)]
    l, r = chk.cur[a]
    w = node_width(chk, l)
    if w is None:
        return ["a is not an equation of bit-vectors"]
    memo = {}
    da = lin_sub(lin_form(chk, l, w, memo), lin_form(chk, r, w, memo), w)
    m = (1 << w) - 1
    if chk.op[b] == "=" and node_width(chk, chk.cur[b][0]) == w:
        # b's own equation, also when b's class is a constant already (a
        # node made again with the structure of one that a later step
        # decided: the class reads the decision, b's term does not)
        lb, rb = chk.cur[b]
        db = lin_sub(lin_form(chk, lb, w, memo), lin_form(chk, rb, w, memo), w)
        neg = ({cl: (-co) & m for cl, co in db[0].items()}, (-db[1]) & m)
        if (da[0], da[1]) in ((db[0], db[1]), neg):
            return None
    cb = chk.const[chk.find(b)]
    if cb is True:
        return None if not da[0] and not da[1] else ["b is true, but l - r is not 0"]
    if cb is False:
        if not da[0] and da[1]:
            return None
        zm = {}
        z = min(
            [tz(co, w) + zero_low(chk, da[2][cl], w, zm) for cl, co in da[0].items()]
            + [w]
        )
        if da[0] and z and da[1] % (1 << min(z, w)):
            return None
        return [
            "b is false, but l - r is not a nonzero constant or refuted by its low zero bits"
        ]
    if chk.op[b] != "=" or node_width(chk, chk.cur[b][0]) != w:
        return ["b %s is not an equation of width %d" % (chk.describe(b), w)]
    return ["l - r of a and of b differ as linear forms (also up to sign)"]


def seg_norm(segs):
    out = []
    for g in segs:
        if out:
            p = out[-1]
            if p[0] == "k" and g[0] == "k":
                out[-1] = ("k", (p[1] << g[2]) | g[1], p[2] + g[2])
                continue
            if p[0] == "t" and g[0] == "t" and p[1] == g[1] and p[3] == g[2] + 1:
                out[-1] = ("t", p[1], p[2], g[3])
                continue
        out.append(g)
    return out


def seg_width(g):
    return g[2] if g[0] == "k" else g[2] - g[3] + 1


def seg_cut(segs, hi, lo):
    """Bits hi..lo of a segment list (most significant first)."""
    out, base = [], 0
    for g in reversed(segs):
        gw = seg_width(g)
        top = base + gw - 1
        if top >= lo and base <= hi:
            a, b = max(lo, base) - base, min(hi, top) - base
            if g[0] == "k":
                out.append(("k", (g[1] >> a) & ((1 << (b - a + 1)) - 1), b - a + 1))
            else:
                out.append(("t", g[1], g[3] + b, g[3] + a))
        base = top + 1
    return list(reversed(out))


def segments(chk, n, memo):
    """n as a list of segments, most significant first: ("k", value, width)
    constants and ("t", class, hi, lo) slices of a term, read through
    concat, extract, zero_extend and sign_extend."""
    if n in memo:
        return memo[n]
    w = node_width(chk, n)
    c = class_num(chk, n)
    op, args = chk.op[n], chk.cur[n]
    if c is not None:
        r = [("k", c, w)]
    elif op == "concat":
        r = []
        for y in args:
            r.extend(segments(chk, y, memo))
    elif op == "extract":
        hi, lo = chk.param[n]
        r = seg_cut(segments(chk, args[0], memo), hi, lo)
    elif op in ("zero_extend", "sign_extend"):
        wx = node_width(chk, args[0])
        if w is None or wx is None:
            chk.fail("e.slice", "%s of an argument of unknown width" % op)
        inner = segments(chk, args[0], memo)
        if op == "zero_extend":
            r = [("k", 0, w - wx)] + inner
        else:
            r = seg_cut(inner, wx - 1, wx - 1) * (w - wx) + inner
    else:
        r = [("t", chk.find(n), w - 1, 0)]
    r = seg_norm(r)
    memo[n] = r
    return r


def check_slice(chk, s, param):
    """Bit-vector a and b have one list of segments: concatenations,
    extracts and extensions read as slices of terms and constant bits."""
    w = node_width(chk, s.a)
    if w is None or node_width(chk, s.b) != w:
        return ["a and b are not bit-vectors of one width"]
    memo = {}
    sa, sb = segments(chk, s.a, memo), segments(chk, s.b, memo)
    if sa != sb:
        return ["the segment lists differ: %r vs %r" % (sa[:6], sb[:6])]
    return None


BOOL_LEAVES = 4096
BOOL_DEPTH = 6
PUSH_CALLS = 100000


def ite_push(chk, a, b, decided, val):
    """a is an equation l = r and b its push into the ites of l and r, as
    cmp.ite-push builds it (docs/design/Arena.md, "cmp.ite-push"): b is an
    ite tree over conditions of the ites of l and r, each leaf the compare of
    the arms it selects or that compare's decision. Checked top-down on the
    current structure by the identities

      (ite(c, x, y) = r) = ite(c, x = r, y = r)
      (ite(c, x, y) = ite(c, u, v)) = ite(c, x = u, y = v)
      (l = r) = ite(c, l = r, l = r)

    (a condition matched by class), and at a leaf b is in the class of the
    node l = r or r = l, or b is the constant the compare is decided to:
    true on one class, false on two distinct constants of one kind, or by
    a fact the step cites (decided). When b is a constant and the compare
    is not decided, an ite of l or r is split and both arms must decide to
    it. Each identity holds in every interpretation of the atoms and of
    foreign operators, so this is a sufficient condition for a = b. Memoized
    on (l, r, b), at most PUSH_CALLS calls. None: shown; otherwise not shown
    (the truth table runs next), with the first leaf that failed, or "" if a
    is not an equation."""
    if chk.op[a] not in ("=", "iff") or len(chk.cur[a]) != 2:
        return ""
    find, cur, op = chk.find, chk.cur, chk.op
    memo = {}
    failed = []

    def const(n):
        return chk.const[find(n)]

    def decide(l, r):
        if find(l) == find(r):
            return True
        cl, cr = const(l), const(r)
        if (
            cl is not None
            and cr is not None
            and isinstance(cl, bool) == isinstance(cr, bool)
            and cl != cr
        ):
            return False
        return decided.get(frozenset((val(l), val(r))))

    def is_eq(l, r, n):
        if op[n] in ("=", "iff") and len(cur[n]) == 2:
            if {find(x) for x in cur[n]} == {find(l), find(r)}:
                return True
        fb = find(n)
        for x, y in ((l, r), (r, l)):
            m = chk.sigtab.get((("=",), find(x), find(y)))
            if m is not None and find(m) == fb:
                return True
        return False

    def arms(n, c):
        if op[n] == "ite" and find(cur[n][0]) == c:
            return cur[n][1], cur[n][2]
        return n, n

    def go(l, r, n):
        key = (l, r, n)
        if key in memo:
            return memo[key]
        if len(memo) >= PUSH_CALLS:
            failed.append("ite-push: more than %d calls" % PUSH_CALLS)
            return False
        memo[key] = False  # the current structure is acyclic; a guard
        k = const(n)
        d = decide(l, r)
        if (d is not None and k is d) or is_eq(l, r, n):
            ok = True
        elif op[n] == "ite" and k is None:
            c = find(cur[n][0])
            (l1, l2), (r1, r2) = arms(l, c), arms(r, c)
            ok = go(l1, r1, cur[n][1]) and go(l2, r2, cur[n][2])
        elif isinstance(k, bool) and d is None and "ite" in (op[l], op[r]):
            c = find(cur[l if op[l] == "ite" else r][0])
            (l1, l2), (r1, r2) = arms(l, c), arms(r, c)
            ok = go(l1, r1, n) and go(l2, r2, n)
        else:
            ok = False
            failed.append(
                "ite-push: at the compare of %s and %s (%s), b's %s is %s"
                % (
                    chk.describe(l),
                    chk.describe(r),
                    "undecided" if d is None else "decided %s" % str(d).lower(),
                    "leaf" if n != b else "root",
                    chk.describe(n) if k is None else str(k).lower(),
                )
            )
        memo[key] = ok
        return ok

    l, r = cur[a]
    return (
        None if go(l, r, b) else (failed[:1] or ["ite-push: b is not the push of a"])[0]
    )


class NeedAtom(Exception):
    def __init__(self, key):
        super().__init__(key)
        self.key = key


def check_bool(chk, s, param):
    """a = b by ite_push (a or b an equation, the other its push into the
    ites of its sides), else: a and b agree under every assignment of their
    Boolean atoms, a decision tree over the atoms met while evaluating
    both. Interpreted:
    not and or xor => iff, ite (of any sort: its value is a leaf's class or
    constant), = (bool: iff; otherwise true on one class, false on two
    distinct constants, else the atom {value, value}), the literals, the
    constants of classes. Any other Boolean node is an atom (its class),
    and so is every node below depth D (iterative deepening, D = 1..
    BOOL_DEPTH: a common subterm need not be opened). Atoms are independent
    variables, so agreement over all assignments implies equality (an
    abstraction loses completeness, never soundness). At most BOOL_LEAVES
    assignments per depth. The facts the step cites (ne, diff atoms of f
    steps) decide the compares of their two values: ne false, diff true on
    a difference 0 mod 2^w, false otherwise (sound: each fact was checked
    when stated). A rejection adds the first leaf at which ite_push
    failed as a detail line."""

    def val(n):
        c = chk.const[chk.find(n)]
        return (
            ("k", c)
            if c is not None and not isinstance(c, bool)
            else ("c", chk.find(n))
        )

    decided = {}  # frozenset of two values -> truth of their compare
    for h in s.hints or ():
        at = chk.atoms.get(h)
        if at is None or at[0] == "range":
            continue
        pair = frozenset((val(at[1][0]), val(at[1][1])))
        if at[0] == "ne":
            decided[pair] = False
        else:
            decided[pair] = at[2][0] % (1 << node_width(chk, at[1][0])) == 0

    pushed = [ite_push(chk, x, y, decided, val) for x, y in ((s.a, s.b), (s.b, s.a))]
    if None in pushed:
        return None

    def is_bool(n):
        return chk.sort[n] == "bool" or chk.csort[chk.find(n)] == "bool"

    def truth(v):
        """A truth value: a value of unknown sort (a foreign Boolean) is the
        atom of its class."""
        if isinstance(v, bool):
            return v
        if v[0] == "c":
            key = ("n", v[1])
            if key not in asg_now[0]:
                raise NeedAtom(key)
            return asg_now[0][key]
        raise NeedAtom(("k", v[1]))  # a numeral as a truth value: ill-sorted

    def evb(n, asg, memo):
        return truth(ev(n, asg, memo))

    def ev(n, asg, memo):
        if n in memo:
            return memo[n]
        r = chk.find(n)
        c = chk.const[r]
        op, args = chk.op[n], chk.cur[n]
        if c is not None:
            v = c if isinstance(c, bool) else ("k", c)
        elif n not in opened:
            if is_bool(n):
                key = ("n", r)
                if key not in asg:
                    raise NeedAtom(key)
                v = asg[key]
            else:
                v = ("c", r)
        elif op == "not":
            v = not evb(args[0], asg, memo)
        elif op == "and":
            v = all(evb(y, asg, memo) for y in args)
        elif op == "or":
            v = any(evb(y, asg, memo) for y in args)
        elif op == "xor":
            v = sum(1 for y in args if evb(y, asg, memo)) % 2 == 1
        elif op == "=>":
            v = (not evb(args[0], asg, memo)) or evb(args[1], asg, memo)
        elif op == "ite":
            v = ev(args[1] if evb(args[0], asg, memo) else args[2], asg, memo)
        elif op in ("=", "iff", "distinct"):
            x, y = ev(args[0], asg, memo), ev(args[1], asg, memo)
            if isinstance(x, bool) or isinstance(y, bool):
                v = truth(x) == truth(y)
            elif x == y:
                v = True
            elif x[0] == "k" and y[0] == "k":
                v = False
            elif frozenset((x, y)) in decided:
                v = decided[frozenset((x, y))]
            else:
                key = ("eq",) + tuple(sorted([x, y]))
                if key not in asg:
                    raise NeedAtom(key)
                v = asg[key]
            if op == "distinct":
                v = not v
        elif is_bool(n):
            key = ("n", r)
            if key not in asg:
                raise NeedAtom(key)
            v = asg[key]
        else:
            v = ("c", r)
        memo[n] = v
        return v

    why = None
    asg_now = [{}]
    for depth in range(1, BOOL_DEPTH + 1):
        # the nodes within depth of a or b are opened, the others are atoms
        # (one treatment per node, so a node met twice is one atom)
        opened, frontier = set(), [s.a, s.b]
        for _ in range(depth + 1):
            nxt = []
            for n in frontier:
                if n not in opened:
                    opened.add(n)
                    nxt.extend(chk.cur[n])
            frontier = nxt
        stack, leaves, why = [{}], 0, None
        while stack and why is None:
            asg = stack.pop()
            asg_now[0] = asg
            try:
                va = ev(s.a, asg, {})
                vb = ev(s.b, asg, {})
                if isinstance(va, bool) != isinstance(vb, bool):
                    va, vb = truth(va), truth(vb)
            except NeedAtom as e:
                for val in (False, True):
                    d = dict(asg)
                    d[e.key] = val
                    stack.append(d)
                continue
            leaves += 1
            if leaves > BOOL_LEAVES:
                why = [
                    "more than %d assignments of atoms at depth %d"
                    % (BOOL_LEAVES, depth)
                ]
            elif va != vb:
                shown = ", ".join(
                    "%s=%s" % (k, v) for k, v in sorted(asg.items(), key=str)
                )
                why = [
                    "a is %r and b is %r under %s (abstraction depth %d)"
                    % (va, vb, shown or "no atom", depth)
                ]
        if why is None:
            return None
    return why + [p for p in pushed if p][:1]


# The rule classes (docs/design/Arena.md, "Rule classes"): name -> check, or
# None for a class not implemented yet. A check takes (checker, step,
# parameter) and returns None (the fact holds) or a list of strings (what
# differed, then detail lines). It reads the checker's state only (find,
# value, the d structure); it never changes it.
RULE_CLASSES = {
    "cong": check_cong,
    "eval": check_eval,
    "ac": check_ac,
    "lin": check_lin,
    "slice": check_slice,
    "bool": check_bool,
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
        elif op == CONST_ARRAY:
            # indexed by its domain, the sort argument dropped (Dump's
            # (as const ...) term; Checker.const_array_domain)
            memo[m] = raw.mk(op, (prm,), kids[1:])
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


# --------------------------------------------------------------------------
# The term format (docs/design/ArenaFormat.md): its reader and the binding
# of the log to two term files. With read_json_log's d steps and Checker.do_d
# (ids, arity, sorts), this is the trust base of the terms binding.
# --------------------------------------------------------------------------

TERMS_HEADER = ["sea-terms", "1"]
_TTOK = re.compile(r'[ \t]+|"((?:[ !#-\[\]-~]|\\["\\]|\\x[0-9a-f]{2})*)"|([!#-~]+)')
_NAT = re.compile(r"0|[1-9][0-9]*")


def _tokens(line, fail):
    """The tokens of a line: (False, word) or (True, decoded name)."""
    out, i = [], 0
    while i < len(line):
        m = _TTOK.match(line, i)
        if not m:
            fail("bad character at column %d" % (i + 1))
        if m.group(1) is not None:
            raw = re.sub(
                r'\\(["\\]|x([0-9a-f]{2}))',
                lambda h: chr(int(h.group(2), 16)) if h.group(2) else h.group(1),
                m.group(1),
            )
            # bytes -> text as the log's JSON has it; injective on any bytes
            raw = raw.encode("latin-1").decode("utf-8", "surrogateescape")
            out.append((True, raw))
        elif m.group(2) is not None:
            if m.group(2).startswith(";"):
                break
            out.append((False, m.group(2)))
        i = m.end()
        if m.lastindex and i < len(line) and line[i] not in " \t":
            fail("no blank after the token at column %d" % (m.start() + 1))
    return out


def read_terms(data, src):
    """(d steps, root ids) of a term file (bytes)."""

    def fail(msg):
        raise Reject("terms.format", "%s:%d: %s" % (src, lineno, msg))

    def nat(tok):
        if tok[0] or not _NAT.fullmatch(tok[1]):
            fail("%r is not a natural number" % (tok[1],))
        return int(tok[1])

    steps, roots, sorts, header = [], [], {}, False
    lineno = 0
    try:
        text = data.decode("ascii")
    except UnicodeDecodeError:
        raise Reject("terms.format", "%s: not ASCII" % src) from None
    for lineno, line in enumerate(text.split("\n"), 1):
        t = _tokens(line, fail)
        if not t:
            continue
        if not header:
            if t != [(False, w) for w in TERMS_HEADER]:
                fail("no header %r" % " ".join(TERMS_HEADER))
            header = True
            continue
        if t[0] == (False, "assert"):
            if len(t) != 2:
                fail("assert takes one id")
            r = nat(t[1])
            if sorts.get(r) != "bool":
                fail("assert %d: not a defined node of sort bool" % r)
            roots.append(r)
            continue
        if len(t) < 3 or t[1][0] or t[2][0]:
            fail("a node line is: id op sort parameters arguments")
        s = Step("d", lineno)
        s.src = src
        s.id, s.op, s.sort = nat(t[0]), t[1][1], t[2][1]
        if not (
            s.sort in ("bool", "other")
            or (width(s.sort) and _NAT.fullmatch(s.sort[2:]))
        ):
            fail("%r is not a sort" % s.sort)
        rest = t[3:]
        if s.op in ("atom", "app"):
            if not rest or not rest[0][0]:
                fail("%s needs a quoted name" % s.op)
            s.text, rest = rest[0][1], rest[1:]
            if s.op == "app":
                s.op, s.opaque = s.text, True
        elif s.op == "num":
            if not rest:
                fail("num needs a value")
            s.val, rest = nat(rest[0]), rest[1:]
            if width(s.sort) and s.val >> width(s.sort):
                fail("%d does not fit %s" % (s.val, s.sort))
        elif s.op == "extract":
            if len(rest) < 2:
                fail("extract needs hi and lo")
            s.hi, s.lo, rest = nat(rest[0]), nat(rest[1]), rest[2:]
        s.args = tuple(nat(a) for a in rest)
        sorts.setdefault(s.id, s.sort)
        steps.append(s)
    if not header:
        raise Reject("terms.format", "%s: empty file" % src)
    return steps, roots


def load_terms(chk, steps):
    """The d steps of a term file into chk (its checks: ids, arity, sorts)."""
    for s in steps:
        chk.step = s
        chk.do_d(s)
    chk.step = None


def tree_key(chk, m, args):
    """The key of node m's tree, its arguments' tree ids given: (operator,
    sort, parameter, argument ids); a numeral's parameter is its value mod
    2^w. A foreign operator's sort is in it: the function symbol is (name,
    argument sorts, result sort)."""
    op, srt, prm = chk.op[m], chk.sort[m], chk.param[m]
    if op == "num":
        prm %= 1 << width(srt)
    return (op, srt, prm, args)


def term_ids(chk, table, keys, roots, args_of):
    """Interned ids of the terms of roots (one id per term: structural
    equality, sharing and node ids ignored) and the memo node -> id."""
    memo, stack, open_ = {}, list(roots), set()
    while stack:
        m = stack[-1]
        if m in memo:
            stack.pop()
            continue
        todo = [a for a in args_of(m) if a not in memo]
        if todo:
            if m in open_:
                raise Reject("q.cycle", "node %d contains itself" % m)
            open_.add(m)
            stack.extend(todo)
            continue
        stack.pop()
        key = tree_key(chk, m, tuple(memo[a] for a in args_of(m)))
        memo[m] = table.setdefault(key, len(table))
        if memo[m] == len(keys):
            keys.append(key)
    return [memo[r] for r in roots], memo


class Trees:
    """The trees of the two term files of a claim. They fix the sort of each
    foreign node and atom of the log (fix_sort), so that every node of the
    log has a known sort: a tree of the files has the files' sort, another
    foreign node the one result sort its symbol (name, argument sorts) has
    in the files."""

    def __init__(self):
        self.table, self.keys = {}, []
        self.memo = {}  # id(file checker) -> node -> tree id
        self.sorts = {}  # (op, parameter, argument ids) -> sorts in the files
        self.results = {}  # (foreign op, argument sorts) -> result sorts

    def add(self, fchk, nodes):
        """Interns the trees of the file checker's nodes; their memo."""
        _, memo = term_ids(fchk, self.table, self.keys, nodes, lambda n: fchk.dargs[n])
        for n, t in memo.items():
            op, (_, srt, prm, args) = fchk.op[n], self.keys[t]
            if op == "atom":
                self.sorts.setdefault((op, prm, args), set()).add(srt)
            elif op.startswith("opaque:"):
                # a const-array's domain is a function of its arguments
                self.sorts.setdefault((op, None, args), set()).add(srt)
                sig = (op, tuple(fchk.sort[a] for a in fchk.dargs[n]))
                self.results.setdefault(sig, set()).add(srt)
        self.memo[id(fchk)] = memo
        return memo

    def find(self, chk, n, tid):
        """The tree id of log node n in the files, or None."""
        args = tuple(tid.get(a) for a in chk.dargs[n])
        if None in args:
            return None
        return self.table.get(tree_key(chk, n, args))

    def fix_sort(self, chk, s, op):
        """The sort of the log's foreign node or atom s (d step, arguments
        defined): ? resolved, a known sort checked. A tree of the files has
        their sort (? is that sort; another sort is d.sort); a foreign node
        that is not, the one result sort of its symbol in the files.
        Otherwise ? is d.sort: a rule class would read an unfixed sort."""
        prm = s.text if op == "atom" else None
        args = tuple(chk.tid.get(a) for a in s.args)
        cand = set()
        if None not in args:
            cand = self.sorts.get((op, prm, args), set())
        what = "the term files' tree"
        if not cand and op != "atom":
            cand = self.results.get((op, tuple(chk.sort[a] for a in s.args)), set())
            what = "its symbol in the term files"
        if s.sort == "?":
            if len(cand) == 1:
                return next(iter(cand))
            chk.fail(
                "d.sort",
                "%s of sort ?: %s (arguments: %s)"
                % (
                    op,
                    "%s has the sorts %s" % (what, " ".join(sorted(cand)))
                    if cand
                    else "not in the term files, its sort is not fixed",
                    " ".join(chk.sort[a] for a in s.args) or "none",
                ),
            )
        if cand and s.sort not in cand:
            chk.fail(
                "d.sort",
                "%s of sort %s: %s has the sorts %s"
                % (op, s.sort, what, " ".join(sorted(cand))),
            )
        return s.sort


def bind_terms(kind, side, chk, roots, args_of, trees, fchk, froots):
    """The log's roots (through args_of) are the term file's roots: equal
    in number and, in order, the same terms (trees: the files' interned
    trees)."""
    keys = trees.keys
    mine, mm = term_ids(chk, trees.table, keys, roots, args_of)
    fm = trees.memo[id(fchk)]
    theirs = [fm[r] for r in froots]
    if len(mine) != len(theirs):
        raise Reject(
            kind,
            "the log has %d %s roots, the file %d" % (len(mine), side, len(theirs)),
        )
    for i, (a, b) in enumerate(zip(mine, theirs)):
        if a == b:
            continue
        m, f = roots[i], froots[i]
        while True:  # descend to the first difference
            ka, kb = keys[mm[m]], keys[fm[f]]
            am, af = args_of(m), fchk.dargs[f]
            j = next((j for j in range(len(am)) if mm[am[j]] != fm[af[j]]), None)
            if ka[:3] != kb[:3] or len(am) != len(af) or j is None:
                break
            m, f = am[j], af[j]

        def show(c, n, k, nargs):
            prm = "" if k[2] is None else " %s" % (k[2],)
            return "%s %s%s, %d arguments" % (k[0], c.sort[n], prm, nargs)

        raise Reject(
            kind,
            "%s root %d: log node %d (%s) is not file node %d "
            "(%s)"
            % (side, i, m, show(chk, m, ka, len(am)), f, show(fchk, f, kb, len(af))),
        )


def is_terms(data):
    """The file (bytes) is a term file: its first line that is not empty or
    a comment is the header (read_terms checks the rest)."""
    for line in data.split(b"\n"):
        w = line.split()
        if w and not w[0].startswith(b";"):
            return w == [b"sea-terms", b"1"]
    return False


def check_input_hash(args, meta, data):
    """The input by reference: --input is the file the log names by hash."""
    h = "sha256:" + hashlib.sha256(data).hexdigest()
    if h != meta["input-hash"]:
        raise Reject(
            "log.input-hash",
            "--input %s has %s, the log names "
            "%s (%s)" % (args.input, h, meta["input-hash"], meta["input"]),
        )


def check(args):
    meta = {}
    with open(args.log) as f:
        for _ in read_json_log(f, meta):
            break
    rules = None
    if args.rules:
        rules, premise_defs, machine = load_rules(args.rules, meta.get("rules"))
    chk = Checker(args.allow_unchecked, rules, programs=not args.no_programs)
    if args.rules:
        chk.premise_defs = premise_defs
        chk.machine = machine
    terms = None  # the term files: (bytes of input, bytes of output)
    if not args.unbound:
        with open(args.input, "rb") as f:
            din = f.read()
        with open(args.output, "rb") as f:
            doubt = f.read()
        kinds = [is_terms(d) for d in (din, doubt)]
        if kinds[0] != kinds[1]:
            raise Reject(
                "terms.format",
                "one of --input / --output is a term file, the other is not",
            )
        if kinds[0]:
            terms = (din, doubt)
    if terms is not None:
        # both files first: their trees fix the sorts of the log's foreign
        # nodes and atoms (Trees.fix_sort)
        ichk = Checker(closure=False)
        if "input" in meta:
            check_input_hash(args, meta, terms[0])
            # the input by reference: its nodes are the term file's lines
            ichk = chk
        isteps, iroots = read_terms(terms[0], args.input)
        osteps, oroots = read_terms(terms[1], args.output)
        load_terms(ichk, isteps)
        ochk = Checker(closure=False)
        load_terms(ochk, osteps)
        trees = Trees()
        imemo = trees.add(ichk, [s.id for s in isteps])
        trees.add(ochk, [s.id for s in osteps])
        if ichk is chk:
            chk.tid = dict(imemo)
        chk.trees = trees
    elif "input" in meta:
        raise Reject(
            "log.input-hash",
            "the log refers to the input term "
            "file %s: give it as --input" % meta["input"],
        )
    with open(args.log) as f:
        chk.run(read_json_log(f))
    q = chk.query
    bound = None
    if args.unbound:
        return chk, bound
    chk.step = q
    if terms is not None:
        try:
            bind_terms(
                "q.bind-in",
                "input",
                chk,
                q.ins,
                lambda m: chk.dargs[m],
                trees,
                ichk,
                iroots,
            )
            bind_terms(
                "q.bind-out",
                "output",
                chk,
                q.outs,
                lambda m: chk.cur[m],
                trees,
                ochk,
                oroots,
            )
        except Reject as r:
            chk.fail(r.kind, r.msg, r.detail)
        return chk, (args.input, args.output, "terms")
    canon = Canon()
    din = Dump(canon, din.decode(), "input.parse")
    doubt = Dump(canon, doubt.decode(), "output.parse")
    try:
        nary = args.nary_sums
        bind(chk, canon, din, q.ins, lambda m: chk.dargs[m], "q.bind-in", "input", nary)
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
    return chk, (args.input, args.output, "smt2")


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
    ap.add_argument(
        "--rules",
        help="the rule file the log's rule ids index (its hash must be the "
        "log header's): each e step with a rule id is replayed as an instance "
        "of its rule program",
    )
    ap.add_argument(
        "--no-programs",
        action="store_true",
        help="with --rules: check the rule classes only, not the programs",
    )
    ap.add_argument(
        "--require-proved",
        action="store_true",
        help="with --rules: a step of a rule whose obligation is not "
        "discharged (status other than %s) makes the verdict partial"
        % " / ".join(("builtin",) + PROVED_STATUSES),
    )
    ap.add_argument("--agent", action="store_true")
    a = ap.parse_args(argv)
    if a.agent:
        print(AGENT, end="")
        return 0
    if a.require_proved and not a.rules:
        print("arena-check: --require-proved needs --rules", file=sys.stderr)
        return 2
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
        "steps: d=%d e=%d x=%d merges=%d patches=%d f=%d"
        % (n["d"], n["e"], n["x"], n["merges"], n["patches"], n["f"])
    )
    for c in sorted(chk.by_class):
        print("rule.%s: %d" % (c, chk.by_class[c]))
    if chk.rules is not None or chk.n_prog["unchecked"]:
        print(
            "programs: replayed=%d builtin=%d unchecked=%d"
            % (chk.n_prog["program"], chk.n_prog["builtin"], chk.n_prog["unchecked"])
        )
    if chk.status:
        print(
            "obligations:%s"
            % "".join(" %s=%d" % kv for kv in sorted(chk.status.items()))
        )
    nun = sum(chk.unchecked.values())
    print(
        "unchecked: %d%s"
        % (nun, "".join(" %s=%d" % kv for kv in sorted(chk.unchecked.items())))
    )
    unproved = 0
    if a.require_proved:
        # steps not replayed (no rule id, --no-programs) count as unproved
        unproved = chk.n_prog["unchecked"] + sum(
            v for k, v in chk.status.items() if k not in PROVED_STATUSES + ("builtin",)
        )
        print("unproved: %d" % unproved)
    prem = sorted(chk.query.premises)
    print(
        "premises: %s"
        % (" ".join("%s:%s%s" % (k, nm, list(ns)) for k, nm, ns in prem) or "none")
    )
    if bound:
        print("binding: %s" % bound[2])
        print("bound: input=%s output=%s" % bound[:2])
        print("claim: input <=> output%s" % (" under the premises" if prem else ""))
    else:
        print("bound: no")
    print("verdict: %s" % ("ok" if bound and not nun and not unproved else "partial"))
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
