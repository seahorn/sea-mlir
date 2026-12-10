# Rewrite logs of the Expr rewriter

Status: design (A0) and first implementation (A1). The Expr rewriter
(`include/sea/Expr/ExprRewriter.hh`, the rules of `sea-vc --simplify`)
writes a certificate log in the arena log format v1 (Arena.md, "Log
format"; ArenaFormat.md, "The certificate"), so that the checkers of the
arena, `utils/arena-check.py` and the Lean checker, check its rewrites.
The arena and its checkers are not changed by this; the log is a client
of the format.

Scope: `sea-vc --simplify` without `--seam`. SeaM's rewriting is
interleaved with the encoding and needs premises; it keeps its own trail
(`--seam-trail`, SeaM.md) and is not covered here.

## The log unit: one solver check

`--simplify` is the final pass of the encoding (tools/sea-vc/sea-vc.cpp,
after `genVc`): every side condition and every guarantee is rewritten
(`SeaOpSem::simplify`, one rewriter and one cache per VC), the query is
built from them (`mkQuery`: the conjunction of the side conditions and the
negated conjunction of the guarantees, with the folds of `boolop::land` /
`lneg`), and the query is rewritten again. The raw VC exists before this
pass: without `--simplify` the query is `mkQuery` over the unrewritten
parts.

One log covers this pass for one check:

- input: the query as sea-vc builds it without `--simplify`, `mkQuery`
  over the encoded side conditions and guarantees, one root;
- output: the query after the pass, one root.

What comes after the pass is outside the log: the fold of top-level
facts (`--vc-fold-top-eqs`, on by default with `--simplify`; it is
equisatisfiable, not equivalent, FoldTopEqs.md), the solver boundary
(`SeaOpSem::solverTerm`) and the Ackermann lowering. The output file is
therefore not the query the solver gets; it is the query the next step
of the pipeline gets. The rewriter's cache must be empty when the log
starts (without `--seam` nothing is rewritten during the encoding; the
writer checks it, `vc.rewrite-log-cache`), so every cached result the
pass reuses was logged in the same log.

One process makes one log. Options that make several checks in one
process (case splits), or run checks as processes of their own
(`--check-inb`, `--unroll-check-cuts`), and `--reach` are refused with
`--rewrite-log`.

## Steps

The writer imports Expr nodes into an arena with the arena's own bridge
(`ExprBridge`, Arena.md "Import and export"), only to name nodes and write
`d` steps; it never rewrites there. Ids are the arena's.

- A node: one `d` step the first time a step or a root names it. Expr is
  hash-consed and the bridge maps each Expr node to one arena node, so a
  term has one id. The sort of a foreign node (`select`, `store`,
  `const-array`, ...) is resolved through the type checker before its `d`
  step is written, so no `d` step has the sort `?`.
- A firing: a rule call that changed its term (`processTopFrame`, the
  call of `doRewrite`; the hook of the SeaM trail). The term the rules see
  is the frame's node over its rewritten kids, `lhs`; the result is `rhs`.
  The step is `e lhs rhs` with the rule label and its checker class (the
  table below).
- A rebuilt parent: no step. The node over the rewritten kids is a `d`
  step whose arguments are the kids' results; each result is in the class
  of its kid by earlier `e` steps, so the checker's congruence closure
  puts the rebuilt node in the class of the original.
- A cache hit: no step. The cache maps a term to its result only after
  the steps that relate them were logged (the cache starts empty).
- A follow-up (`RW_n`): the result is rewritten again as a new frame; its
  firings are `e` steps of their own, chained by congruence.
- The roots: the header refers to the input file by name and hash (the
  input by reference, ArenaFormat.md); the input's nodes are the file's
  lines, and `q.in` is the file's root. `q.out` is the output root.

### The left side of a firing is a fresh copy when it has users

The checker derives patches: after `e a b` every current use of `a` moves
to `b` (Arena.md, "Patches and merges"), and the output binding compares
the output file with this current structure. The Expr rewriter does not
patch: a node rewritten in one place may stay unchanged elsewhere (a
cached result of another call, a term the rules return as final, the
input's own parents). A patch of those uses would make the checker's
output tree differ from the Expr output.

So when `lhs` already has users in the log (a `d` step that names it as
an argument), the writer defines a copy of it, a `d` step with the same
operator and arguments, and states `e copy rhs`. The copy is in the class
of `lhs` by congruence and has no users, so no patch happens, and the
current structure of every node is its `d` structure. A `lhs` without
users is used directly. The cost is one `d` step per such firing.

### The query assembly

After the side conditions and guarantees are rewritten, sea-vc builds the
query from the results with the folds of `land` / `lneg` (a part that
became true is dropped, false absorbs, `!!x` is x). The writer relates
the two through the plain conjunction, `plain(S, G) = and(S, not(and(G)))`
(an empty `and` is `true`), built without folds:

- `e raw-query plain(raw parts)`: the input root, `mkQuery` over the raw
  side conditions and guarantees, against the plain conjunction of them;
- `plain(raw parts)` and `plain(rewritten parts)` are congruent (each part
  is in the class of its rewrite): no step;
- `e plain(rewritten parts) query`: the plain conjunction of the
  rewritten parts against the query sea-vc built from them.

Both have the label `vc.query-fold` and class `bool`; a step whose two
sides are one node is not written.

### Header

```
{"t":"arena","version":1,"input":"<p>.in.terms","input-hash":"sha256:..."}
```

The input by reference, as `sea-rewrite-bench --arena-log-input-ref`
writes it. No `rules` field: the e steps are not rule programs (no `rid`,
no `bind`); the class field is the claim the checker checks.

### Files

`sea-vc --simplify --rewrite-log=<p>` writes `<p>.in.terms`,
`<p>.out.terms` (the term format; foreign operators as `app`, arrays and
other non-BV sorts as `other`) and `<p>.log`. Check:

```
utils/arena-check.py <p>.log --input <p>.in.terms --output <p>.out.terms
```

Errors (sea-vc stops, exit 1):

- `vc.rewrite-log`: a file cannot be written, or a node has no sort;
- `vc.rewrite-log-runs`: a second VC run in the process (one log per
  process), or no `--simplify` rewriter;
- `vc.rewrite-log-cache`: the rewriter's cache is not empty when the log
  starts (a cached result would not be in the log);
- `vc.rewrite-log-nested`: a rule call inside a rule call (its cached
  results would not be in the log); no file is written.

Option combinations that make several checks (`--reach`, `--split*`,
`--check-inb`, `--unroll-check-cuts`, `--mem=lambda`) and `--seam` are
refused when the command line is read.

## Rule labels and classes

A rule call may count several names (RewriteStats::count): the rule and
the reasons of its decisions (`cmp.bvnum` in an equation that the ite
push resolved). The label of a step is `cmp.ite-push` when the call
counted it, else the first name counted that is not bookkeeping
(`decide.*`, `premise.*`). A call that changed its term and counted no
name is `rw.unlabeled`.

The class is chosen by the label; the checker re-checks it, so a wrong
class is a rejection, never a wrong `ok`. `none`: no class decides the
rule; the step's class field is `none` (not absent: the checker would
read a class from the label's first component, and `cmp.bvnum` at a
pointer compare is not a `cmp` step), and the checker rejects it
(`e.rule-unknown`) unless the label is trusted (`--allow-unchecked`) or
the untrusted oracle accepts it (`--oracle=z3`, verdict `partial`).

A firing whose left side is a foreign operator (`ptr-eq`,
`ptr-index-nusw`, `select`, ...) has the class `none` whatever its label:
the classes do not interpret its root. Its label is `foreign.` followed
by the first `ptr.*` or `row.*` name the call counted, else by the rule
as above (a call at `ptr-eq` may count a normalization of its operands
first, such as `bv.ac.mul`, or only the decision of an ite push,
`cmp.bvnum`): `foreign.ptr.eq.order`, `foreign.cmp.bvnum`. So
`--allow-unchecked foreign.cmp.bvnum` trusts only the steps at foreign
operators, not the `cmp.bvnum` steps the `eval` class checks.

| label | rewrite | class |
|---|---|---|
| `bool.and`, `bool.or` | flatten, sort, dedupe, absorb, x with !x | `ac(and)`, `ac(or)` |
| `bool.neg` | `!true`, `!false`, `!!x` | `bool` |
| `bool.neg-ite` | `!ite(c,x,y) ~> ite(c,!x,!y)` | `bool` |
| `bool.impl` | `a => b` folds and `!a | b` | `bool` |
| `bool.ite-neg-cond`, `bool.ite-and-or`, `bool.ite-same-cond` | Boolean ite | `bool` |
| `ite.true`, `ite.false`, `ite.bool`, `ite.neg-cond` | ite with a constant or negated condition, Boolean arms | `bool` |
| `ite.same` | `ite(c,t,t) ~> t` (also t, e with one canonical sum) | `bool` (the canonical case is not decided) |
| `bv.ite-merge` | `ite(c,a,ite(d,a,f)) ~> ite(c|d,a,f)` | `bool` |
| `cmp.neq` | `a != b ~> !(a = b)` | `bool` |
| `cmp.ite-push` | `ite(c,x,y) = w ~> ite(c, x = w, y = w)` with decided leaves | `bool` (its push check) |
| `cmp.bvnum` | two numerals compared | `eval` |
| `cmp.refl` | `a = a`, or equal canonical sums | `lin` |
| `cmp.cancel`, `cmp.congruence` | linear difference, low zero bits | `lin` |
| `bv.eq.refl`, `bv.eq.linear`, `bv.eq.low-zero`, `bv.eq.low-zero2` | linear equations | `lin` |
| `bv.eq.order` | `a = b ~> b = a` | `bool` |
| `bv.eq.bool`, `bv.eq.ite-const` | `p = true ~> p`; ite of numerals against a numeral | `bool` |
| `add.normalize`, `add.cancel-neg`, `sub.const`, `sub.self` | sums: sort, fold numerals, cancel | `lin` |
| `bv.ac.mul`, `bv.ac.and`, `bv.ac.or`, `bv.ac.xor` | AC normal form, units, zeros | `ac(bvmul)`, `ac(bvand)`, `ac(bvor)`, `ac(bvxor)` |
| `bv.concat.flatten`, `bv.concat.merge`, `bv.concat.num` | concat | `slice` |
| `bv.extract.concat`, `bv.extract.extract`, `bv.extract.full`, `bv.extract.num` | extract | `slice` |
| `bv.zext.num`, `bv.sext.num` | extension of a numeral | `eval` |
| `row.const-array` | `select(const-array(I,v), j) ~> v` | none (array axiom: the array class, A3) |
| `add.pull-ite`, `ptrindex.*`, `ptr.*`, `cmp.same-base`, `sub.same-base`, `diff.*`, `offset.flat` | pointer rules and ite lifting through a foreign operator | none |
| `vc.query-fold` | the query assembly (above) | `bool` |

The pointer rules fire only on queries with pointers (programs with
memory). The BV programs the first version targets have none. Under the
format's uninterpreted reading some pointer steps are not even valid
(`ptr.eq.order`, `ptr-eq(p, q) ~> ptr-eq(q, p)`, holds for pointer
equality, not for every function), so neither a class nor the oracle can
accept them: certifying them needs a pointer layer in the format, or a
log of the erased query.

## Arrays

The term format has a foreign layer: `select`, `store` and `const-array`
are uninterpreted `app`s, and arrays have the sort `other`
(ArenaFormat.md, "The foreign layer"). The writer uses it, so queries
with arrays are logged; only steps that need the array axioms
(`row.const-array`) have no class. An array class is milestone A3 of the
array plan; until then such steps are `partial` under the oracle, which
reads `select`, `store` and `const-array` as uninterpreted too and so
cannot decide them either: they are `undecided`.

`--ackermannize=auto` lowers read-only arrays after the pass, so it does
not change the log.

## The checkers' paths

The log has no patches (the fresh copies) and no `x` steps; rebuilt
parents are left to congruence. The Python checker and the Lean general
path (`sea-arena-elab`, then `sea-arena-vcheck`) derive them. The Lean
direct path (`sea-arena-vcheck --arena`) follows forward edges only (`e`
steps and merges) from each input root to its output root, so a log
whose root is reached through a rebuilt parent is outside it (`fast.q`).
Logging an explicit `cong` step per rebuilt parent would put such logs on
the direct path; not done (not a goal of this version).

## The oracle (untrusted, QA)

`arena-check.py --oracle=z3` sends a step that no class decides to z3: the
query `a != b` over the two sides' `d` trees, with the atoms as constants
and the foreign operators as uninterpreted functions over one sort for
`other`, bounded by `--oracle-rlimit` (z3's resource limit, deterministic,
not a timeout). Before the full trees it tries the sides cut at depth
`--oracle-depth`, below which every node is a constant of its class
(sound: the classes are facts of the log).

- unsat: the step holds; counted per label in `oracle:`, verdict at best
  `partial`, never `ok`. The oracle is a solver, not a proved procedure.
- sat on a query without foreign symbols: the step is false, rejected
  (`e.oracle-refuted`).
- unknown, rlimit, or sat with foreign symbols (an uninterpreted reading
  is not the array theory): `e.oracle-undecided`, rejected unless the
  step has no class and its label is in `--allow-unchecked`.

`--oracle-on-fail` also sends a step whose class rejects it to the
oracle (a class is complete only up to its caps: `bool` has depth and
assignment bounds); such steps are counted apart, in `oracle-fallback:`.
If the oracle does not accept such a step, it is rejected:
`--allow-unchecked` never overrides a class rejection.
