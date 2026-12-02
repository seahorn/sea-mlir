#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

"""The rule classes of utils/arena-check.py compare constants with their
sorts: 3 of bv8 is not 3 of bv16, true is not 1 of bv1.

Usage: arena-check-sorts.py <arena-check.py>
       arena-check-sorts.py --log <path>

--log writes an arena log (checked --unbound: its atom x has the unknown
sort ?, so the d sort checks pass) claiming
((x = 3:bv8) xor (x = 3:bv16)) = false by the bool class.

The log's d steps reject an ill-sorted node first, so each case builds its
nodes with the d sort check off and then runs one class on an ill-sorted
step directly (as a class run on other structures would: the views of an
elaborated log). Every case must be rejected, within a time bound (the
bool class once looped on a numeral read as a truth value). Prints one
`<case>: rejected [<kind>]` line per case, or `<case>: ACCEPTED`.
"""

import importlib.util
import json
import signal
import sys

if sys.argv[1] == "--log":
    lines = [
        {"t": "arena", "version": 1},
        {"t": "d", "id": 0, "op": "atom", "sort": "?", "text": "x", "args": []},
        {"t": "d", "id": 1, "op": "num", "sort": "bv8", "val": "3", "args": []},
        {"t": "d", "id": 2, "op": "num", "sort": "bv16", "val": "3", "args": []},
        {"t": "d", "id": 3, "op": "=", "sort": "bool", "args": [0, 1]},
        {"t": "d", "id": 4, "op": "=", "sort": "bool", "args": [0, 2]},
        {"t": "d", "id": 5, "op": "xor", "sort": "bool", "args": [3, 4]},
        {"t": "d", "id": 6, "op": "false", "sort": "bool", "args": []},
        {
            "t": "e",
            "id": 0,
            "a": 5,
            "b": 6,
            "rule": "bool.x",
            "class": "bool",
            "hints": [],
        },
        {"t": "q", "in": [5], "out": [6]},
    ]
    with open(sys.argv[2], "w") as f:
        f.writelines(json.dumps(o) + "\n" for o in lines)
    sys.exit(0)

spec = importlib.util.spec_from_file_location("arena_check", sys.argv[1])
ac = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ac)


class Case:
    def __init__(self):
        self.chk = ac.Checker()
        self.chk.check_sort = lambda s, op: None  # ill-sorted nodes pass
        self.n = 0

    def d(self, op, sort, args=(), val=None):
        s = ac.Step("d", self.n + 1)
        s.id, s.op, s.sort, s.args = self.n, op, sort, tuple(args)
        s.val, s.text = val, "v%d" % self.n
        self.chk.step = s
        self.chk.do_d(s)
        self.n += 1
        return s.id

    def num(self, v, w):
        return self.d("num", "bv%d" % w, val=v)

    def run(self, cls, a, b, param=None):
        del self.chk.check_sort  # the class reads sorts as the checker does
        s = ac.Step("e", self.n + 1)
        s.id, s.a, s.b, s.rule, s.cls, s.hints = 0, a, b, cls + ".x", cls, ()
        self.chk.step = s
        try:
            why = ac.RULE_CLASSES[cls](self.chk, s, param)
        except ac.Reject as r:
            return "rejected [%s]" % r.kind
        return "rejected [class]" if why else "ACCEPTED"


def eq_bv8_bv16():
    """(3:bv8 = 3:bv16) = true"""
    c = Case()
    e = c.d("=", "bool", [c.num(3, 8), c.num(3, 16)])
    return c.run("bool", e, c.d("true", "bool"))


def eq_bool_bv():
    """(true = 3:bv8) = false (the bool class looped)"""
    c = Case()
    e = c.d("=", "bool", [c.d("true", "bool"), c.num(3, 8)])
    return c.run("bool", e, c.d("false", "bool"))


def eq_bool_bv1():
    """(true = 1:bv1) = true"""
    c = Case()
    e = c.d("=", "bool", [c.d("true", "bool"), c.num(1, 1)])
    return c.run("bool", e, c.d("true", "bool"))


def xor_eq_widths():
    """((x = 3:bv8) xor (x = 3:bv16)) = false: x's compare atoms"""
    c = Case()
    x = c.d("atom", "bv8")
    e1 = c.d("=", "bool", [x, c.num(3, 8)])
    e2 = c.d("=", "bool", [x, c.num(3, 16)])
    return c.run("bool", c.d("xor", "bool", [e1, e2]), c.d("false", "bool"))


def push_bv_bool():
    """(ite(c, u, v) = r) = ite(c, ite(c, u = r, v = r), v = r), r bool"""
    c = Case()
    cnd, u, v = c.d("atom", "bool"), c.d("atom", "bv8"), c.d("atom", "bv8")
    r = c.d("atom", "bool")
    a = c.d("=", "bool", [c.d("ite", "bv8", [cnd, u, v]), r])
    eu, ev = c.d("=", "bool", [u, r]), c.d("=", "bool", [v, r])
    b = c.d("ite", "bool", [cnd, c.d("ite", "bool", [cnd, eu, ev]), ev])
    return c.run("bool", a, b)


def eval_eq_widths():
    """(3:bv8 = 3:bv16) = true by evaluation"""
    c = Case()
    e = c.d("=", "bool", [c.num(3, 8), c.num(3, 16)])
    return c.run("eval", e, c.d("true", "bool"))


def eval_sides():
    """3:bv8 = 3:bv16 by evaluation"""
    c = Case()
    return c.run("eval", c.num(3, 8), c.num(3, 16))


def ac_sides():
    """bvand(x, 0:bv8) = 0:bv16"""
    c = Case()
    a = c.d("bvand", "bv8", [c.d("atom", "bv8"), c.num(0, 8)])
    return c.run("ac", a, c.num(0, 16), "bvand")


def ac_term():
    """bvadd(x, 3:bv16) = bvadd(x, 3:bv8), both of sort bv8"""
    c = Case()
    x = c.d("atom", "bv8")
    a = c.d("bvadd", "bv8", [x, c.num(3, 16)])
    return c.run("ac", a, c.d("bvadd", "bv8", [x, c.num(3, 8)]), "bvadd")


def lin_sides():
    """3:bv8 = 3:bv16 as linear forms"""
    c = Case()
    return c.run("lin", c.num(3, 8), c.num(3, 16))


def lin_term():
    """x + 259:bv16 = x + 3 at bv8"""
    c = Case()
    x = c.d("atom", "bv8")
    a = c.d("bvadd", "bv8", [x, c.num(259, 16)])
    return c.run("lin", a, c.d("bvadd", "bv8", [x, c.num(3, 8)]))


def lin_eq():
    """(x = 3:bv16) = (x = 3:bv8), x of bv8"""
    c = Case()
    x = c.d("atom", "bv8")
    a = c.d("=", "bool", [x, c.num(3, 16)])
    return c.run("lin", a, c.d("=", "bool", [x, c.num(3, 8)]))


def slice_sides():
    """3:bv8 = 3:bv16 as segments (a regression guard only: the width
    check of the slice class already refused it before the sort checks)"""
    c = Case()
    return c.run("slice", c.num(3, 8), c.num(3, 16))


def timeout(signum, frame):
    raise TimeoutError()


signal.signal(signal.SIGALRM, timeout)
for case in (
    eq_bv8_bv16,
    eq_bool_bv,
    eq_bool_bv1,
    xor_eq_widths,
    push_bv_bool,
    eval_eq_widths,
    eval_sides,
    ac_sides,
    ac_term,
    lin_sides,
    lin_term,
    lin_eq,
    slice_sides,
):
    signal.alarm(10)
    try:
        r = case()
    except TimeoutError:
        r = "TIMEOUT"
    signal.alarm(0)
    print("%s: %s" % (case.__name__, r))
