#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""arena-check: the forward checker of arena certificate logs.

Replays the log of an arena rewrite (docs/design/Arena.md, "Arena core",
"Log format") against the input and output queries, which it reads itself
from their term files (docs/design/ArenaFormat.md). It does not read
SMT-LIB. Trusted: this file only (the log reader, the union-find with
congruence closure, the rule classes, the term reader and the binding).
The arena, its import and export, its rules and heuristics, and the
converters between SMT-LIB and the term format are not trusted.
Algorithm and trust base: docs/design/Arena.md, "Forward checker". Run with --agent for the guide.
"""

import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
import threading
from types import SimpleNamespace

AGENT = """arena-check.py agent guide (plain, terse)

WHAT: checks the certificate log of an arena rewrite: every d / e / f / x /
q step in order, then that the log's claim (each input root equals its output
root) binds the input query to the output query, both read from their term
files (docs/design/ArenaFormat.md; files whose first line that is not empty
or a comment is `sea-terms 1`). SMT-LIB is not read: an --input / --output
that is not a term file is a usage error (status 2). A failed step names
its log line, the step, the rule and what differed.

WHY: the arena and its rules are not trusted; this checker is. An ok verdict
says: the output file is equivalent to the input file (the same
interpretations of the free symbols and foreign functions satisfy them).
How the files relate to an SMT-LIB query is outside the claim: the
converters (SMT-LIB to terms, terms to SMT-LIB) are untrusted.

BINDING: the input file's roots are, in order and as trees, the d structure
  of q.in; the output file's roots the current structure of q.out (ids and
  sharing ignored; numerals by value; a foreign app's result sort is part
  of its function symbol). The files fix the sort of every foreign node and
  atom of the log: ? becomes the files' sort of its tree (or the one result
  sort of its symbol), another sort is d.sort, and so is a ? the files do
  not fix. A log whose header has "input" / "input-hash" refers to the
  input term file: it has no d step of the input; --input must be that file
  (its sha256 must match), its node lines are read as the first d steps,
  and q.in must be the file's root ids, in order (by ids, not by tree).
  An app has at least one argument; a constant is an atom.

TYPICAL:
  arena-check.py run.log --input run.in.terms --output run.out.terms
  arena-check.py run.log --unbound            # the log alone: partial
  arena-check.py run.log ... --allow-unchecked bv.comm   # trust one label
  arena-check.py run.log ... --rules run.rules.json   # replay rule programs
  sea-rewrite-bench --family=bytes --scale=30 --arena --arena-log=out/b
  sea-rewrite-bench q.smt2 --arena --arena-log=out/q --arena-log-input-ref
  sea-arena-test emit merge out/m && arena-check.py out/m.log \\
      --input out/m.in.terms --output out/m.out.terms

RULE CLASSES (an e step's class: the rule file's class of its rule id, else
its "class" field, else the label's first dot-separated component; the
label is otherwise untrusted; every class is a sound check on its own):
  cong   a = b already follows by congruence and transitivity
  eval   both sides evaluate to one constant (SMT-LIB, numerals mod 2^w)
  ac(op) equal by associativity, commutativity, unit, zero, idempotence
         (and or bvand bvor), pair cancellation (xor bvxor), x with not x
         (and or; x a term or an op node flattened on that side) and the fold
         of numerals; a witness (adv: positions of b's terms in a's one-level
         flattened arguments) must match
  lin    one linear form mod 2^w (bvadd bvsub bvneg, bvnot as -x - 1, bvmul
         by a numeral);
         for an equation l = r: b true / false / an equation with the form
         of l - r up to sign; false also by low zero bits
  slice  one segment list (concat, extract, zero_ / sign_extend); for
         Boolean sides, each true / false or S = T with T all constant
         bits: both false, or one set of bit literals (term bit = value)
  bool   for an equation l = r: b is its push into the ites of l and r
         (cmp.ite-push: an ite tree over their conditions, each leaf the
         compare of its arms or that compare's decision); else agreement
         under every assignment of Boolean atoms (decision tree, ite of any
         sort, = by class, an order of one class or numeral with itself:
         strict false, else true; deeper nodes abstracted, depth 1..6, at
         most 4096 assignments per try; at each depth first with the nodes
         met from both sides as atoms, then with them opened)
  subst  a = and(a_1..a_n), b = and(b_1..b_n); adv [k]: the defining
         conjunct a_k is b_k's class; its pair (p, q) (= p q, iff p q),
         (l, false) (not l) or (a_k, true); every other a_i, b_i is equal
         under it: one class or constant, the pair either way, or one head
         and sort over such arguments (a_k false: both sides false).
         adv [k_1..k_m], m >= 2 (batch, in witness order): the pairs H_j
         are read from b_kj; a_kj equals b_kj under H_1..H_(j-1), every
         other a_i equals b_i under all of them (docs/design/SolveEqs.md)
  cmp    a and b are not / and / or of comparisons (orders, =, distinct) of
         numerals with views of one base term t: t, t + k, extract of
         either; decided over every value of t by a bit-serial automaton
         per comparison (ripple carry, compare from bit 0), all explored
         together (at most 4096 states per bit). A node the log has proved
         constant is read as that constant, or else by its operator
  ptr(c) the log's layer ptr-erasure: class c decides the sides as
         they are, else the sides erased (POINTERS)
  array  the log's layer arrays: one array rule of the first slice
         (ARRAYS), its index facts from one class, a cited ne / diff
         fact, the lin difference, or (ptr-erasure) the erased indices
An e step of an unknown class fails unless its label is given to
--allow-unchecked (then counted and reported).

ORACLE (untrusted, QA; docs/design/RewriteLog.md, "The oracle"):
  --oracle=z3 sends a step no class decides to z3 (--z3, default $SEA_Z3):
  `a != b` over the two sides' d trees, first cut at --oracle-depth (4;
  deeper nodes are constants of their class), then whole, each query
  bounded by --oracle-rlimit (z3's resource limit, 2000000). Atoms are
  constants, foreign operators uninterpreted functions over one sort U.
  unsat: accepted, counted in `oracle:`, the verdict at best partial;
  sat without a foreign symbol: e.oracle-refuted; unknown, the limit or
  sat with foreign symbols: e.oracle-undecided, unless the label is in
  --allow-unchecked (then unchecked). --oracle-on-fail also sends a step
  its class rejects (counted in `oracle-fallback:`); if the oracle does
  not accept it, it is rejected: --allow-unchecked never overrides a
  class rejection.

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

DROPS (w steps, docs/design/SolveEqs.md, "drop-def"; the final phase:
only d, w, x and q after the first w): {"t":"w","a":A,"b":B,"e":E,
"var":X} or "defs":[[E,X],..]: b is the root a with every occurrence of
each E (X = t or t = X, iff alike) replaced by true, when the E and the
X are distinct, no X (by symbol: name and sort) occurs in a t nor in a
outside the E, every path from a to each E is positive
(and, or, => consequent, ite branches; not and => antecedent flip; any
other position fails) and a has no users; a weak edge class(a) ->
class(b), at most one out of a class. At q each root's
input reaches its output by classes and weak edges; its hidden atoms are
the edges' X. They must be pairwise disjoint between roots and absent
from the other roots' inputs, the output and q's premises (q.hidden).
The claim is then output <=> exists hidden . input.

ACKERMANN (ack steps, docs/design/ArrayAckermann.md; layer arrays; the
final phase like w): {"t":"ack","a":A,"b":B,"body":Y,"arrays":[M..],
"reads":[[S,V,J]..],"lemmas":[L..]}: the arrays M occur in a only as the
array of the listed reads S; body is a with each S replaced by its cell
value V (reads share a V only when their indices are decided equal), J
is S's index with the reads below replaced; b is and(body, L..) (body
without lemmas), each L not(J_c = J_d) or V_c = V_d for two cells of one
array, every other pair of cells of one array decided distinct (the
array class's index decision); the V fresh (not in a, nor in any input
root or premise, nor in another root's output), the M not in b, a
without users. A weak edge hiding the M on the input side and the V on
the output side; the claim is then exists hidden-out . output <=> exists
hidden . input.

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
  layers: bv <name> ...             a version 2 log's layers
  ptr.defs: <n>                     (ptr-erasure) pointer nodes unfolded
  ptr.erased: <n>                   (ptr-erasure) ptr(c) steps decided only
                                    on the erased sides
  ptr.retried: <n>                  (ptr-erasure) steps of another class
                                    decided only on the erased sides
  programs: replayed=<n> builtin=<n> unchecked=<n>   (--rules, or rule ids)
  obligations: <status>=<n> ...     (--rules) e / f steps by their rule's
                                    obligation status (builtin: none)
  unproved: <n>                     (--require-proved)
  premises: none | assume:<name>[<nodes>] oblige:<name>[<nodes>] ...
  unchecked: <n> [<label>=<n> ...]  e steps trusted by --allow-unchecked
  oracle: <n> [<label>=<n> ...]     (--oracle) steps the oracle accepted
  oracle-fallback: <n> [...]        (--oracle-on-fail) of them, class-rejected
  oracle.calls: <n>                 (--oracle) z3 runs
  binding: terms                    (bound runs)
  bound: input=<file> output=<file> | no
  hidden: <name>:<sort> ...         (w steps) the projected atoms
  claim: input <=> output [under the premises]   (bound runs)
  claim: output <=> exists hidden . input [under the premises]   (w steps)
  ackermann: steps= cells= pairs= lemmas=   (ack steps)
  hidden-out: <name>:<sort> ...     (ack steps) the cell values
  claim: exists hidden-out . output <=> exists hidden . input   (ack steps)
  verdict: ok | partial | rejected  partial: unbound, unchecked steps,
                                    oracle steps, or unproved rules
                                    (--require-proved)
  error: [<kind>] line <n> <step>: <what differed>     (rejected)
  detail: <text>                    (rejected; optional lines)
Kinds: log.format log.order d.redefined d.arity d.sort d.dead-arg
  e.dead e.fact e.sort e.rule-unknown e.cong e.eval
  e.ac e.lin e.slice e.bool e.subst e.cmp e.ptr e.program e.rule-id e.cycle rules.hash rules.format
  e.oracle-refuted e.oracle-undecided
  f.fact f.dead f.sort f.rule-id f.rule-unknown f.lin f.program q.premise
  x.dead x.merge x.used q.shape q.dead q.class q.bind-in q.bind-out
  q.cycle w.shape w.def w.occurs w.polarity w.used w.phase q.hidden
  e.array terms.format terms.layer log.input-hash log.version log.layer
  ack.layer ack.def ack.shape ack.occurs ack.lemma ack.pair ack.used
  internal.

LAYERS (docs/design/RewriteLog.md, "Header"; ArenaFormat.md, "Versions and
layers"): a version 1 log or term file (`sea-terms 1`) is the bit-vector
core alone. Version 2 lists its layers: {"t":"arena","version":2,
"layers":["bv","ptr-erasure","arrays"]}, `sea-terms 2 bv arrays`. A layer
this checker does not support is refused (log.layer, terms.layer), as is
a term file with a layer its log does not list (terms.layer), or with a
pointer operator (an app named as in POINTERS below) and no ptr-erasure in
its header (terms.layer). The writers list the log's layers in the term
files: bv, ptr-erasure, arrays as the log has them. A file may list fewer
layers than its log (its claim is read with the layers it lists) but not
more.

ARRAYS: without the layer arrays, select, store, const-array and every
other foreign operator are uninterpreted (congruence only): app nodes of
the term format. With it (utils/arena_arrays.py), the sort
array<bvI,bvE> and select, store, const-array have the SMT-LIB meaning,
and the class array decides: read of a const-array, read over write (hit,
skip chains, undecided -> ite(i = j, v, select(M, j))), read over ite,
overwrite / squash, store over a const-array of its value, store of the
own read, ite of arrays (equal arms, constant condition), const = const.

POINTERS (layer ptr-erasure, docs/design/RewriteLog.md,
"Pointers"): a pointer operator means the bit-vector term the solver
boundary erases it to; pointer atoms and nodes have the sort bv<w>, the
integer arguments are atoms of sort other named by the integer:
  ptr-index, -nusw, -nuw (b, x1, s1, .., c, K)   b + sum xi*si + c + K
  offset (x1, s1, .., c, K)                       sum xi*si + c + K
  ptr-diff (p, q)                                 p - q
  addr ptr-to-int ptr-to-bits ptr-from-int ptr-from-bits (p)   p
  ptr-eq (p, q)                                   p = q
  overlap (p, n, q, m)        p = q (n = m = 1), true (n or m >= 2^w),
                              else (q - p) <u n or (p - q) <u m
  ptr-segment                 not defined (a step that needs it fails)
ptr(c), the class of a step at a pointer operator, runs c on the sides,
else erases each side over the current structure (each pointer node
replaced by its definition, stated as the fact n = def(n); the nodes
above rebuilt as nodes of the checker's own) and runs c on the erased
sides. In such a log a step of another class c that c rejects is checked
again by c on its erased sides (a plain class means: c, else c modulo
the erasure). Provenance and the -nusw / -nuw promises are not part of the
meaning: a step that needs them is rejected. Without the extension the
operators are uninterpreted and ptr(c) fails.

STEPS: x with "into" is a merge: the node and its survivor must be live
and equal by the log (x.merge otherwise); the node's uses move to the
survivor. x without "into" kills an unused node (x.used otherwise).

STATUS CODES: 0 ok or partial (and --agent, -h); 1 rejected, including
error: [internal] (a checker bug or exhausted memory); 2 usage error
(bad arguments, a missing file, an --input / --output that is not a term
file, such as an SMT-LIB dump).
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
        "var",
        "body",
        "arrays",
        "reads",
        "lemmas",
    )

    def __init__(self, kind, line):
        self.kind = kind
        self.line = line
        for s in Step.__slots__[2:]:
            setattr(self, s, None)

    def name(self):
        return "%s %s" % (
            self.kind,
            self.id if self.kind not in ("q", "w", "ack") else "",
        )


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
            if t != "arena" or type(o.get("version")) is not int:
                raise Reject(
                    "log.format",
                    'line %d: no header {"t":"arena","version":<n>}' % lineno,
                )
            if o["version"] not in (1, 2):
                raise Reject(
                    "log.version",
                    "line %d: version %d: this checker reads 1 and 2"
                    % (lineno, o["version"]),
                )
            header = True
            ref = [o.get(k) for k in ("input", "input-hash")]
            if ref != [None, None] and not all(isinstance(v, str) for v in ref):
                raise Reject(
                    "log.format",
                    "line %d: input and input-hash are a pair of strings" % lineno,
                )
            # the layers: version 1 is the bit-vector core alone; version 2
            # lists its layers, bv among them
            if o["version"] == 1:
                if "layers" in o or "ext" in o:
                    raise Reject(
                        "log.format",
                        "line %d: a version 1 header has no layers "
                        "(they need version 2)" % lineno,
                    )
                ext = []
            else:
                layers = o.get("layers")
                if (
                    not isinstance(layers, list)
                    or not all(isinstance(x, str) for x in layers)
                    or len(set(layers)) != len(layers)
                    or "bv" not in layers
                ):
                    raise Reject(
                        "log.format",
                        "line %d: version 2: layers is a list of distinct "
                        "strings with bv" % lineno,
                    )
                unknown = [x for x in layers if x not in LAYERS]
                if unknown:
                    raise Reject(
                        "log.layer",
                        "line %d: the log needs the layer%s %s, which this "
                        "checker does not support"
                        % (lineno, "s" if len(unknown) > 1 else "", ", ".join(unknown)),
                    )
                ext = [x for x in layers if x != "bv"]
            if meta is not None:
                for k in ("rules", "input", "input-hash"):
                    if isinstance(o.get(k), str):
                        meta[k] = o[k]
                meta["ext"] = set(ext)
                meta["version"] = o["version"]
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
        elif t == "w":
            s.a, s.b = _int(o, "a", lineno), _int(o, "b", lineno)
            d = o.get("defs", [[o.get("e"), o.get("var")]])
            single = ("e" in o) + ("var" in o)
            if ("defs" in o) == (single > 0) or single == 1 or not isinstance(d, list):
                raise Reject(
                    "log.format", "line %d: w needs e and var, or defs" % lineno
                )
            s.var = [_ids({"p": p}, "p", lineno) for p in d]
            if not s.var or any(len(p) != 2 for p in s.var):
                raise Reject("log.format", "line %d: w defs are [E, X] pairs" % lineno)
        elif t == "ack":
            s.a, s.b = _int(o, "a", lineno), _int(o, "b", lineno)
            s.body = _int(o, "body", lineno)
            s.arrays = _ids(o, "arrays", lineno)
            s.lemmas = _ids(o, "lemmas", lineno)
            r = o.get("reads")
            if not isinstance(r, list):
                raise Reject("log.format", "line %d: ack reads is a list" % lineno)
            s.reads = [_ids({"p": p}, "p", lineno) for p in r]
            if any(len(p) != 3 for p in s.reads):
                raise Reject(
                    "log.format", "line %d: ack reads are [S, V, J] triples" % lineno
                )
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

# The associative-commutative binary operators (lookup: a program's binary
# mk matches either argument order). concat is not one of them.
ASSOC = {"and", "or", "xor", "bvadd", "bvmul", "bvand", "bvor", "bvxor"}


def width(sort):
    """The width of a bit-vector sort string (bv<w>), else None."""
    if sort.startswith("bv") and sort[2:].isdigit() and int(sort[2:]) > 0:
        return int(sort[2:])
    return None


def known(sort):
    """A sort, not the log's unknown ?: bool, bv<w> or other (the one sort of
    every foreign value, ArenaFormat.md "Sorts"), or with the arrays
    extension array<bvI,bvE>."""
    return (
        sort in ("bool", "other")
        or width(sort) is not None
        or (ARRAYS is not None and ARRAYS.array_sort(sort) is not None)
    )


# The arrays extension (utils/arena_arrays.py), loaded by load_arrays for a
# log or term file that declares it; None otherwise.
ARRAYS = None
ARRAY_OPS = ("select", "store", "const-array")


def load_arrays():
    """Loads the arrays extension: its operators and its class `array`."""
    global ARRAYS
    if ARRAYS is None:
        # next to this file's real path (the source tree, also when it is
        # loaded as a module), else where an install keeps it:
        # <prefix>/bin/sea-arena-check -> <prefix>/share/sea-mlir/python
        here = os.path.dirname(os.path.realpath(__file__))
        for d in (here, os.path.join(here, "..", "share", "sea-mlir", "python")):
            d = os.path.normpath(d)
            if os.path.isfile(os.path.join(d, "arena_arrays.py")):
                if d not in sys.path:
                    sys.path.insert(0, d)
                break
        else:
            raise Usage(
                "no arena_arrays.py next to %s or in ../share/sea-mlir/python "
                "(the arrays layer needs it)" % here
            )
        import arena_arrays

        arena_arrays.install(
            SimpleNamespace(
                node_width=node_width,
                lin_diff=lin_diff,
                erase=erase,
                PtrUndefined=PtrUndefined,
                sorts_differ=sorts_differ,
                array_sort=arena_arrays.array_sort,
            )
        )
        OPS.update(arena_arrays.OPS)
        RULE_CLASSES.update(arena_arrays.CLASSES)
        ARRAYS = arena_arrays
    return ARRAYS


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
        # drop-def: the w steps' weak edges (a, b, var); after the first w
        # step only d, w and x steps may follow
        # ack steps add weak edges too, with the cell values hidden on the
        # output side: (a, b, input-side atoms, output-side atoms)
        self.weak = []
        self.hidden = None  # the union of the roots' hidden atoms, at q
        self.hidden_out = None  # the union of the output-side ones (ack)
        self.ack_stats = {"steps": 0, "cells": 0, "pairs": 0, "lemmas": 0}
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
        # the untrusted oracle (Oracle, --oracle): steps it accepted, per
        # label, those no class decides (oracle) and those a class rejected
        # (--oracle-on-fail: fallback)
        self.oracle = None
        self.by_oracle = {}
        self.by_fallback = {}
        # the log's layers beyond bv (header "layers"); ptr-erasure: the definitions
        # of the pointer operators (PTR_DEFS), unfolded by the ptr class into
        # nodes of the checker's own (negative ids, never a log id)
        self.ext = set()
        self.version = 1  # the log header's version
        self.internal = {}  # (op, sort, param, args) -> internal node
        self.next_internal = -1
        self.ptr_defs = 0  # pointer nodes unfolded (definitional facts)
        self.ptr_erased = 0  # ptr(c) steps decided on the erased sides
        self.erased_lin = False  # check_erased: decide compares by lin_decide
        self.ptr_retried = 0  # other steps decided on the erased sides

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
            # the function symbol: name and result sort; the argument sorts
            # are those of the argument classes
            return (op, s)
        if op in ARRAY_OPS:
            return ARRAYS.head(op, s)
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
        elif op in ARRAY_OPS and "arrays" not in self.ext:
            self.fail("d.arity", "operator %r needs the arrays extension" % op)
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

    def check_ptr_node(self, s, name, args, bad):
        """The layer ptr-erasure reserves the names of PTR_DEFS: a node
        named so is malformed (d.sort) unless its arguments are of the
        sorts of the operator and every argument of sort other is an
        integer atom. Sorts not yet known are not judged."""
        if not known(s.sort) or not all(known(a) for a in args):
            return
        ints = []
        for a, srt in zip(s.args, args):
            if srt == "other":
                v = None
                if self.op[a] == "atom":
                    v = int_of_name(self.param[a])
                if v is None:
                    bad(
                        "argument %d of the pointer operator is not an integer atom" % a
                    )
                ints.append(v)
        if not ptr_ok(name, ints, s.sort, args):
            bad("breaks the sort rules of the pointer operator")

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
            if not ("arrays" in self.ext and ARRAYS.array_sort(srt)):
                bad("not a sort")
        if op.startswith("opaque:"):
            if "ptr-erasure" in self.ext and op[len("opaque:") :] in PTR_DEFS:
                self.check_ptr_node(s, op[len("opaque:") :], args, bad)
            return
        if op in ARRAY_OPS:
            ARRAYS.check_sort(srt, op, args, bad)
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

    def phase(self):
        if self.weak:
            self.fail("w.phase", "a step after a w or ack step (the final phase)")

    def symbols(self, roots, args_of, stop=()):
        """The atom symbols (head) in the cones of roots, not below stop."""
        out, seen, stack = set(), set(), list(roots)
        while stack:
            m = stack.pop()
            if m in seen or m in stop:
                continue
            seen.add(m)
            if self.op[m] == "atom":
                out.add(self.head(m))
            stack.extend(args_of(m))
        return out

    def positive(self, a, es):
        """Every path from a to a node of es is positive: through and, or,
        the consequent of =>, ite branches; not and the antecedent of =>
        flip the polarity; any other position is mixed (0)."""
        seen, stack = set(), [(a, 1)]
        while stack:
            n, pol = stack.pop()
            if n in es:
                if pol != 1:
                    return False
                continue
            if (n, pol) in seen:
                continue
            seen.add((n, pol))
            op, args = self.op[n], self.cur[n]
            for i, m in enumerate(args):
                if (
                    op in ("and", "or")
                    or (op == "=>" and i == 1)
                    or (op == "ite" and i)
                ):
                    stack.append((m, pol))
                elif op == "not" or op == "=>":
                    stack.append((m, -pol))
                else:
                    stack.append((m, 0))
        return True

    def do_w(self, s):
        """drop-def: b is a with every E_j replaced by true, E_j = (X_j =
        t_j) positive in a, no X in any t_j nor in a outside the E_j, the
        E_j distinct, the X_j distinct symbols, a without users."""
        a, b = s.a, s.b
        es = {e: x for e, x in s.var}
        for n in [a, b] + [m for p in s.var for m in p]:
            self.live(n, "w.shape", "node")
        seen, stack = set(), [(a, b)]
        while stack:
            u, v = stack.pop()
            if (u, v) in seen or (u in es and self.op[v] == "true"):
                continue
            seen.add((u, v))
            cu, cv = self.cur[u], self.cur[v]
            if u in es or self.head(u) != self.head(v) or sorts_differ(self, u, v):
                self.fail("w.shape", "b is not a with the definitions replaced by true")
            if len(cu) != len(cv):
                self.fail("w.shape", "b is not a with the definitions replaced by true")
            stack.extend(zip(cu, cv))
        if any(self.find(w[0]) == self.find(a) for w in self.weak):
            self.fail("w.shape", "a second w step out of the class of node %d" % a)
        ts, syms = [], {self.head(x) for _, x in s.var if self.op[x] == "atom"}
        for e, x in s.var:
            if (
                self.op[x] != "atom"
                or self.op[e] not in ("=", "iff")
                or x not in self.cur[e]
            ):
                self.fail("w.def", "node %d is not = / iff with the atom %d" % (e, x))
            ts.append(self.cur[e][1] if self.cur[e][0] == x else self.cur[e][0])
        if len(es) != len(s.var) or len(syms) != len(s.var):
            self.fail("w.def", "the definitions or their atoms are not distinct")
        cur = lambda m: self.cur[m]  # noqa: E731
        if syms & (self.symbols(ts, cur) | self.symbols([a], cur, stop=es)):
            self.fail(
                "w.occurs", "a dropped atom occurs in a term or outside its definition"
            )
        if not self.positive(a, es):
            self.fail("w.polarity", "a definition is not positive in node %d" % a)
        # the checker's own nodes (negative ids) are not users in the log
        if any(u >= 0 for u in self.users[a]):
            self.fail("w.used", "node %d has users" % a)
        self.weak.append((a, b, [x for _, x in s.var], []))

    def do_ack(self, s):
        """The Ackermann reduction of base arrays (arena_arrays.check_ack):
        a weak edge class(a) -> class(b) hiding the arrays on the input
        side and the cell values on the output side."""
        if "arrays" not in self.ext:
            self.fail("ack.layer", "an ack step in a log without the layer arrays")
        if any(self.find(w[0]) == self.find(s.a) for w in self.weak):
            self.fail(
                "ack.shape", "a second weak step out of the class of node %d" % s.a
            )
        ins, outs = ARRAYS.check_ack(self, s)
        self.ack_stats["steps"] += 1
        self.weak.append((s.a, s.b, ins, outs))

    def do_e(self, s):
        self.phase()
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
            if self.oracle is not None:
                self.ask_oracle(s, self.by_oracle, None)
            elif s.rule not in self.allow:
                self.fail(
                    "e.rule-unknown",
                    "rule %s has no rule class "
                    "(--allow-unchecked %s trusts it)" % (s.rule, s.rule),
                )
            else:
                self.unchecked[s.rule] = self.unchecked.get(s.rule, 0) + 1
        else:
            why = check(self, s, param)
            if why and cls != "ptr" and "ptr-erasure" in self.ext:
                # in a ptr-erasure log a class means: c, else c on the
                # erased sides (RewriteLog.md, "Pointers")
                again = check_erased(self, s, cls, param)
                if again is None:
                    self.ptr_retried += 1
                    why = None
                else:
                    why = why + ["retry on the erased sides: %s" % again[0]]
            if why and self.oracle is not None and self.oracle.on_fail:
                self.ask_oracle(s, self.by_fallback, (cls, why))
            elif why:
                self.fail(
                    "e." + cls, "rule %s [%s]: %s" % (s.rule, cls, why[0]), why[1:]
                )
            else:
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

    def ask_oracle(self, s, counts, rejected):
        """An e step no class decides (or one a class rejected: rejected is
        (class, why)) goes to the untrusted oracle: valid counts it per
        label (the verdict is then at best partial); refuted rejects;
        undecided rejects unless the label is in --allow-unchecked and no
        class rejected the step (a trusted label never overrides a class's
        rejection)."""
        res, why = self.oracle.check(self, s.a, s.b)
        if res == "valid":
            counts[s.rule] = counts.get(s.rule, 0) + 1
            return
        what = "rule %s" % s.rule
        if rejected:
            what += " [%s: %s]" % (rejected[0], rejected[1][0])
        if res == "refuted":
            if "ptr-erasure" in self.ext:
                what += (
                    " (pointer operators uninterpreted; not a refutation of "
                    "the erasure)"
                )
            self.fail("e.oracle-refuted", "%s: the oracle finds a = b false" % what)
        if rejected is None and s.rule in self.allow:
            self.unchecked[s.rule] = self.unchecked.get(s.rule, 0) + 1
            return
        if rejected is not None:
            self.fail(
                "e.oracle-undecided",
                "%s: its class rejects it and the oracle does not decide it: "
                "%s" % (what, why),
            )
        self.fail(
            "e.oracle-undecided",
            "%s: no class decides it and the oracle does not: %s "
            "(--allow-unchecked %s trusts it)" % (what, why, s.rule),
        )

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
        self.phase()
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
        elif any(u >= 0 for u in self.users[n]):
            # the checker's own nodes (negative ids, ptr erasure) do not count
            users = sorted(u for u in self.users[n] if u >= 0)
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
        hid = []  # per root: its hidden atoms (heads), along the weak edges
        hout = []  # per root: its output-side hidden atoms (ack steps)
        weak = {self.find(a): (b, x, y) for a, b, x, y in self.weak}
        for i, (a, b) in enumerate(zip(s.ins, s.outs)):
            c, xs, ys, seen = self.find(a), set(), set(), set()
            while c != self.find(b) and c in weak and c not in seen:
                seen.add(c)
                nb, vs, ws = weak[c]
                xs.update(self.head(x) for x in vs)
                ys.update(self.head(y) for y in ws)
                c = self.find(nb)
            hout.append(ys)
            if c != self.find(b):
                self.fail(
                    "q.class",
                    "root %d: input %d and output %d are "
                    "not equal by the log" % (i, a, b),
                )
            hid.append(xs)
        if self.weak:
            darg, cur = (lambda m: self.dargs[m]), (lambda m: self.cur[m])
            for i, xs in enumerate(hid):
                for j, r in enumerate(s.ins):
                    if j != i and xs & (hid[j] | self.symbols([r], darg)):
                        self.fail(
                            "q.hidden", "a hidden atom of root %d in root %d" % (i, j)
                        )
            self.hidden = set().union(*hid)
            pnodes = [m for _, _, ns in s.premises for m in ns if m in self.op]
            if self.hidden & (self.symbols(s.outs, cur) | self.symbols(pnodes, darg)):
                self.fail("q.hidden", "a hidden atom in the output or a premise")
            # output-side atoms: fresh (in no input root), one root's own
            # (pairwise disjoint, in no other output root), in no premise
            insyms = self.symbols(s.ins, darg)
            for i, ys in enumerate(hout):
                if ys & (insyms | self.symbols(pnodes, darg)):
                    self.fail(
                        "q.hidden",
                        "an output-side hidden atom of root %d "
                        "in an input root or a premise" % i,
                    )
                for j, r in enumerate(s.outs):
                    if j != i and ys & (hout[j] | self.symbols([r], cur)):
                        self.fail(
                            "q.hidden",
                            "an output-side hidden atom of root %d in root %d" % (i, j),
                        )
            self.hidden_out = set().union(*hout)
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
            c = class_const(self, m)
            if c is not None:
                memo[m] = c[1]
                stack.pop()
                continue
            op, args = self.op[m], self.dargs[m]
            if args and op in OPS:
                self.sorted_node(m)
            if op == "ite":
                c = memo.get(args[0])
                if c is None:
                    c = class_const(self, args[0])
                    c = None if c is None else c[1]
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

    def sorted_node(self, m):
        """Node m's arguments (dargs) have the sorts its operator takes
        (check_sort): values are computed and compared with their sorts.
        The d steps check this already; a rule class run on other
        structures (a view) is checked here."""
        p = Step("d", self.step.line if self.step else 0)
        p.sort, p.args = self.sort[m], self.dargs[m]
        if self.op[m] == "extract":
            p.hi, p.lo = self.param[m]
        self.check_sort(p, self.op[m])

    def blocked(self, n):
        """n is a leaf without a value: evaluation stops there."""
        return not self.dargs[n] and self.const[self.find(n)] is None

    def describe(self, n):
        return "node %d (%s %s)" % (n, self.op[n], self.sort[n])

    def mk_internal(self, op, sort, param, args):
        """A node of the checker's own (a negative id; the ptr class's
        erasure): defined over live nodes, with congruence, never in a
        binding. One node per (op, sort, param, arguments)."""
        key = (op, sort, param, tuple(args))
        n = self.internal.get(key)
        if n is not None:
            return n
        n = self.next_internal
        self.next_internal -= 1
        self.internal[key] = n
        self.op[n], self.sort[n], self.param[n] = op, sort, param
        self.dargs[n] = list(args)
        self.dline[n] = self.step.line if self.step else 0
        self.cur[n] = list(args)
        self.users[n] = {}
        for i, a in enumerate(args):
            self.users[a].setdefault(n, []).append(i)
        if op not in ("true", "false", "num") and not op.startswith("opaque:"):
            self.sorted_node(n)
        if self.closure:
            self.congruence_add(n)
        return n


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
    # ptr(<class>): the parameter is a class, which may have its own
    m = re.fullmatch(r"ptr\(([a-z]+(?:\([^()]*\))?)\)", label)
    if m:
        return "ptr", m.group(1)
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
    why = sides_sorted(chk, s)
    if why:
        return why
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
# Rule programs in check mode (docs/design/Arena.md, "The BV slice"): the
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


def class_sort(chk, n):
    """The sort of n: its d sort if known, else its class's (or None)."""
    s = chk.sort[n]
    return s if known(s) else chk.csort[chk.find(n)]


def class_const(chk, n):
    """(sort, value) of the constant of n's class, or None. A constant is
    read with its sort (bool, or bv<w> with a value below 2^w): 3 of bv8
    is not 3 of bv16, true is not 1 of bv1. A class whose constant is not
    of n's sort is e.sort (the log's sort checks keep every class of one
    sort; a rule class run on other structures reaches this)."""
    r = chk.find(n)
    c = chk.const[r]
    if c is None:
        return None
    cs, ns = chk.csort[r], chk.sort[n]
    if cs is None or (known(ns) and ns != cs) or isinstance(c, bool) != (cs == "bool"):
        chk.fail(
            "e.sort",
            "%s is in a class of the constant %r of sort %s" % (chk.describe(n), c, cs),
        )
    return cs, c


def sorts_differ(chk, x, y):
    """Why nodes x and y may not be compared (both sorts known and
    different), or None."""
    sx, sy = class_sort(chk, x), class_sort(chk, y)
    if sx is not None and sy is not None and sx != sy:
        return "%s and %s are of different sorts" % (chk.describe(x), chk.describe(y))
    return None


def sides_sorted(chk, s):
    """A rule class step's sides are of one sort: None, else why not (the
    e step checks the d sorts; this also covers a class run on other
    structures)."""
    why = sorts_differ(chk, s.a, s.b)
    return ["a and b: " + why] if why else None


def class_num(chk, n):
    """The numeral value of n's class (an int), or None."""
    c = class_const(chk, n)
    return c[1] if c is not None and c[0] != "bool" else None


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
                r = lin_diff(chk, N[x[0]], N[x[1]], nots=False)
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
    bvxor), x with not x (and, or; x a term or a flattened node of op), and
    the fold of its numerals. Both sides are flattened through op. A witness
    (adv: positions of b's terms in a's one-level flattened arguments) must
    match when given."""
    if op is None:
        return ["class ac needs its operator: ac(<op>)"]
    if op not in AC_UNIT and op != "bvand":
        return ["ac(%s): not an AC operator" % op]
    a, b = s.a, s.b
    if chk.op[a] != op:
        return ["a %s is not a %s" % (chk.describe(a), op)]
    why = sides_sorted(chk, s)
    if why:
        return why
    isbool = op in ("and", "or", "xor")
    w = None if isbool else node_width(chk, a)
    if not isbool and w is None:
        return ["a has no width"]
    m = 0 if isbool else (1 << w) - 1
    unit = m if op == "bvand" else AC_UNIT[op]
    srt = "bool" if isbool else "bv%d" % w

    def const(n):
        """The constant of a term of op (its sort srt; a term of another
        sort is e.sort), or None."""
        ns = class_sort(chk, n)
        if ns is not None and ns != srt:
            chk.fail(
                "e.sort", "%s is a term of %s of sort %s" % (chk.describe(n), op, srt)
            )
        c = class_const(chk, n)
        return None if c is None else c[1]

    def flat(n):
        # the terms, and the classes of the op nodes opened (n's too);
        # a node on the path of its own flattening is a cycle in the
        # current structure (the e.cycle check should have refused it)
        out, stack, onpath, opened = [], [(n, False)], set(), set()
        while stack:
            x, leave = stack.pop()
            if leave:
                onpath.discard(x)
            elif chk.op[x] == op:
                opened.add(chk.find(x))
                if x in onpath:
                    chk.fail("e.cycle", "node %d is its own argument" % x)
                onpath.add(x)
                stack.append((x, True))
                stack.extend((y, False) for y in reversed(chk.cur[x]))
            else:
                out.append(x)
        return out, opened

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

    def nf(items, opened):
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
            # x with not x. x is a term, or an op node opened on this side:
            # its terms are among the side's, so the side implies x (and;
            # x implies the side for or), and not x likewise
            cs = opened.union(cls)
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

    (fa, oa), (fb, ob) = flat(a), flat(b)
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
        # one term left, and that term is a node of op below the opened
        # level ((t + c) + -c with t a sum): the witness lists b itself,
        # not b's arguments
        i0 = s.adv[0]
        if len(s.adv) == 1 and 0 <= i0 < len(f1) and chk.find(f1[i0]) == chk.find(b):
            bt = [b]
        if len(bt) != len(s.adv) or len(set(s.adv)) != len(s.adv):
            return ["the witness does not list b's %d terms once each" % len(bt)]
        for k, (t, i) in enumerate(zip(bt, s.adv)):
            if not 0 <= i < len(f1) or chk.find(f1[i]) != chk.find(t):
                return ["witness %d: position %d of a is not b's term %d" % (k, i, t)]
    # first without the opened nodes: a side that opens x and one that lists
    # x's terms beside not x (one level flattened) have the same terms
    na, nb = nf(fa, set()), nf(fb, set())
    if na != nb and nf(fa, oa) != nf(fb, ob):
        return ["a and b differ as %s terms: %r vs %r" % (op, na, nb)]
    return None


def lin_form(chk, n, w, memo, nots=True):
    """n as a linear form mod 2^w: ({class: (coef, node)}, constant), read
    through bvadd, bvsub, bvneg, bvnot (two's complement: ~x = -x - 1) and
    bvmul by a numeral; any other term is a leaf of coefficient 1. nots=False:
    bvnot is a leaf (the lindiff builtin, as Machine::linDiff). A memo holds
    the forms of one reading."""
    m = (1 << w) - 1
    stack = [(n, False)]
    opened = set()
    while stack:
        x, done = stack.pop()
        if x in memo:
            continue
        c = class_num(chk, x)
        if c is not None:
            if node_width(chk, x) != w:
                chk.fail(
                    "e.sort",
                    "%s in a linear form of width %d" % (chk.describe(x), w),
                )
            memo[x] = ({}, c & m)
            continue
        op, args = chk.op[x], chk.cur[x]
        lin = (
            op in ("bvadd", "bvsub", "bvneg")
            or (nots and op == "bvnot")
            or (
                op == "bvmul" and sum(1 for y in args if class_num(chk, y) is None) <= 1
            )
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
        elif op in ("bvneg", "bvnot"):
            signs = [-1]
        terms, const = {}, (-1 if op == "bvnot" else 0) & m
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


def lin_diff(chk, a, b, nots=True):
    """The lindiff builtin: (t, c) with lin(a) - lin(b) = sum c_k x_k + c
    (mod 2^w) and t = min(w, tz(c_k)), so a - b = c (mod 2^t); None unless a
    and b are bit-vectors of one known width. The lin fact class reads bvnot
    (nots); the builtin does not, as the arena's (Machine::linDiff), with
    leaves by class and class constants as numerals."""
    w = node_width(chk, a)
    if w is None or node_width(chk, b) != w:
        return None
    memo = {}
    terms, c, _ = lin_sub(
        lin_form(chk, a, w, memo, nots), lin_form(chk, b, w, memo, nots), w
    )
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
    why = sides_sorted(chk, s)
    if why:
        return why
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
    if w is None or node_width(chk, r) != w:
        return ["a is not an equation of bit-vectors of one width"]
    memo = {}
    da = lin_sub(lin_form(chk, l, w, memo), lin_form(chk, r, w, memo), w)
    m = (1 << w) - 1
    if chk.op[b] == "=" and [node_width(chk, x) for x in chk.cur[b]] == [w, w]:
        # b's own equation, also when b's class is a constant already (a
        # node made again with the structure of one that a later step
        # decided: the class reads the decision, b's term does not)
        lb, rb = chk.cur[b]
        db = lin_sub(lin_form(chk, lb, w, memo), lin_form(chk, rb, w, memo), w)
        neg = ({cl: (-co) & m for cl, co in db[0].items()}, (-db[1]) & m)
        if (da[0], da[1]) in ((db[0], db[1]), neg):
            return None
    cb = class_const(chk, b)
    cb = None if cb is None else cb[1]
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
        if seg_width(g) == 0:  # an extension by 0 adds no bits
            continue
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


def seg_eq_lits(chk, n, memo):
    """A Boolean n as an equation against a constant (docs/design/Arena.md,
    "Equations of extensions"): None when n is outside the fragment, False
    when n is false in every interpretation, else the frozenset of its bit
    literals ((class, bit), value) (true: the empty set). n is a Boolean
    constant (by class), or S = T with S and T bit-vectors of one width and
    the segment list of T, or else of S, all constant bits. Bit j of the
    other side's segment list against bit j of the constant: two constant
    bits that differ make it False; bit i of a term class c gives the
    literal ((c, i), value); one term bit required 0 and 1 makes it False."""
    c = class_const(chk, n)
    if c is not None:
        if c[0] != "bool":
            return None
        return frozenset() if c[1] else False
    if chk.op[n] != "=" or len(chk.cur[n]) != 2:
        return None
    x, y = chk.cur[n]
    w = node_width(chk, x)
    if w is None or node_width(chk, y) != w:
        return None
    sx, sy = segments(chk, x, memo), segments(chk, y, memo)
    if any(g[0] != "k" for g in sy):
        sx, sy = sy, sx
    if any(g[0] != "k" for g in sy):
        return None
    k = 0
    for g in sy:
        k = (k << g[2]) | g[1]
    lits, base = {}, 0
    for g in reversed(sx):
        gw = seg_width(g)
        kb = (k >> base) & ((1 << gw) - 1)
        if g[0] == "k":
            if g[1] != kb:
                return False
        else:
            for i in range(gw):
                b = (kb >> i) & 1
                if lits.setdefault((g[1], g[3] + i), b) != b:
                    return False
        base += gw
    return frozenset(lits.items())


def check_slice(chk, s, param):
    """Bit-vector a and b have one list of segments: concatenations,
    extracts and extensions read as slices of terms and constant bits.
    Boolean a and b: each is an equation against a constant (seg_eq_lits);
    both are false, or both have one set of bit literals."""
    why = sides_sorted(chk, s)
    if why:
        return why
    if class_sort(chk, s.a) == "bool" or class_sort(chk, s.b) == "bool":
        memo = {}
        la, lb = seg_eq_lits(chk, s.a, memo), seg_eq_lits(chk, s.b, memo)
        if la is None or lb is None:
            return ["a or b is not an equation against a constant"]
        if la is False or lb is False:
            if la is lb:
                return None
            return ["one side is false, the other is not"]
        if la != lb:
            return [
                "the bit literals differ: %r vs %r" % (sorted(la)[:6], sorted(lb)[:6])
            ]
        return None
    w = node_width(chk, s.a)
    if w is None or node_width(chk, s.b) != w:
        return ["a and b are not bit-vectors of one width"]
    memo = {}
    sa, sb = segments(chk, s.a, memo), segments(chk, s.b, memo)
    if sa != sb:
        return ["the segment lists differ: %r vs %r" % (sa[:6], sb[:6])]
    return None


def lin_decide(chk, l, r):
    """l = r decided by the linear difference (lin_diff): True if l - r is
    0, False if it is not 0 mod 2^t (t the least trailing-zero count of its
    coefficients), else None; None also for nodes that are not bit-vectors
    of one width. Exact: the compare's value in every interpretation."""
    w = node_width(chk, l)
    if w is None or node_width(chk, r) != w:
        return None
    d = lin_diff(chk, l, r)
    if d is None:
        return None
    t, c = d
    if t == w:
        return c % (1 << w) == 0
    if c % (1 << t):
        return False
    return None


BOOL_LEAVES = 4096
# The orders the bool class decides when both arguments are one value
# (check_bool): operator -> its truth on equal arguments.
BOOL_ORDERS = {
    "bvult": False,
    "bvugt": False,
    "bvslt": False,
    "bvsgt": False,
    "bvule": True,
    "bvuge": True,
    "bvsle": True,
    "bvsge": True,
}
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
    true on one class, false on two distinct constants of one sort, or by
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
        c = class_const(chk, n)
        return None if c is None else c[1]

    def decide(l, r):
        why = sorts_differ(chk, l, r)
        if why:
            chk.fail("e.sort", "ite-push: a compare of %s" % why)
        if find(l) == find(r):
            return True
        cl, cr = class_const(chk, l), class_const(chk, r)
        if cl is not None and cr is not None and cl != cr:
            return False
        d = decided.get(frozenset((val(l), val(r))))
        if d is None and chk.erased_lin:
            d = lin_decide(chk, l, r)
        return d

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


LIN_OPS = ("bvadd", "bvsub", "bvneg", "bvnot", "bvmul")


def value_node(chk, v, lnode):
    """A node of check_bool's value v (('c', class): the node it was read
    from, lnode; ('k', sort, value): a numeral of a bit-vector sort), or
    None."""
    if v[0] == "c":
        return lnode.get(v[1], v[1])
    if v[0] == "k" and width(v[1]):
        return chk.mk_internal("num", v[1], v[2], [])
    return None


def lin_vals(chk, x, y, decided, lnode):
    """The compare of two values of check_bool (('c', class) or ('k', sort,
    value)) decided by lin_decide, recorded in decided; None if undecided."""
    nx, ny = value_node(chk, x, lnode), value_node(chk, y, lnode)
    if nx is None or ny is None:
        return None
    d = lin_decide(chk, nx, ny)
    if d is not None:
        decided[frozenset((x, y))] = d
    return d


def lin_key(chk, x, y, lnode):
    """The atom of x = y by its linear difference: ("lin", w, terms, c) for
    x - y = sum terms + c (mod 2^w), the sign chosen canonically (x - y = 0
    iff y - x = 0); None unless both are bit-vector values of one width.
    Sound as an atom: two compares of one key are one truth value in every
    interpretation."""
    nx, ny = value_node(chk, x, lnode), value_node(chk, y, lnode)
    if nx is None or ny is None:
        return None
    w = node_width(chk, nx)
    if w is None or node_width(chk, ny) != w:
        return None
    memo = {}
    terms, c, _ = lin_sub(lin_form(chk, nx, w, memo), lin_form(chk, ny, w, memo), w)
    m = (1 << w) - 1
    pos = (tuple(sorted(terms.items())), c)
    neg = (tuple(sorted((k, -v & m) for k, v in terms.items())), -c & m)
    return ("lin", w) + min(pos, neg)


class NeedAtom(Exception):
    def __init__(self, key):
        super().__init__(key)
        self.key = key


def check_bool(chk, s, param):
    """a = b by ite_push (a or b an equation, the other its push into the
    ites of its sides), else: a and b agree under every assignment of their
    Boolean atoms, a decision tree over the atoms met while evaluating
    both. Interpreted: not and or xor => iff, ite (of any sort: its value
    is a leaf's class or constant), = (bool: iff; otherwise true on one
    class, false on two distinct constants of one sort, else the atom
    {value, value}), the literals, the constants of classes, an order
    (bvult .. bvsge) whose two arguments are one class or one numeral
    (strict: false, else true). Any other Boolean node is an atom (its
    class), and so is every node below depth D (iterative deepening, D = 1..
    BOOL_DEPTH: a common subterm need not be opened). At each depth the
    first try also keeps as atoms the nodes within depth D + 1 of both a
    and b (a subterm both sides share, such as a wide condition, is then
    not expanded); the second opens them. Atoms are independent
    variables, so agreement over all assignments implies equality (an
    abstraction loses completeness, never soundness). At most BOOL_LEAVES
    assignments per try. The facts the step cites (ne, diff atoms of f
    steps) decide the compares of their two values: ne false, diff true on
    a difference 0 mod 2^w, false otherwise (sound: each fact was checked
    when stated). A rejection adds the first leaf at which ite_push
    failed as a detail line."""

    def val(n):
        """A non-Boolean value: ("k", sort, constant) or ("c", class)."""
        c = class_const(chk, n)
        return ("k",) + c if c is not None and c[0] != "bool" else ("c", chk.find(n))

    def vsort(v):
        if isinstance(v, bool):
            return "bool"
        return v[1] if v[0] == "k" else chk.csort[v[1]]

    why = sides_sorted(chk, s)
    if why:
        return why
    decided = {}  # frozenset of two values -> truth of their compare
    lnode = {}  # class -> a node of it check_bool read (value_node)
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
        # a numeral as a truth value is ill-sorted; not an atom (no
        # assignment of atoms would give it a truth value)
        chk.fail("e.sort", "the numeral %d of sort %s as a truth value" % (v[2], v[1]))

    def evb(n, asg, memo):
        return truth(ev(n, asg, memo))

    def ev(n, asg, memo):
        if n in memo:
            return memo[n]
        r = chk.find(n)
        c = class_const(chk, n)
        op, args = chk.op[n], chk.cur[n]
        if c is not None:
            v = c[1] if c[0] == "bool" else ("k",) + c
        elif n not in opened:
            if is_bool(n):
                key = ("n", r)
                if key not in asg:
                    raise NeedAtom(key)
                v = asg[key]
            else:
                v = ("c", r)
                # the node the value is read from (a linear one preferred:
                # lin_key reads the class through it)
                if r not in lnode or chk.op[n] in LIN_OPS:
                    lnode[r] = n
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
            sx, sy = vsort(x), vsort(y)
            if sx is not None and sy is not None and sx != sy:
                chk.fail(
                    "e.sort",
                    "%s compares values of sorts %s and %s" % (chk.describe(n), sx, sy),
                )
            if isinstance(x, bool) or isinstance(y, bool):
                v = truth(x) == truth(y)
            elif x == y:
                v = True
            elif x[0] == "k" and y[0] == "k":
                v = False
            elif frozenset((x, y)) in decided:
                v = decided[frozenset((x, y))]
            elif chk.erased_lin and lin_vals(chk, x, y, decided, lnode) is not None:
                v = decided[frozenset((x, y))]
            else:
                # one atom per linear difference x - y (up to sign): x + k =
                # y + k is x = y
                key = (chk.erased_lin and lin_key(chk, x, y, lnode)) or ("eq",) + tuple(
                    sorted([x, y])
                )
                if key not in asg:
                    raise NeedAtom(key)
                v = asg[key]
            if op == "distinct":
                v = not v
        elif op in BOOL_ORDERS and len(args) == 2 and val(args[0]) == val(args[1]):
            # an order of one value with itself (one class, or one numeral):
            # x < x is false, x <= x true, unsigned and signed; an order of
            # two other values stays an atom
            v = BOOL_ORDERS[op]
        elif is_bool(n):
            key = ("n", r)
            if key not in asg:
                raise NeedAtom(key)
            v = asg[key]
        else:
            v, rn = ("c", r), n
            if op in LIN_OPS and chk.erased_lin:
                # linear arithmetic over ites: the node over its arguments'
                # values (the arms the assignment selects), read by lin_key
                vs = [value_node(chk, ev(y, asg, memo), lnode) for y in args]
                if None not in vs and vs != list(args):
                    e = chk.mk_internal(op, chk.sort[n], chk.param[n], vs)
                    k = class_const(chk, e)
                    v = ("k",) + k if k is not None else ("c", chk.find(e))
                    rn = e
            if v[0] == "c" and (v[1] not in lnode or chk.op[rn] in LIN_OPS):
                lnode[v[1]] = rn
        memo[n] = v
        return v

    def within(rounds, roots):
        seen, frontier = set(), roots
        for _ in range(rounds):
            nxt = []
            for n in frontier:
                if n not in seen:
                    seen.add(n)
                    nxt.extend(chk.cur[n])
            frontier = nxt
        return seen

    def tries():
        # the nodes within depth of a or b are opened, the others are atoms
        # (one treatment per node, so a node met twice is one atom); first
        # without the nodes met from both sides (within depth + 1 of a and
        # of b): each is an atom then
        for depth in range(1, BOOL_DEPTH + 1):
            opened = within(depth + 1, [s.a, s.b])
            both = within(depth + 2, [s.a]) & within(depth + 2, [s.b])
            if opened & both:
                yield depth, opened - both
            yield depth, opened

    why = None
    asg_now = [{}]
    for depth, now in tries():
        opened = now  # read by ev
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
                for bit in (False, True):
                    d = dict(asg)
                    d[e.key] = bit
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


def check_subst(chk, s, param):
    """a = and(a_1..a_n), b = and(b_1..b_n), and the defining conjunct a_k
    (k = adv[0]) is in b_k's class. Its hypothesis pair: (p, q) for a_k
    `= p q` or `iff p q`, (l, false) for `not l`, else (a_k, true). Every
    other pair a_i, b_i is equal under it (eqh: one class or one constant,
    the hypothesis pair either way, or one head and sort over eqh
    arguments; memoized per pair, so linear in the pairs met). Sound: a_k
    false makes both sides false; a_k true makes the pair equal, so every
    a_i equals b_i by congruence. a = b is a plain equality."""
    a, b = s.a, s.b
    if chk.op[a] != "and" or chk.op[b] != "and":
        return ["a %s and b %s are not both and" % (chk.describe(a), chk.describe(b))]
    xs, ys = chk.cur[a], chk.cur[b]
    if len(xs) != len(ys):
        return ["a has %d conjuncts, b has %d" % (len(xs), len(ys))]
    if s.adv and len(s.adv) >= 2:
        return check_subst_batch(chk, s, xs, ys)
    if not s.adv or len(s.adv) != 1 or not 0 <= s.adv[0] < len(xs):
        return ["the witness (adv) is not one conjunct index k < %d" % len(xs)]
    k = s.adv[0]
    d = xs[k]
    if chk.find(d) != chk.find(ys[k]):
        return ["conjunct %d: %s and %s are not one class" % (k, d, ys[k])]
    eqh, hyps = subst_eqh(chk)
    hyps.add(subst_pair(chk, d))
    for i, (x, y) in enumerate(zip(xs, ys)):
        why = i != k and eqh(x, y)
        if why:
            return ["conjunct %d: %s" % (i, why)]
    return None


def subst_key(chk, n):
    c = class_const(chk, n)
    return ("k",) + c if c is not None else ("c", chk.find(n))


def subst_pair(chk, d):
    """The hypothesis pair of a conjunct d: (p, q) of `= p q` or `iff p q`,
    (l, false) of `not l`, else (d, true); by keys."""
    if chk.op[d] in ("=", "iff"):
        return frozenset(subst_key(chk, x) for x in chk.cur[d])
    if chk.op[d] == "not":
        return frozenset((subst_key(chk, chk.cur[d][0]), ("k", "bool", False)))
    return frozenset((subst_key(chk, d), ("k", "bool", True)))


def subst_eqh(chk):
    """eqh and its hypothesis set (the caller adds pairs, never removes):
    x and y are one class or constant, a hypothesis pair either way, or one
    head and sort over eqh arguments. Successes are memoized, which stays
    valid while the set only grows."""
    hyps, done = set(), set()

    def eqh(x, y):
        kx, ky = subst_key(chk, x), subst_key(chk, y)
        if (x, y) in done or kx == ky or frozenset((kx, ky)) in hyps:
            return None
        ax, ay = chk.cur[x], chk.cur[y]
        if chk.head(x) != chk.head(y) or sorts_differ(chk, x, y) or len(ax) != len(ay):
            return (
                "%s and %s: not one class, not the hypothesis pair %s, not one head"
                % (
                    chk.describe(x),
                    chk.describe(y),
                    sorted(map(sorted, hyps), key=str),
                )
            )
        for u, v in zip(ax, ay):
            why = eqh(u, v)
            if why:
                return why
        done.add((x, y))
        return None

    return eqh, hyps


def check_subst_batch(chk, s, xs, ys):
    """adv [k_1..k_m], m >= 2, in witness order. H_j: the pair of b_kj (as
    the single class reads a conjunct). Each a_kj equals b_kj under H_<j
    (in increasing j), then every other a_i equals b_i under all of H.
    Successes only are memoized: H only grows along that order. Sound: if
    all H_j hold, a = b by congruence; else for the least false H_j, a_kj
    = b_kj (it used H_<j only) is false, so a and b are both false."""
    ks = list(s.adv)
    if len(set(ks)) != len(ks) or not all(0 <= k < len(xs) for k in ks):
        return ["the witness (adv) is not distinct conjunct indices < %d" % len(xs)]
    eqh, hyps = subst_eqh(chk)
    for j, k in enumerate(ks):
        why = eqh(xs[k], ys[k])
        if why:
            return ["definition %d (witness %d) under H_<%d: %s" % (k, j, j, why)]
        hyps.add(subst_pair(chk, ys[k]))
    for i, (x, y) in enumerate(zip(xs, ys)):
        why = i not in ks and eqh(x, y)
        if why:
            return ["conjunct %d: %s" % (i, why)]
    return None


CMP_REL = {
    "bvult": "lt",
    "bvule": "le",
    "bvugt": "gt",
    "bvuge": "ge",
    "bvslt": "lt",
    "bvsle": "le",
    "bvsgt": "gt",
    "bvsge": "ge",
    "=": "eq",
    "distinct": "ne",
}
CMP_SIGNED = ("bvslt", "bvsle", "bvsgt", "bvsge")
CMP_FLIP = {"lt": "gt", "le": "ge", "gt": "lt", "ge": "le", "eq": "eq", "ne": "ne"}
CMP_HOLDS = {
    "lt": lambda o: o < 0,
    "le": lambda o: o <= 0,
    "gt": lambda o: o > 0,
    "ge": lambda o: o >= 0,
    "eq": lambda o: o == 0,
    "ne": lambda o: o != 0,
}
CMP_ATOMS, CMP_STATES = 64, 4096


def own_const(chk, n):
    """class_const for a literal node (num, true, false), else None: the
    constant n is by its operator, not one the log proved it equal to."""
    return class_const(chk, n) if chk.op[n] in ("num", "true", "false") else None


def cmp_atom(chk, n, const):
    """A comparison n of a view of a base term with a numeral, as (base
    class, base width w, kf, lo, hi, ks, c, rel): n holds iff
    rel(((((v + kf) mod 2^w) >> lo) mod 2^m + ks) mod 2^m, c), v the base's
    value, m = hi - lo + 1. The view: [extract hi lo of] [t + kf, a bvadd
    of t and one numeral, read as t, else] the base; a signed order is the
    unsigned one of value + 2^(m-1) and c + 2^(m-1) (ks). None otherwise.
    const reads a node's constant (class_const or own_const)."""

    def num(x):
        c = const(chk, x)
        return c[1] if c is not None and c[0] != "bool" else None

    op, args = chk.op[n], chk.cur[n]
    if op not in CMP_REL or len(args) != 2:
        return None
    x, y = args
    rel = CMP_REL[op]
    if num(x) is not None:
        x, y, rel = y, x, CMP_FLIP[rel]
    c, m = num(y), node_width(chk, x)
    if c is None or m is None or num(x) is not None:
        return None
    lo = 0
    if chk.op[x] == "extract":
        lo = chk.param[x][1]
        x = chk.cur[x][0]
    kf, xs = 0, chk.cur[x]
    if chk.op[x] == "bvadd" and len(xs) == 2:
        k0, k1 = num(xs[0]), num(xs[1])
        if (k0 is None) != (k1 is None):
            kf, x = (k0, xs[1]) if k1 is None else (k1, xs[0])
    w = node_width(chk, x)
    if w is None or lo + m > w:
        return None
    ks = 1 << (m - 1) if op in CMP_SIGNED else 0
    return (chk.find(x), w, kf % (1 << w), lo, lo + m - 1, ks, (c + ks) % (1 << m), rel)


def cmp_bit(at, st, i, v):
    """The state (carry of + kf, carry of + ks, order so far) of atom at after
    bit i of the base is v: the sum bits of v + kf (from bit 0) in lo..hi,
    plus ks, compared with c from the least significant bit up (a differing
    higher bit decides)."""
    _, _, kf, lo, hi, ks, c, _ = at
    cf, cs, o = st
    if i > hi:
        return st
    t = v + (kf >> i & 1) + cf
    if i < lo:
        return (t >> 1, cs, o)
    j = i - lo
    u = (t & 1) + (ks >> j & 1) + cs
    cb = c >> j & 1
    return (t >> 1, u >> 1, o if u & 1 == cb else (1 if u & 1 > cb else -1))


def check_cmp(chk, s, param):
    """Boolean a and b are not / and / or combinations of comparisons (an
    order, = or distinct) of views of one base term with numerals
    (cmp_atom): bit slices of the base or of the base plus a numeral,
    signed or unsigned. Every atom is a function of the base's value v
    computed by a bit-serial automaton (cmp_bit: ripple-carry adders and
    the compare, from bit 0 up); the class explores the states of all
    atoms together over the w bits of v (each level the successors of the
    previous level under bit 0 and 1, at most CMP_STATES), and a and b must
    agree on the atom values of every final state. Every v reaches one of
    them, so a = b under every interpretation. Decides z3's bv_le2extract
    (a compare with a numeral as a zero high slice and a narrow compare)
    and the range split of x + c against numerals, mod 2^w exactly.
    The sides are read twice, and either reading may decide the step. First
    a node whose class has a constant is that constant. That loses a view
    or a comparison the log has already proved constant: with b0 = extract
    31 8 (zero_extend 32 x8) = 0 known, `= b0 5` has two numerals and no
    base, or is just false, while the other side still ranges over all of
    t. So then only num, true and false nodes are constants, and every
    other node is read by its operator. Each node read this way has the
    value of its current structure in every interpretation, so each
    reading alone is sound."""
    why = sides_sorted(chk, s)
    if why:
        return why
    why = cmp_decide(chk, s, class_const)
    own = why and cmp_decide(chk, s, own_const)
    if own and own != why:
        return ["%s; read by operators: %s" % (why[0], own[0])]
    return own


def cmp_decide(chk, s, const):
    """check_cmp under one reading of constants: None, else why not."""
    atoms, bases, nodes, stack = {}, set(), set(), [s.a, s.b]
    while stack:
        n = stack.pop()
        if n in nodes:
            continue
        nodes.add(n)
        cc = const(chk, n)
        if cc is not None and cc[0] == "bool":
            continue
        if chk.op[n] in ("not", "and", "or"):
            stack.extend(chk.cur[n])
            continue
        at = cmp_atom(chk, n, const)
        if at is None:
            return [
                "%s is not a comparison of a view of a term with a numeral"
                % chk.describe(n)
            ]
        atoms[n] = at
        bases.add(at[:2])
    if len(bases) > 1 or len(atoms) > CMP_ATOMS:
        return [
            "%d base term(s), %d atoms: one base, at most %d atoms"
            % (len(bases), len(atoms), CMP_ATOMS)
        ]
    ns, w = list(atoms), next(iter(bases))[1] if bases else 0
    states = {tuple((0, 0, 0) for _ in ns)}
    for i in range(w):
        states = {
            tuple(cmp_bit(atoms[n], q, i, v) for n, q in zip(ns, st))
            for st in states
            for v in (0, 1)
        }
        if len(states) > CMP_STATES:
            return ["more than %d atom states at bit %d" % (CMP_STATES, i)]

    def ev(n, val):
        cc = const(chk, n)
        if cc is not None and cc[0] == "bool":
            return cc[1]
        if n not in val:
            val[n] = eval_op(chk.op[n], 0, [ev(y, val) for y in chk.cur[n]], None)
        return val[n]

    for st in states:
        val = {n: CMP_HOLDS[atoms[n][7]](q[2]) for n, q in zip(ns, st)}
        if ev(s.a, val) != ev(s.b, val):
            return ["a and b differ at atom values %r" % sorted(val.items())]
    return None


# --------------------------------------------------------------------------
# Pointer erasure (layer ptr-erasure, docs/design/RewriteLog.md,
# "Pointers"): the meaning of the pointer operators is the bit-vector term
# the solver boundary erases each to (sea-vc: SeaOpSem::solverTerm,
# lib/VC/OpSem.cpp; the erasure is PtrIndexExpander::expand,
# include/sea/Expr/ExprOpPtr.hh). ptr(w) is bv(w): the writer gives pointer
# nodes and atoms the sort bv(w). The integer arguments (strides, constants,
# K, overlap widths) are atoms of sort other named by the integer (ptr_int). This
# section is the only code that knows what a pointer operator means: a
# pointer theory replaces PTR_DEFS, not the log format or the writer.
# --------------------------------------------------------------------------

# the layers of a version 2 log (bv: the core)
LAYERS = {"bv", "ptr-erasure", "arrays"}


class PtrUndefined(Exception):
    """A pointer node the definitions cannot unfold (an operator they do
    not define, or a malformed node)."""


def ptr_int(chk, n, what):
    """An integer argument of a pointer operator: an atom of sort other
    whose name is the integer as the Expr library prints it (TerminalTrait
    <mpz_class>::print, include/sea/Expr/ExprOpCore.hh): a decimal, or for
    a magnitude of 65535 or more `0x` and the hexadecimal digits of the
    value, with its sign after the `0x`."""
    t = chk.param[n] if chk.op[n] == "atom" and chk.sort[n] == "other" else None
    v = int_of_name(t)
    if v is None:
        raise PtrUndefined("%s is not an integer literal: %s" % (what, chk.describe(n)))
    return v


def int_of_name(t):
    """The integer an atom name denotes (see ptr_int), or None."""
    m = re.fullmatch(r"(-?[0-9]+)|0x(-?)([0-9a-f]+)", t or "")
    if m and m.group(1) is not None:
        return int(m.group(1), 10)
    if m:
        v = int(m.group(3), 16)
        return -v if m.group(2) else v
    return None


def ptr_idx_sorts(w, k):
    """The sorts of the index part of a pointer index: k pairs (index bv w,
    stride other), then the constant and K (other)."""
    return ["bv%d" % w, "other"] * k + ["other", "other"]


def ptr_ok(name, ints, srt, args):
    """Whether a node named as a pointer operator has the sorts of
    PTR_DEFS (the checker of the Lean replay: Sem.ptrOk): result sort srt,
    argument sorts args, ints the integers of its other-sorted arguments."""
    w = width(srt)
    if name.startswith("ptr-index"):
        return (
            w is not None
            and len(ints) >= 2
            and args == ["bv%d" % w] + ptr_idx_sorts(w, len(ints) - 2)
        )
    if name == "offset":
        return (
            w is not None and len(ints) >= 3 and args == ptr_idx_sorts(w, len(ints) - 2)
        )
    if name == "ptr-diff":
        return w is not None and not ints and args == [srt, srt]
    if name == "ptr-eq":
        return (
            srt == "bool"
            and not ints
            and len(args) == 2
            and args[0] == args[1]
            and width(args[0]) is not None
        )
    if name == "overlap":
        v = width(args[0]) if args else None
        return (
            srt == "bool"
            and v is not None
            and len(args) == 4
            and args == ["bv%d" % v, "other", "bv%d" % v, "other"]
            and ints[0] >= 1
            and ints[1] >= 1
        )
    return w is not None and not ints and args == [srt]


def ptr_width(chk, n, ws, args):
    """The width of pointer node n (bv(w)); args (erased) must have the
    widths ws (None: any sort)."""
    for i, (a, w) in enumerate(zip(args, ws)):
        if w is not None and chk.sort[a] != w:
            raise PtrUndefined(
                "%s: argument %d is %s, not %s" % (chk.describe(n), i, chk.sort[a], w)
            )


def ptr_index_def(chk, n, args, scaled_one):
    """b + sum x_k * s_k + c + K (mod 2^w): PTR_INDEX* (the promise of
    -nusw / -nuw is not part of the value) and OFFSET (no base).
    ExprOpPtr.hh PtrIndexExpander::arith and ::offsetArith."""
    w = width(chk.sort[n])
    if w is None:
        raise PtrUndefined("%s is not of a bit-vector sort" % chk.describe(n))
    bv = "bv%d" % w
    base = None
    if scaled_one is None:  # offset: no base
        rest = args
    else:
        base, rest = args[0], args[1:]
    if len(rest) < 2 or len(rest) % 2:
        raise PtrUndefined("%s has %d arguments" % (chk.describe(n), len(args)))
    mod = 1 << w
    num = lambda v: chk.mk_internal("num", bv, v % mod, [])  # noqa: E731
    pairs = [(rest[i], rest[i + 1]) for i in range(0, len(rest) - 2, 2)]
    off = None
    for x, sn in pairs:
        k = ptr_int(chk, sn, "a stride of %s" % chk.describe(n)) % mod
        ptr_width(chk, n, [bv], [x])
        t = (
            x
            if (k == 1 and scaled_one)
            else chk.mk_internal("bvmul", bv, None, [x, num(k)])
        )
        off = t if off is None else chk.mk_internal("bvadd", bv, None, [off, t])
    ck = ptr_int(chk, rest[-2], "the constant of %s" % chk.describe(n)) + ptr_int(
        chk, rest[-1], "the K of %s" % chk.describe(n)
    )
    if off is None:
        if base is None:
            raise PtrUndefined("%s has no index" % chk.describe(n))
        off = num(ck)
    elif ck != 0:
        off = chk.mk_internal("bvadd", bv, None, [off, num(ck)])
    if base is None:
        return off
    ptr_width(chk, n, [bv], [base])
    return chk.mk_internal("bvadd", bv, None, [base, off])


def ptr_overlap_def(chk, n, args):
    """IS_OVERLAP(p, n, q, m): p = q for unit widths, true for a width of
    2^w or more, else (q - p) <u n or (p - q) <u m (PtrIndexExpander::
    overlapArith)."""
    if len(args) != 4:
        raise PtrUndefined("%s has %d arguments" % (chk.describe(n), len(args)))
    p, q = args[0], args[2]
    k = ptr_int(chk, args[1], "the width n of %s" % chk.describe(n))
    m = ptr_int(chk, args[3], "the width m of %s" % chk.describe(n))
    w = width(chk.sort[p])
    if w is None or k < 1 or m < 1:
        raise PtrUndefined("%s: not an overlap of widths >= 1" % chk.describe(n))
    bv = "bv%d" % w
    ptr_width(chk, n, [bv], [q])
    if k == 1 and m == 1:
        return chk.mk_internal("=", "bool", None, [p, q])
    if k >= 1 << w or m >= 1 << w:
        return chk.mk_internal("true", "bool", None, [])

    def lt(x, y, v):
        d = chk.mk_internal("bvsub", bv, None, [x, y])
        return chk.mk_internal(
            "bvult", "bool", None, [d, chk.mk_internal("num", bv, v, [])]
        )

    return chk.mk_internal("or", "bool", None, [lt(q, p, k), lt(p, q, m)])


def ptr_same(chk, n, args):
    """A marker (addr, ptr-to-int, ptr-from-int, ptr-to-bits,
    ptr-from-bits): its argument (PtrIndexExpander::expand, isMarker)."""
    if len(args) != 1:
        raise PtrUndefined("%s has %d arguments" % (chk.describe(n), len(args)))
    ptr_width(chk, n, [chk.sort[n]], args)
    return args[0]


def ptr_binary(op, rsort):
    def define(chk, n, args):
        if len(args) != 2 or chk.sort[args[0]] != chk.sort[args[1]]:
            raise PtrUndefined("%s: not two pointers of one width" % chk.describe(n))
        if width(chk.sort[args[0]]) is None:
            raise PtrUndefined(
                "%s: a pointer is not of a bit-vector sort" % chk.describe(n)
            )
        return chk.mk_internal(op, rsort(chk, n, args), None, list(args))

    return define


# operator name -> (definition, integer argument positions (None: all after
# the first, the ptr-index layout)); ptr-segment (an object, whose twin
# obj.<k> the boundary relates to its numeral by a layout fact) is not
# defined: a step that needs it is rejected
PTR_DEFS = {
    "ptr-index": lambda c, n, a: ptr_index_def(c, n, a, True),
    "ptr-index-nusw": lambda c, n, a: ptr_index_def(c, n, a, True),
    "ptr-index-nuw": lambda c, n, a: ptr_index_def(c, n, a, True),
    "offset": lambda c, n, a: ptr_index_def(c, n, a, None),
    "ptr-diff": ptr_binary("bvsub", lambda c, n, a: c.sort[a[0]]),
    "ptr-eq": ptr_binary("=", lambda c, n, a: "bool"),
    "overlap": ptr_overlap_def,
    "addr": ptr_same,
    "ptr-to-int": ptr_same,
    "ptr-from-int": ptr_same,
    "ptr-to-bits": ptr_same,
    "ptr-from-bits": ptr_same,
}
PTR_UNDEFINED = {"ptr-segment"}


def erase(chk, root, memo):
    """The erasure of node root over the current structure: pointer nodes
    unfolded by PTR_DEFS (each a definitional fact n = def, stated by a
    union), every node above one rebuilt over the erased arguments (an
    internal node); a node without pointer nodes below is itself."""
    stack = [root]
    while stack:
        n = stack[-1]
        if n in memo:
            stack.pop()
            continue
        op, args = chk.op[n], chk.cur[n]
        todo = [a for a in args if a not in memo and not ptr_int_slot(chk, n, a)]
        if todo:
            stack.extend(todo)
            continue
        stack.pop()
        name = op[len("opaque:") :] if op.startswith("opaque:") else None
        if name in PTR_UNDEFINED:
            raise PtrUndefined("%s has no definition here" % chk.describe(n))
        ea = [memo.get(a, a) for a in args]
        if name in PTR_DEFS:
            e = PTR_DEFS[name](chk, n, ea)
            if chk.sort[e] != chk.sort[n]:
                raise PtrUndefined(
                    "%s: its definition is of sort %s" % (chk.describe(n), chk.sort[e])
                )
            chk.union(n, e)
            chk.ptr_defs += 1
        elif ea == list(args):
            e = n
        else:
            e = chk.mk_internal(op, chk.sort[n], chk.param[n], ea)
        fold_constant(chk, e)
        memo[n] = e
    return memo[root]


def fold_constant(chk, e):
    """An erased node over constants (a pointer's address from numerals) is
    its value: the fact e = value(e), by evaluation, so that the classes
    of the erased sides see the constant (ptr-from-int 16 + 1 is 17)."""
    if e >= 0 or chk.const[chk.find(e)] is not None:
        return
    v = chk.value(e)
    if v is None:
        return
    srt = chk.sort[e]
    if srt == "bool":
        k = chk.mk_internal("true" if v else "false", "bool", None, [])
    else:
        k = chk.mk_internal("num", srt, v, [])
    chk.union(e, k)


def ptr_int_slot(chk, n, a):
    """a is an integer argument of a pointer node n (not erased)."""
    return (
        chk.op[a] == "atom"
        and chk.sort[a] == "other"
        and chk.op[n].startswith("opaque:")
    )


def check_erased(chk, s, cls, inner):
    """Class cls on the erased sides of step s (the pointer operators
    unfolded by their definitions): None if it decides them, else why;
    also why when neither side has a pointer node."""
    memo = {}
    try:
        ea, eb = erase(chk, s.a, memo), erase(chk, s.b, memo)
    except PtrUndefined as e:
        return ["erasure: %s" % e]
    if (ea, eb) == (s.a, s.b):
        return ["no pointer node to erase"]
    t = Step("e", s.line)
    for k in Step.__slots__:
        setattr(t, k, getattr(s, k))
    t.a, t.b = ea, eb
    # on erased sides, the compares of addresses are decided by their
    # linear differences (an erased pointer is a sum of numerals and
    # indices; no fact is cited for it)
    chk.erased_lin = True
    try:
        why = RULE_CLASSES[cls](chk, t, inner)
    finally:
        chk.erased_lin = False
    if why:
        return (
            ["erased %s" % why[0]]
            + why[1:]
            + ["erased sides: %s, %s" % (chk.describe(ea), chk.describe(eb))]
        )
    return None


def check_ptr(chk, s, param):
    """ptr(<class>), a step at a pointer operator: <class> decides the
    sides, or else both sides erased. Needs the log's ptr-erasure
    extension."""
    if "ptr-erasure" not in chk.ext:
        return ["the log does not declare the ptr-erasure extension"]
    m = re.fullmatch(r"([a-z]+)(?:\(([^()]*)\))?", param or "")
    if not m or m.group(1) not in RULE_CLASSES or m.group(1) == "ptr":
        return ["ptr(%s): not a rule class to decide the erased sides" % param]
    cls, inner = m.group(1), m.group(2)
    # the class on the sides as they are (pointer nodes opaque: what holds
    # for every reading of them holds for their definitions); else on the
    # erased sides
    if RULE_CLASSES[cls](chk, s, inner) is None:
        return None
    why = check_erased(chk, s, cls, inner)
    if why is not None and cls == "lin" and chk.sort[s.a] == "bool":
        # a cancellation below an ite (numeralPart reads the same numeral
        # in every arm): the lin class keeps an ite as one leaf; the bool
        # class opens it, comparing the arms by their linear differences
        if check_erased(chk, s, "bool", None) is None:
            why = None
    if why is None:
        chk.ptr_erased += 1
    return why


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
    "subst": check_subst,
    "cmp": check_cmp,
    "ptr": check_ptr,
}
# Labels that do not start with a class name -> (class, parameter); P3
# fills it for the rewriter's rule names.
RULE_TABLE = {}


# --------------------------------------------------------------------------
# The oracle (--oracle=z3): untrusted, outside the trust base. A step that
# no class decides is sent to z3 as `a != b`; unsat accepts it as a step
# the verdict counts (partial, never ok). docs/design/RewriteLog.md, "The
# oracle".
# --------------------------------------------------------------------------

SMT_SAME = {
    "not",
    "and",
    "or",
    "xor",
    "=>",
    "ite",
    "=",
    "distinct",
    "bvnot",
    "bvneg",
    "bvadd",
    "bvmul",
    "bvand",
    "bvor",
    "bvxor",
    "bvsub",
    "bvudiv",
    "bvurem",
    "bvsdiv",
    "bvsrem",
    "bvsmod",
    "bvshl",
    "bvlshr",
    "bvashr",
    "bvult",
    "bvule",
    "bvugt",
    "bvuge",
    "bvslt",
    "bvsle",
    "bvsgt",
    "bvsge",
}
SMT_NARY1 = {"and", "or", "xor", "bvadd", "bvmul", "bvand", "bvor", "bvxor", "concat"}


class Oracle:
    """z3 on `a != b` over the d trees of the two sides, bounded by a
    resource limit (deterministic, not a timeout). First the trees cut at
    `depth`: a node below it is a constant of its class (sound: the classes
    are the log's facts); if that is not unsat, the whole trees. Atoms are
    constants, foreign operators uninterpreted functions over one sort U for
    `other`. Results: valid (unsat), refuted (sat, no foreign symbol in the
    query: the step is false), undecided (unknown, the limit, or sat with a
    foreign symbol: an uninterpreted reading is not, say, the array
    theory)."""

    def __init__(self, z3, rlimit, depth, on_fail):
        self.z3, self.rlimit, self.depth, self.on_fail = z3, rlimit, depth, on_fail
        self.calls = 0

    def sort(self, srt):
        if srt == "bool":
            return "Bool"
        if srt == "other":
            return "U"
        if ARRAYS is not None and ARRAYS.array_sort(srt):
            return ARRAYS.smt_sort(srt)
        w = width(srt)
        return None if w is None else "(_ BitVec %d)" % w

    def query(self, chk, a, b, depth):
        decls, defs, names, foreign = [], [], {}, [False]
        syms = {}

        def sym(key, srt, args=()):
            if key not in syms:
                syms[key] = "s%d" % len(syms)
                if args:
                    decls.append(
                        "(declare-fun %s (%s) %s)" % (syms[key], " ".join(args), srt)
                    )
                else:
                    decls.append("(declare-const %s %s)" % (syms[key], srt))
            return syms[key]

        def name(n, d):
            key = (n, d is not None and d <= 0)
            if key in names:
                return names[key]
            op, srt = chk.op[n], self.sort(chk.sort[n])
            if srt is None:
                raise ValueError("node %d of sort %s" % (n, chk.sort[n]))
            if srt == "U":
                foreign[0] = True
            args = chk.dargs[n]
            if d is not None and d <= 0 and args:
                t = sym(("class", chk.find(n)), srt)
            elif op == "atom":
                t = sym(("atom", chk.param[n], srt), srt)
            elif op == "num":
                t = "(_ bv%d %d)" % (
                    chk.param[n] % (1 << width(chk.sort[n])),
                    width(chk.sort[n]),
                )
            elif op in ("true", "false"):
                t = op
            else:
                nd = None if d is None else d - 1
                xs = [name(x, nd) for x in args]
                if op in SMT_NARY1 and len(xs) == 1:
                    t = xs[0]
                elif op == "iff":
                    t = "(= %s)" % " ".join(xs)
                elif op == "concat":
                    t = xs[0]
                    for x in xs[1:]:
                        t = "(concat %s %s)" % (t, x)
                elif op == "extract":
                    t = "((_ extract %d %d) %s)" % (chk.param[n] + (xs[0],))
                elif op in ("zero_extend", "sign_extend"):
                    k = chk.param[n] - width(chk.sort[args[0]])
                    t = "((_ %s %d) %s)" % (op, k, xs[0])
                elif op in SMT_SAME:
                    t = "(%s %s)" % (op, " ".join(xs))
                elif op in ARRAY_OPS:
                    t = ARRAYS.smt_term(op, chk.sort[n], xs)
                elif op.startswith("opaque:"):
                    foreign[0] = True
                    asorts = [self.sort(chk.sort[x]) for x in args]
                    f = sym(("fun", op, tuple(asorts), srt), srt, asorts)
                    t = "(%s %s)" % (f, " ".join(xs))
                else:
                    raise ValueError("operator %s" % op)
            v = "n%d_%d" % (n, len(defs))
            defs.append("(define-fun %s () %s %s)" % (v, srt, t))
            names[key] = v
            return v

        ta, tb = name(a, depth), name(b, depth)
        text = "(set-option :rlimit %d)\n(declare-sort U 0)\n" % self.rlimit
        text += "\n".join(decls + defs)
        text += "\n(assert (distinct %s %s))\n(check-sat)\n" % (ta, tb)
        return text, foreign[0]

    def run(self, text):
        self.calls += 1
        try:
            r = subprocess.run(
                [self.z3, "-in", "-smt2"],
                input=text,
                capture_output=True,
                text=True,
            )
        except OSError as e:
            raise Usage("--oracle: cannot run %s: %s" % (self.z3, e)) from None
        out = r.stdout.split()
        return out[0] if out and out[0] in ("sat", "unsat", "unknown") else "error"

    def check(self, chk, a, b):
        try:
            tries = [self.depth, None] if self.depth else [None]
            last = None
            for d in tries:
                text, foreign = self.query(chk, a, b, d)
                r = self.run(text)
                if r == "unsat":
                    return "valid", None
                last = (r, foreign, d)
            r, foreign, _ = last
            if r == "sat" and not foreign:
                return "refuted", None
            why = {"sat": "sat with foreign symbols", "unknown": "unknown or rlimit"}
            return "undecided", why.get(r, "z3 " + r)
        except ValueError as e:
            return "undecided", str(e)


# --------------------------------------------------------------------------
# The term format (docs/design/ArenaFormat.md): its reader and the binding
# of the log to two term files. With read_json_log's d steps and Checker.do_d
# (ids, arity, sorts), this is the trust base of the terms binding.
# --------------------------------------------------------------------------

TERMS_HEADER = ["sea-terms", "1"]
# version 2: the header lists the file's layers, bv (the core) among them
TERMS_V2 = "2"
TERMS_LAYERS = ("bv", "ptr-erasure", "arrays")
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


def read_terms(data, src, ext=None):
    """(d steps, root ids) of a term file (bytes); its layers (the header's
    words after the version: ptr-erasure, arrays) go to the set ext. A
    file with a pointer operator lists ptr-erasure (terms.layer)."""

    def fail(msg):
        raise Reject("terms.format", "%s:%d: %s" % (src, lineno, msg))

    def nat(tok):
        if tok[0] or not _NAT.fullmatch(tok[1]):
            fail("%r is not a natural number" % (tok[1],))
        return int(tok[1])

    steps, roots, sorts, header, layers = [], [], {}, False, set()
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
            if len(t) < 2 or t[0] != (False, "sea-terms") or t[1][0]:
                fail("no header 'sea-terms <version>'")
            layers = set()
            if t[1][1] == TERMS_HEADER[1]:
                # version 1: the bit-vector core alone
                if len(t) != 2:
                    fail("a version 1 header has no layers (they need version 2)")
            elif t[1][1] == TERMS_V2:
                for q, w in t[2:]:
                    if q or w not in TERMS_LAYERS:
                        raise Reject(
                            "terms.layer",
                            "%s:%d: %r is not a layer this checker supports (%s)"
                            % (src, lineno, w, ", ".join(TERMS_LAYERS)),
                        )
                    if w in layers:
                        fail("layer %r twice" % w)
                    layers.add(w)
                if "bv" not in layers:
                    fail("a version 2 header lists the layer bv")
                layers.discard("bv")
            else:
                fail("version %r: this checker reads 1 and 2" % t[1][1])
            if "arrays" in layers:
                load_arrays()
            if ext is not None:
                ext |= layers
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
            or ("arrays" in layers and ARRAYS.array_sort(s.sort))
        ):
            fail("%r is not a sort" % s.sort)
        rest = t[3:]
        if s.op in ("atom", "app"):
            if not rest or not rest[0][0]:
                fail("%s needs a quoted name" % s.op)
            s.text, rest = rest[0][1], rest[1:]
            if s.op == "app":
                if not rest:
                    fail("app needs an argument: a constant is an atom")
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
        if (
            s.opaque
            and (s.op in PTR_DEFS or s.op in PTR_UNDEFINED)
            and "ptr-erasure" not in layers
        ):
            raise Reject(
                "terms.layer",
                "%s:%d: the pointer operator %r needs the layer ptr-erasure "
                "in the header" % (src, lineno, s.op),
            )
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
            # any version: read_terms refuses one it does not read
            return w[0] == b"sea-terms"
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


class Usage(Exception):
    """A usage error (exit status 2), such as a file that is not a term
    file."""


def read_term_file(path, flag):
    """The bytes of a term file; a file of another format (an SMT-LIB dump)
    is a usage error: the checker reads the term format only."""
    with open(path, "rb") as f:
        data = f.read()
    if not is_terms(data):
        raise Usage(
            "%s %s is not a term file (no 'sea-terms' header): the checker "
            "reads only the arena term format (docs/design/ArenaFormat.md), "
            "not SMT-LIB; write the files with sea-rewrite-bench "
            "--arena-dumps=terms or sea-vc --x-arena-dumps=terms" % (flag, path)
        )
    return data


def check(args):
    terms = None  # the term files: (bytes of input, bytes of output)
    if not args.unbound:
        terms = (
            read_term_file(args.input, "--input"),
            read_term_file(args.output, "--output"),
        )
    meta = {}
    with open(args.log) as f:
        for _ in read_json_log(f, meta):
            break
    rules = None
    if args.rules:
        rules, premise_defs, machine = load_rules(args.rules, meta.get("rules"))
    chk = Checker(args.allow_unchecked, rules, programs=not args.no_programs)
    chk.ext = meta.get("ext", set())
    chk.version = meta.get("version", 1)
    if "arrays" in chk.ext:
        load_arrays()
    if getattr(args, "oracle", None):
        chk.oracle = Oracle(
            args.z3, args.oracle_rlimit, args.oracle_depth, args.oracle_on_fail
        )
    if args.rules:
        chk.premise_defs = premise_defs
        chk.machine = machine
    if terms is not None:
        # both files first: their trees fix the sorts of the log's foreign
        # nodes and atoms (Trees.fix_sort)
        ichk = Checker(closure=False)
        if "input" in meta:
            check_input_hash(args, meta, terms[0])
            # the input by reference: its nodes are the term file's lines
            ichk = chk
        iext, oext = set(), set()
        isteps, iroots = read_terms(terms[0], args.input, iext)
        osteps, oroots = read_terms(terms[1], args.output, oext)
        # a file's layers are the log's: its claim is read with them
        for path, fext in ((args.input, iext), (args.output, oext)):
            if not fext <= chk.ext:
                raise Reject(
                    "terms.layer",
                    "%s has the layer %s, which the log does not declare"
                    % (path, ", ".join(sorted(fext - chk.ext))),
                )
        if ichk is not chk:
            ichk.ext = iext
        load_terms(ichk, isteps)
        ochk = Checker(closure=False)
        ochk.ext = oext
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
    if args.unbound:
        return chk, None
    chk.step = q
    try:
        if ichk is chk and list(q.ins) != iroots:
            raise Reject(
                "q.bind-in",
                "the log refers to the input file: q.in %s is not the "
                "file's root ids %s" % (list(q.ins), iroots),
            )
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
    return chk, (args.input, args.output)


def main(argv=None):
    ap = argparse.ArgumentParser(
        description="Forward checker of arena certificate logs (--agent: the guide)."
    )
    ap.add_argument("log", nargs="?")
    ap.add_argument("--input", help="the input term file")
    ap.add_argument("--output", help="the output term file")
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
    ap.add_argument(
        "--oracle",
        choices=["z3"],
        help="untrusted QA mode: a step no class decides goes to z3 (a != b "
        "unsat: accepted, verdict at best partial)",
    )
    ap.add_argument(
        "--oracle-rlimit",
        type=int,
        default=2000000,
        help="z3's resource limit per oracle query (default 2000000)",
    )
    ap.add_argument(
        "--oracle-depth",
        type=int,
        default=4,
        help="first try the sides cut at this depth, classes below (0: "
        "whole trees only; default 4)",
    )
    ap.add_argument(
        "--oracle-on-fail",
        action="store_true",
        help="with --oracle: also a step its class rejects",
    )
    ap.add_argument(
        "--z3",
        default=os.environ.get("SEA_Z3", "z3"),
        help="the z3 binary of the oracle (default $SEA_Z3, else z3)",
    )
    ap.add_argument("--agent", action="store_true")
    a = ap.parse_args(argv)
    if a.agent:
        print(AGENT, end="")
        return 0
    if a.oracle_on_fail and not a.oracle:
        print("arena-check: --oracle-on-fail needs --oracle", file=sys.stderr)
        return 2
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
    except (OSError, Usage) as e:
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
    if chk.version == 2:
        print("layers: %s" % " ".join(["bv"] + sorted(chk.ext)))
    if "ptr-erasure" in chk.ext:
        print("ptr.defs: %d" % chk.ptr_defs)
        print("ptr.erased: %d" % chk.ptr_erased)
        print("ptr.retried: %d" % chk.ptr_retried)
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
    noracle = sum(chk.by_oracle.values()) + sum(chk.by_fallback.values())
    if chk.oracle is not None:
        for key, d in (("oracle", chk.by_oracle), ("oracle-fallback", chk.by_fallback)):
            print(
                "%s: %d%s"
                % (
                    key,
                    sum(d.values()),
                    "".join(" %s=%d" % kv for kv in sorted(d.items())),
                )
            )
        print("oracle.calls: %d" % chk.oracle.calls)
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
        print("binding: terms")
        print("bound: input=%s output=%s" % bound)
        under = " under the premises" if prem else ""
        if chk.ack_stats["steps"]:
            print(
                "ackermann: steps=%(steps)d cells=%(cells)d pairs=%(pairs)d "
                "lemmas=%(lemmas)d" % chk.ack_stats
            )
        if not chk.hidden and not chk.hidden_out:
            print("claim: input <=> output%s" % under)
        elif not chk.hidden_out:
            print("hidden: %s" % " ".join(sorted("%s:%s" % h[1:] for h in chk.hidden)))
            print("claim: output <=> exists hidden . input%s" % under)
        else:
            print("hidden: %s" % " ".join(sorted("%s:%s" % h[1:] for h in chk.hidden)))
            print(
                "hidden-out: %s"
                % " ".join(sorted("%s:%s" % h[1:] for h in chk.hidden_out))
            )
            print(
                "claim: exists hidden-out . output <=> exists hidden . input%s" % under
            )
    else:
        print("bound: no")
    ok = bound and not nun and not unproved and not noracle
    print("verdict: %s" % ("ok" if ok else "partial"))
    return 0


def run_with_stack(fn):
    """Runs fn in a thread with a large stack (some rule classes recurse on
    term depth). Its exit status: fn's result; argparse's own (2 for a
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
