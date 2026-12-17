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

That is version 1: the bit-vector core alone, as every log of a pure
bit-vector query is written. A log that needs a layer beyond it is version
2 and lists its layers, `bv` first:

```
{"t":"arena","version":2,"layers":["bv","ptr-erasure","arrays"],"input":...}
```

`ptr-erasure`: the query has pointer operators or sorts (section
"Pointers"); `arrays`: with `--rewrite-log-arrays`, the query has array
operators (section "Arrays"). The term files follow the same scheme
(ArenaFormat.md, "Versions and layers"): `sea-terms 1` is the core; a log
with layers has term files with the same layers, `sea-terms 2 bv ptr-erasure`,
`sea-terms 2 bv arrays` or `sea-terms 2 bv ptr-erasure arrays`. The
checker refuses a term file that lists a layer its log lacks, and one with
a pointer operator whose header lacks `ptr-erasure` (both `terms.layer`);
a file that lists fewer layers than its log is read with those it lists.
A version 1 header with a layer list is refused (`log.format`), as is a version the checker does not read
(`log.version`) and a layer it does not support (`log.layer`). Checkers
that read only version 1 (the Lean readers) refuse version 2 logs and
term files whole.

The input by reference, as `sea-rewrite-bench --arena-log-input-ref`
writes it. No `rules` field: the e steps are not rule programs (no `rid`,
no `bind`); the class field is the claim the checker checks.

### Files

`sea-vc --simplify --rewrite-log=<p>` writes `<p>.in.terms`,
`<p>.out.terms` (the term format; foreign operators as `app`, arrays and
other non-BV sorts as `other`, pointers as `bv<w>` under `ptr-erasure`)
and `<p>.log`. Check:

```
utils/arena-check.py <p>.log --input <p>.in.terms --output <p>.out.terms
```

Errors (sea-vc stops, exit 1):

- `vc.rewrite-log`: a file cannot be written, a node has no sort, or a
  rule fired at a pointer operator in a log without `ptr-erasure` (its
  input has no pointer);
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
counted it (an equation decided through ites counts it, besides the
reasons of its leaves), else the first name counted that is not bookkeeping
(`decide.*`, `premise.*`). A call that changed its term and counted no
name is `rw.unlabeled`.

The class is chosen by the label; the checker re-checks it, so a wrong
class is a rejection, never a wrong `ok`. `none`: no class decides the
rule; the step's class field is `none` (not absent: the checker would
read a class from the label's first component, and `cmp.bvnum` at a
pointer compare is not a `cmp` step), and the checker rejects it
(`e.rule-unknown`) unless the label is trusted (`--allow-unchecked`) or
the untrusted oracle accepts it (`--oracle=z3`, verdict `partial`).

A firing whose left side is a foreign operator that is not a pointer
operator (`select`, `store`, `const-array`) has the class `none` whatever
its label: the classes do not interpret its root. Its label is `foreign.`
followed by the first `row.*` name the call counted, else by the rule as
above: `foreign.row.const-array`. So `--allow-unchecked
foreign.row.const-array` trusts only that rule's steps at array
operators. A firing at a pointer operator keeps its plain rule label (the
first `ptr.*` name the call counted, else `cmp.ite-push`, else the rule)
and has the class `ptr(<class>)` of the table in "Pointers"; one that the
table does not list is `foreign.<label>` with class `none`. A checker
without the `ptr` class (Lean) rejects those steps; trusting a plain label
there (`--allow-unchecked cmp.ite-push`) also trusts that label's steps at
pointer operators.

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
| `ptrindex.*`, `ptr.*`, `diff.*`, `cmp.same-base` at a pointer operator | pointer rules | `ptr(<class>)` ("Pointers") |
| `add.pull-ite`, `sub.same-base`, `offset.flat` | ite lifting through a foreign operator, offsets | none |
| `vc.query-fold` | the query assembly (above) | `bool` |

A step whose root is not a pointer operator keeps its class even when
its sides hold pointer terms. In a log with `ptr-erasure` a plain class c
means "c, else c modulo the erasure": when c rejects the sides as they
are, the Python checker runs c again on their erasures (section
"Pointers"). The Lean checkers, which have no erasure, reject the few
such steps that need it (`e.<class>`).

## Pointers (layer ptr-erasure)

The checker reads a pointer operator as the bit-vector term the solver
boundary erases it to: the solver never sees a pointer, so the claim
"input and output are equivalent" is about the erased queries, and the
erasure is what each pointer operator means to it. (A pointer theory with
provenance, PtrSort.md, would replace these definitions; the log format
and the writer would stay.)

The boundary is `SeaOpSem::solverTerm` (lib/VC/OpSem.cpp): with
`--simplify` it is `SeaMRewriter::solverTerm` (include/sea/Expr/
SeaMRules.hh), whose last step is `expandPtrIndex`, the
`PtrIndexExpander::expand` of include/sea/Expr/ExprOpPtr.hh with SeaM's
flat sum (`Rules::flat`) as the arithmetic of a node: the same value as
the default arithmetic, so the checker uses the value
(test/Expr/ptr-defs-check.test checks both against the definitions below).
`ptr(w)` is `bv(w)`; the writer gives pointer atoms and nodes the sort
`bv<w>` in the term files and the `d` steps (`ExprBridge::
setPtrSortAsBv`). Integer arguments (strides, constants, the offset `K`,
overlap widths) are atoms of sort `other` named by the integer as the
Expr library prints it: a decimal, or for a magnitude of 65535 or more
`0x` and the hexadecimal digits, the sign after the `0x`
(`TerminalTrait<mpz_class>::print`, include/sea/Expr/ExprOpCore.hh).

Under the layer the names of these operators are reserved, `ptr-segment`
excepted (it stays foreign). A node with one of them that has the wrong
number or sorts of arguments, an `other` argument that is not an integer
atom, or an overlap width below 1 is malformed: `d.sort`, at the `d` step
of a log and at the line of a term file (the arena-check.py `ptr_ok`, the
Lean checker's `Sem.ptrOk`). Without the layer such a node is foreign.

| operator (term file name) | definition (w the address width) |
|---|---|
| `ptr-index`, `ptr-index-nusw`, `ptr-index-nuw` `(b, x1, s1, ..., xm, sm, c, K)` | `b + x1*s1 + ... + xm*sm + c + K` mod 2^w (the promise of `-nusw` / `-nuw` is not part of the value) |
| `offset (x1, s1, ..., c, K)` | `x1*s1 + ... + c + K` |
| `ptr-diff (p, q)` | `bvsub(p, q)` |
| `addr`, `ptr-to-int`, `ptr-to-bits`, `ptr-from-int`, `ptr-from-bits` `(p)` | `p` |
| `ptr-eq (p, q)` | `p = q` |
| `overlap (p, n, q, m)` | `p = q` if n = m = 1; true if n or m >= 2^w; else `(q - p) <u n or (p - q) <u m` |
| `ptr-segment (k, a)` | not defined: the boundary erases it to the constant `obj.<k>` and states `obj.<k> = a` as a layout fact outside the query; a step that needs it is rejected |

The definitions are in one place, `PTR_DEFS` in utils/arena-check.py.
test/Expr/ptr-defs-check.test (an oracle) checks them against the
boundary's erasures (flat and default arithmetic) on generated terms of
every operator.
The class `ptr(<class>)` first runs `<class>` on the two sides as they
are (pointer nodes opaque: what holds for every reading of them holds for
the erasure); if it fails, the checker erases both sides over the current
structure (each pointer node replaced by its definition, every node above
one rebuilt; nodes of the checker's own, outside the binding), states each
definition `n = def(n)` as a fact, and runs `<class>` on the erased sides.
A step of another class gets the same retry in a log with the layer
(`ptr.retried:` counts them, `ptr.erased:` the `ptr(...)` steps that
needed the erasure).
On the erased sides an address is a sum of numerals and indices, and
three readings decide what a class alone would leave open (no fact is
cited for them; each is exact): an erased node over constants is its
value (`ptr-from-int 16` indexed by 1 is 17); the `bool` class decides a
compare of two bit-vector values by their linear difference (0: equal; a
nonzero constant mod 2^t, t the least trailing-zero count of its
coefficients: different) and otherwise keeps one atom per difference, up
to sign, reading linear arithmetic over ites arm by arm; a `ptr(lin)`
step the `lin` class rejects (a cancellation below an ite: `lin` keeps
the ite as a leaf) is retried with `bool`. The erasure is of the whole
sides: on a step with any pointer node these decisions apply to every
compare on its erased sides, pointer or not (each is exact for all
values of the leaves). On sides that are not erased
the `bool` class does none of this: there a leaf is decided by a fact the
step cites (test/Expr/arena-lemmas.test).
A log without the layer checks as before; a `ptr(...)` step in such a
log is rejected. A log with the layer is version 2 (section "Header"):
a checker that does not support the layer refuses it (`log.layer`), and
the Lean readers, which read version 1 only, refuse it whole.

The writer's classes at a pointer operator:

| label | rewrite | class |
|---|---|---|
| `ptr.eq.order`, `ptr.overlap.order` | `ptr-eq(p, q) ~> ptr-eq(q, p)` | `ptr(bool)` |
| `cmp.ite-push`, `cmp.bvnum`, `ptr.overlap.decided`, `ptr.overlap.ite-push` | an ite push over addresses, leaves decided by numerals | `ptr(bool)` |
| `ptrindex.pull-ite`, `ptrindex.pull-ite-index`, `diff.ite-same-base` | ite lifting | `ptr(bool)` |
| `ptrindex.trivial`, `ptrindex.fold`, `ptrindex.fold-dropped-flags`, `ptrindex.merge`, `ptrindex.absorb-k`, `ptrindex.cancel-neg`, `ptrindex.base-num` | node arithmetic | `ptr(lin)` |
| `ptr.eq.cancel-num`, `ptr.overlap.cancel-num`, `diff.self`, `diff.same-base`, `diff.erase`, `cmp.same-base` | linear | `ptr(lin)` |
| another label with a class in the table of "Rule labels and classes" | | `ptr(<that class>)` |

A rule that holds only under provenance or a promise is rejected: a
decision that two objects' addresses differ (`cmp.diff-base`, premise
A-SEP), that an access of size 0 is vacuous (A-NULL), or that a `-nusw`
node does not wrap. Such a decision counts a `premise.*` name; the
writer logs the step like any other (the log has no premises), and the
checker rejects it. None fired (as of v0.9.2) in the logs of 66 bench
queries and 186 test/VC queries with `--lower --simplify`;
test/Expr/arena-check-ptr.test has hand-written ones.

### What the Lean checkers would need

- The header: read version 2 and its layer list, refuse an unknown layer;
  with `ptr-erasure`, read the term
  files' pointer atoms and nodes as `bv<w>` (they already are) and the
  integer arguments as literals.
- The definitions: one `def` per operator of the table, over the
  bit-vector model of the BV slice (`BitVec w`): `ptr-index*` and
  `offset` a sum of products with numerals, `ptr-diff` `bvsub`, the
  markers the identity, `ptr-eq` equality, `overlap` the disjunction of
  two `bvult`. Their soundness is definitional: the claim is stated over
  the erased query, so no lemma relates them to a pointer model.
- The class `ptr(<class>)`: an elaboration step that unfolds the
  definitions in the two sides (new nodes, each with its definitional
  fact), then the existing class proof on the unfolded sides. The `lin`
  steps unfold to sums and products by numerals (`lin`'s linear forms);
  `ptr.eq.order` and the ite pushes unfold to `=` and `ite` (the `bool`
  class's propositional abstraction with equality atoms). No new class
  proof is needed; the new proof obligation is that the unfolding of a
  node is equal to it, which holds by the definitions (`rfl` per
  operator).

## Arrays

Without `--rewrite-log-arrays` (the default), the writer uses the term
format's foreign layer: `select`, `store` and `const-array` are
uninterpreted `app`s, and arrays have the sort `other` (ArenaFormat.md,
"The foreign layer"). Steps that need the array axioms (`row.const-array`)
then have no class.

### The layer arrays

With `sea-vc --rewrite-log-arrays`, a query with array operators gets the
layer `arrays` in the header (version 2) and term files `sea-terms 2 bv
[ptr-erasure] arrays`
(ArenaFormat.md, "The arrays layer"): arrays of bit-vectors indexed by
bit-vectors have the sort `array<bvI,bvE>` (a pointer index or element is
`bv<w>` under ptr-erasure), and `select`, `store` and `const-array` have
the SMT-LIB meaning. A term the type checker has no type for (a shadow
memory keyed by a `ptr-index` over a bit-vector base) gets its sort by
structure: the base's width for such an index, the array's for a store
or an ite, the cells' for a read. Other arrays stay foreign. A log or term file with
array sorts or operators and without the layer is refused (`d.sort`,
`d.arity`, `terms.format`), as is a term file naming a layer its log does
not list (`terms.layer`); a checker without the layer refuses the log
(`log.layer`). The checker's part is `utils/arena_arrays.py`, loaded
only for such logs.

The writer gives the class `array` to the rules at an array operator that
the class decides: `row.const-array`, `row.store`, `row.store-hit`,
`row.store-skip`, `row.ite`, `wow.collapse`, `wow.squash`,
`wow.const-same`, `wow.self`, and `arr.const-eq` at an equation of two
const-arrays. A `ptr.load-resolve` step (a pointer loaded back from the
bytes a store wrote, exposed by the reads the array rules resolve) has the
class `ptr(slice)`. Every other rule there
(`wow.commute`, `row.smap-*`, `row.mfill-*`, `row.mgen-*`) has no class
and keeps the label prefix `foreign.`. A rule at an `ite` of arrays keeps
its own class (`ite.same`, `bv.ite-merge`: `bool`, arrays as atoms).

Which labels fire: without `--simplify-arrays` only `row.const-array`
is reachable from `--simplify` (no `--seam`), and in practice it does not
fire: OpSem already reads a load of a `sea.mem.const` memory as its value.
With `sea-vc --simplify --simplify-arrays` the flat array rules
(include/sea/Expr/FlatArrayRules.hh, each rule with its source) fire:
`row.store-hit` (a hit after the skips), `row.store-skip` (the skips to
the first undecided store, ite or base), `row.store` (an undecided write:
ite(i = j, v, select(a, j)), no size guard), `row.ite`, `wow.collapse`,
`wow.squash` (at most 10 stores looked at below the write, the one
at the same index included, as z3), `wow.const-same`, `wow.self`, `arr.const-eq` (at an equation; the class `array` too). The
rules decide an index pair by the checker's own test: the linear
difference of the erased indices; a pointer object (`ptr-segment`) below
an index leaves the pair undecided. test/VC/simplify-arrays.test pins
`rule.array:`.

No size guard on `row.store`: after the rules only reads of base arrays
remain, the input of the Ackermann reduction. The expansion can grow a
query (one test input, Inputs/array_list_swap, 25 times in nodes). A
guard would be a later selectable mode with a counter, if corpus data
calls for it; first measure whether the growth is of the tree or of the
DAG, and whether it changes solve time.

| shape | a | b |
|---|---|---|
| read of a const-array | `select(const-array(v), j)` | `v` |
| read over write, hit | `select(store(M, i, v), j)`, i = j | `v` |
| read over write, skip (a chain) | `select(store(...store(M, i1, v1)..., ik, vk), j)`, each i != j | `select(M, j)`, or a hit / const below |
| read over write, expanded | `select(store(M, i, v), j)`, any store of the walk (after decided skips, also at a hit; the writer expands when i = j is undecided) | `ite(i = j, v, select(M, j))`, i = j as `=` or, under ptr-erasure, `ptr-eq` |
| read over ite | `select(ite(c, M, N), j)` | `ite(c, select(M, j), select(N, j))` |
| overwrite / squash | `store(store(...store(M, j, u)..., ik, vk), j, w)`, each ik != j | `store(store(...M..., ik, vk), j, w)` |
| store over a const-array | `store(const-array(v), j, v)` | `const-array(v)` |
| store of the own read | `store(M, j, select(M, i))`, i = j decided | `M` |
| ite of arrays | `ite(c, M, M)`, `ite(true, M, N)` | `M` |
| const = const | `const-array(v) = const-array(w)`, one sort | `v = w` |

An index fact i = j / i != j comes from, in order: one class; a cited
fact (the step's hints name an f step `ne` or `diff` of the two
indices); the linear difference (`lin`: i - j a numeral mod 2^t, zero at
the full width or nonzero in the low t bits); with ptr-erasure, the same
on the erased indices (a pointer index `ptr-index(p, k, s)` is
`p + k*s`). An undecided fact fails the step. Extensionality (two
arrays equal when every read is) is not in the class: no rule of the
first slice needs it.

`--ackermannize=auto` lowers read-only arrays after the pass, so it does
not change the log.

`--simplify-ackermann` adds one last step after the pass: the base
arrays the rules leave are replaced by their reads and consistency lemmas,
the step `ack`, a weak edge with hidden atoms on both sides
(ArrayAckermann.md). The output file is then the reduced query.

### What the Lean checkers would need (arrays)

- The header and term files: the sort `array<bvI,bvE>` as
  `BitVec I -> BitVec E` (functions: extensional by `funext`), `select`
  as application, `store` as a function update, `const-array` as a
  constant function. The core's definitions are untouched.
- The class `array`: one lemma per row of the table, each a few lines
  over function update (`Function.update_same`, `update_noteq`,
  `update_idem`, `update_eq_self`, `update_comm` for the squash's moved
  store). The read walk is the lemmas chained along the skips.
- The index facts: the existing `lin` normal form (a difference that is
  a numeral) and the f steps `ne` / `diff` as hypotheses; with
  ptr-erasure, the unfolding of `ptr(<class>)` before the walk.
- No solver call: every shape is premise-free given its index facts.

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
