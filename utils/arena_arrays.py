# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""The arrays extension of utils/arena-check.py (docs/design/RewriteLog.md,
"Arrays"): the sort array<bvI,bvE>, the operators select, store and
const-array with their SMT-LIB meaning, and the rule class `array`.

arena-check.py loads this module only for a version 2 log whose header
lists the layer arrays (and term files `sea-terms 2 bv arrays`);
without it the three operators are uninterpreted `app`s and an `array`
step has no class. install(api) receives the checker's functions it uses
(the module imports nothing from the checker)."""

import re

EXT = "arrays"
_BV = re.compile(r"bv[1-9][0-9]*")
_SORT = re.compile(r"array<bv([1-9][0-9]*),bv([1-9][0-9]*)>")

# name -> (min arity, max arity, shape) for the checker's OPS
OPS = {
    "select": (2, 2, "select"),
    "store": (3, 3, "store"),
    "const-array": (1, 1, "const-array"),
}

api = None  # the checker's functions (install)


def install(a):
    global api
    api = a


def array_sort(sort):
    """(I, E) of the sort word array<bvI,bvE>, else None."""
    m = _SORT.fullmatch(sort or "")
    return (int(m.group(1)), int(m.group(2))) if m else None


def check_sort(srt, op, args, bad):
    """The sort rules of the three operators (the array theory of SMT-LIB:
    select : array<I,E> x bvI -> bvE, store : array<I,E> x bvI x bvE ->
    array<I,E>, const-array : bvE -> array<I,E>); bad(why) rejects. An
    argument of the unknown sort ? passes, as for the core operators."""

    def is_known(a):
        return a != "?"

    if op == "select":
        a = array_sort(args[0])
        if is_known(args[0]) and a is None:
            bad("the first argument must be an array")
        # the result is a bit-vector also when the array's sort is ?
        if not _BV.fullmatch(srt):
            bad("the result must be a bit-vector")
        if is_known(args[1]) and not _BV.fullmatch(args[1]):
            bad("the index must be a bit-vector")
        if a and (
            (is_known(args[1]) and args[1] != "bv%d" % a[0]) or srt != "bv%d" % a[1]
        ):
            bad("index and result must be the array's index and element sorts")
    elif op == "store":
        a = array_sort(srt)
        if a is None:
            bad("the sort is an array")
        if is_known(args[0]) and args[0] != srt:
            bad("the array argument must have the result sort")
        if is_known(args[1]) and args[1] != "bv%d" % a[0]:
            bad("the index must have the array's index sort")
        if is_known(args[2]) and args[2] != "bv%d" % a[1]:
            bad("the value must have the array's element sort")
    elif op == "const-array":
        a = array_sort(srt)
        if a is None:
            bad("the sort is an array")
        if is_known(args[0]) and args[0] != "bv%d" % a[1]:
            bad("the value must have the array's element sort")


def head(op, sort):
    """The signature head of an array node: const-array carries its sort
    (its index width is in the sort only)."""
    return (op, sort) if op == "const-array" else (op,)


# --------------------------------------------------------------------------
# Index facts: i = j or i != j, from a cited fact (hints: an f step's ne /
# diff), the classes (one class, class constants), the linear difference
# (lin: a - b a numeral mod 2^t), and with ptr-erasure the same on the
# erased indices.
# --------------------------------------------------------------------------


def _cited(chk, s, i, j):
    pair = {chk.find(i), chk.find(j)}
    for h in s.hints or ():
        at = chk.atoms.get(h)
        if not at:
            continue
        atom, nodes, ints = at
        if len(nodes) < 2 or {chk.find(nodes[0]), chk.find(nodes[1])} != pair:
            continue
        if atom == "ne":
            return False
        if atom == "diff" and ints:
            # a - b = c: equal iff c = 0 (mod 2^w)
            return ints[0] % (1 << api.node_width(chk, i)) == 0
    return None


def _lin(chk, i, j):
    w = api.node_width(chk, i)
    if w is None or api.node_width(chk, j) != w:
        return None
    r = api.lin_diff(chk, i, j)
    if r is None:
        return None
    t, c = r
    if t == w and c % (1 << w) == 0:
        return True
    if c % (1 << t):
        return False
    return None


def decide(chk, s, i, j, memo):
    """True (i = j), False (i != j) or None (undecided)."""
    key = (chk.find(i), chk.find(j))
    if key in memo:
        return memo[key]
    r = True if key[0] == key[1] else _cited(chk, s, i, j)
    if r is None:
        r = _lin(chk, i, j)
    if r is None and "ptr-erasure" in chk.ext:
        try:
            em = {}
            ei, ej = api.erase(chk, i, em), api.erase(chk, j, em)
        except api.PtrUndefined:
            ei = ej = None
        if ei is not None and (ei, ej) != (i, j):
            r = True if chk.find(ei) == chk.find(ej) else _lin(chk, ei, ej)
    memo[key] = r
    return r


# --------------------------------------------------------------------------
# The class `array`: a = b by one array rule of the first slice
# (docs/design/RewriteLog.md, "Arrays"). Each rule reads a's current
# structure; b must be in the class of the right side, or have its shape
# over classes. Every rule is premise-free and valid in the SMT-LIB array
# theory; a hit / skip needs the index fact.
# --------------------------------------------------------------------------


def _is(chk, n, op, *cls):
    """n is op over arguments in the classes cls (None: any)."""
    if chk.op[n] != op or len(chk.cur[n]) != len(cls):
        return False
    return all(c is None or chk.find(x) == chk.find(c) for x, c in zip(chk.cur[n], cls))


def _read(chk, s, memo):
    """a = select(M, j): walk M down through stores whose index is not j;
    the cell is then a hit, the value of a const-array, or an undecided
    store. Returns the list of (memory node, kind) visited: kind 'skip',
    'hit' (value), 'const' (value), 'open' (store undecided), 'ite', 'leaf'."""
    m, j = chk.cur[s.a]
    out = []
    seen = set()
    while m not in seen:
        seen.add(m)
        op = chk.op[m]
        if op == "store":
            mm, i, v = chk.cur[m]
            d = decide(chk, s, i, j, memo)
            if d is True:
                out.append((m, "hit", v))
                return out, j
            if d is None:
                out.append((m, "open", None))
                return out, j
            out.append((m, "skip", None))
            m = mm
            continue
        if op == "const-array":
            out.append((m, "const", chk.cur[m][0]))
            return out, j
        out.append((m, "ite" if op == "ite" else "leaf", None))
        return out, j
    return out, j


def check_array(chk, s, param):
    """The class `array` (no parameter)."""
    a, b = s.a, s.b
    memo = {}
    fb = chk.find(b)
    op = chk.op[a]
    if op == "select" and len(chk.cur[a]) == 2:
        walk, j = _read(chk, s, memo)
        # the read after k skips: select(M_k, j) (skip, a chain of skips)
        for m, kind, v in walk:
            # select-store -> ite at any store of the walk (a's read is the
            # read of each of them): valid whether or not i = j is decided
            if kind in ("skip", "hit", "open") and _store_ite(chk, b, m, j):
                return None
            if kind == "skip":
                continue
            if _is(chk, b, "select", m, j):
                return None
            if kind in ("hit", "const") and chk.find(v) == fb:
                return None  # select-hit / select-const
            if kind == "ite" and _select_ite(chk, b, m, j):
                return None  # select over ite
        return [
            "b is not a read of the walk of a's memory (%d steps: %s)"
            % (len(walk), " ".join(k for _, k, _ in walk))
        ]
    if op == "store" and len(chk.cur[a]) == 3:
        return _check_store(chk, s, memo)
    if op == "ite" and len(chk.cur[a]) == 3 and api.array_sort(chk.sort[a]):
        c, t, e = chk.cur[a]
        if chk.find(t) == chk.find(e) and fb == chk.find(t):
            return None  # ite with equal arms
        k = chk.const[chk.find(c)]
        if k is not None and fb == chk.find(t if k else e):
            return None  # ite with a constant condition
        return ["an ite of arrays: arms not equal, condition not constant"]
    if op == "=" and len(chk.cur[a]) == 2:
        x, y = chk.cur[a]
        if chk.op[x] == "const-array" and chk.op[y] == "const-array":
            if chk.sort[x] == chk.sort[y] and _is_eq(
                chk, b, chk.cur[x][0], chk.cur[y][0]
            ):
                return None  # const = const
        return ["not an equation of two const-arrays of one sort"]
    return ["a is not a select, store, ite of arrays or array equation"]


def _is_eq(chk, n, x, y):
    """n is x = y: the equation, true when x and y are one class, or with
    ptr-erasure the pointer compare ptr-eq (its erasure is the equation)."""
    if chk.find(x) == chk.find(y) and chk.op[n] == "true":
        return True
    ops = ["="] + (["opaque:ptr-eq"] if "ptr-erasure" in chk.ext else [])
    return any(_is(chk, n, op, x, y) or _is(chk, n, op, y, x) for op in ops)


def _store_ite(chk, b, m, j):
    """b = ite(i = j, v, select(M', j)) for m = store(M', i, v)."""
    if chk.op[b] != "ite":
        return False
    mm, i, v = chk.cur[m]
    c, t, e = chk.cur[b]
    return (
        _is_eq(chk, c, i, j)
        and chk.find(t) == chk.find(v)
        and _is(chk, e, "select", mm, j)
    )


def _select_ite(chk, b, m, j):
    """b = ite(c, select(A, j), select(B, j)) for m = ite(c, A, B)."""
    if chk.op[b] != "ite":
        return False
    c, x, y = chk.cur[m]
    bc, bt, be = chk.cur[b]
    return (
        chk.find(bc) == chk.find(c)
        and _is(chk, bt, "select", x, j)
        and _is(chk, be, "select", y, j)
    )


def _check_store(chk, s, memo):
    """a = store(N, j, w): overwrite / squash (N a chain of stores whose
    indices are not j above a store at j: b is the chain without it, under
    a store at j of w), store over a const-array of the same value, and the
    store of the cell's own read."""
    a, b = s.a, s.b
    n, j, w = chk.cur[a]
    fb = chk.find(b)
    # store-self: store(M, j, select(M, i)) = M, i = j
    if (
        _is(chk, w, "select", n, None)
        and fb == chk.find(n)
        and decide(chk, s, chk.cur[w][1], j, memo) is True
    ):
        return None
    # store over a const-array of the same value
    if chk.op[n] == "const-array" and chk.find(chk.cur[n][0]) == chk.find(w):
        if fb == chk.find(n):
            return None
    # overwrite / squash: the stores below a, top down, until one at j
    mids = []
    m = n
    while chk.op[m] == "store":
        mm, i, u = chk.cur[m]
        d = decide(chk, s, i, j, memo)
        if d is True:
            break
        if d is None:
            return ["store: a store below a whose index is not decided against j"]
        mids.append((i, u))
        m = mm
    else:
        return ["store: no store at the same index below a"]
    base = chk.cur[m][0]  # below the store at j
    # b = store(chain, j, w), chain = the middle stores, in order, over base
    if not _is(chk, b, "store", None, j, w):
        return ["store: b is not a store of a's value at a's index"]
    c = chk.cur[b][0]
    for i, u in mids:
        if not _is(chk, c, "store", None, i, u):
            return ["store: b's chain does not keep the middle stores"]
        c = chk.cur[c][0]
    if chk.find(c) != chk.find(base):
        return ["store: b's chain is not over the memory below the overwritten store"]
    return None


CLASSES = {"array": check_array}


# --------------------------------------------------------------------------
# The oracle (untrusted) renders the operators in SMT-LIB.
# --------------------------------------------------------------------------


def smt_sort(sort):
    a = array_sort(sort)
    if a is None:
        return None
    return "(Array (_ BitVec %d) (_ BitVec %d))" % a


def smt_term(op, sort, xs):
    if op == "select" or op == "store":
        return "(%s %s)" % (op, " ".join(xs))
    if op == "const-array":
        return "((as const %s) %s)" % (smt_sort(sort), xs[0])
    return None


# --------------------------------------------------------------------------
# The Ackermann step (docs/design/ArrayAckermann.md): {"t":"ack","a":A,
# "b":B,"body":Y,"arrays":[M..],"reads":[[S,V,J]..],"lemmas":[L..]}. The
# arrays M occur in a only as the array of the listed reads S; body is a
# with each S replaced by its cell constant V (several reads may share a
# cell when their indices are decided equal); J is S's index with the reads
# below it replaced; b is and(body, L..) (body without lemmas); each lemma
# is not(J_c = J_d) or V_c = V_d for two cells of one array; every other
# pair of cells of one array has indices decided distinct. The V are fresh
# (not in a), the M gone (not in b). Claim: exists M . a <=> exists V . b.
# --------------------------------------------------------------------------


def _lemma(chk, n):
    """(E, F) of a lemma not(E) or F / E => F, else None."""
    op, args = chk.op[n], chk.cur[n]
    if op == "or" and len(args) == 2 and chk.op[args[0]] == "not":
        return chk.cur[args[0]][0], args[1]
    if op == "=>" and len(args) == 2:
        return args[0], args[1]
    return None


def _eq_args(chk, n):
    """(x, y) of an equation x = y (ptr-eq under ptr-erasure), else None."""
    ops = ("=",) + (("opaque:ptr-eq",) if "ptr-erasure" in chk.ext else ())
    if chk.op[n] in ops and len(chk.cur[n]) == 2:
        return tuple(chk.cur[n])
    return None


def check_ack(chk, s):
    """Checks an ack step; returns (arrays, values): the atoms hidden on the
    input side and on the output side. Fails through chk.fail."""
    fail = chk.fail
    nodes = [s.a, s.b, s.body] + list(s.arrays) + list(s.lemmas)
    nodes += [m for r in s.reads for m in r]
    for n in nodes:
        chk.live(n, "ack.shape", "node")
    arrays = {}  # head -> (I, E)
    for m in s.arrays:
        srt = array_sort(chk.sort[m])
        if chk.op[m] != "atom" or srt is None:
            fail("ack.def", "node %d is not an array atom" % m)
        if chk.head(m) in arrays:
            fail("ack.def", "array %d is listed twice" % m)
        arrays[chk.head(m)] = srt
    memo = {}
    sel = {}  # read node -> the head of its cell's value
    cells = {}  # value head -> (array head, index of its first read, value)
    for S, V, J in s.reads:
        args = chk.cur[S]
        if (
            chk.op[S] != "select"
            or len(args) != 2
            or chk.op[args[0]] != "atom"
            or chk.head(args[0]) not in arrays
        ):
            fail("ack.def", "node %d is not a read of a listed array" % S)
        if S in sel:
            fail("ack.def", "read %d is listed twice" % S)
        ah = chk.head(args[0])
        iw, ew = arrays[ah]
        if chk.op[V] != "atom" or chk.sort[V] != "bv%d" % ew:
            fail("ack.def", "the value %d is not an atom of the cell sort" % V)
        if chk.sort[J] != "bv%d" % iw:
            fail("ack.def", "the index %d is not of the array's index sort" % J)
        vh = chk.head(V)
        if vh in cells:
            ca, cj, _ = cells[vh]
            if ca != ah:
                fail("ack.def", "the value %d is a cell of two arrays" % V)
            if decide(chk, s, cj, J, memo) is not True:
                fail(
                    "ack.pair",
                    "reads %d share the cell %d but their indices %d, %d "
                    "are not decided equal" % (S, V, cj, J),
                )
        else:
            cells[vh] = (ah, J, V)
        sel[S] = (vh, J)
    # body = a with each read replaced by its value; each read's J = its
    # index with the reads below replaced (one walk, pairs memoized)
    seen = set()
    stack = [(s.a, s.body)] + [(chk.cur[S][1], J) for S, (_, J) in sel.items()]
    while stack:
        u, v = stack.pop()
        if (u, v) in seen:
            continue
        seen.add((u, v))
        if u in sel:
            if chk.op[v] != "atom" or chk.head(v) != sel[u][0]:
                fail("ack.shape", "read %d is not replaced by its value" % u)
            continue
        if chk.op[u] == "atom" and chk.head(u) in arrays:
            fail("ack.occurs", "array %d occurs outside a listed read" % u)
        cu, cv = chk.cur[u], chk.cur[v]
        if (
            chk.head(u) != chk.head(v)
            or api.sorts_differ(chk, u, v)
            or len(cu) != len(cv)
        ):
            fail(
                "ack.shape",
                "node %d is not node %d with the reads replaced" % (v, u),
            )
        stack.extend(zip(cu, cv))
    if not s.lemmas:
        if s.b != s.body:
            fail("ack.shape", "b is not the body (no lemmas)")
    elif chk.op[s.b] != "and" or list(chk.cur[s.b]) != [s.body] + list(s.lemmas):
        fail("ack.shape", "b is not and(body, lemmas)")
    cur = lambda m: chk.cur[m]  # noqa: E731
    if set(cells) & chk.symbols([s.a], cur):
        fail("ack.occurs", "a cell value occurs in a (not fresh)")
    if set(arrays) & chk.symbols([s.b], cur):
        fail("ack.occurs", "a reduced array occurs in b")
    # the lemmas: one per covered pair of cells
    covered = set()
    for n in s.lemmas:
        ef = _lemma(chk, n)
        e = ef and _eq_args(chk, ef[0])
        f = ef and chk.op[ef[1]] == "=" and chk.cur[ef[1]]
        if not e or not f or len(f) != 2:
            fail("ack.lemma", "lemma %d is not not(i = j) or v = w" % n)
        vc, vd = (chk.head(x) if chk.op[x] == "atom" else None for x in f)
        if vc not in cells or vd not in cells or vc == vd:
            fail("ack.lemma", "lemma %d does not equate two cells" % n)
        (ac, jc, _), (ad, jd, _) = cells[vc], cells[vd]
        if ac != ad:
            fail("ack.lemma", "lemma %d relates cells of two arrays" % n)
        fc, fd = chk.find(jc), chk.find(jd)
        if (chk.find(e[0]), chk.find(e[1])) not in ((fc, fd), (fd, fc)):
            fail("ack.lemma", "lemma %d: its equation is not of the cells' indices" % n)
        covered.add(frozenset((vc, vd)))
    by_array = {}
    for vh, (ah, j, _) in cells.items():
        by_array.setdefault(ah, []).append((vh, j))
    pairs = 0
    for cs in by_array.values():
        for k in range(len(cs)):
            for m in range(k + 1, len(cs)):
                pairs += 1
                if frozenset((cs[k][0], cs[m][0])) in covered:
                    continue
                if decide(chk, s, cs[k][1], cs[m][1], memo) is not False:
                    fail(
                        "ack.pair",
                        "cells %s and %s: no lemma and the indices %d, %d "
                        "are not decided distinct"
                        % (cs[k][0][1], cs[m][0][1], cs[k][1], cs[m][1]),
                    )
    if any(u >= 0 for u in chk.users[s.a]):
        fail("ack.used", "node %d has users" % s.a)
    chk.ack_stats["pairs"] += pairs
    chk.ack_stats["lemmas"] += len(s.lemmas)
    chk.ack_stats["cells"] += len(cells)
    return list(s.arrays), [c[2] for c in cells.values()]
