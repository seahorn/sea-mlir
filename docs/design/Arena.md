# Arena rewriter

Status: experiment. `sea-terms --rewrite=dag` runs it on a term file or
an SMT-LIB query; sea-vc runs it only in its hidden comparison modes,
and `sea-vc --terms` imports through the arena core (`ExprBridge`).

The arena is a mutable, transient term DAG for bit-vector rewriting with
a certificate. A client imports a query from Expr, rewrites it in place
through three logged primitives and exports the result. The log is a
certificate: a checker that knows neither the arena nor its rules replays
it against the input and output queries. This page describes the arena,
its log and checker, the rule machine, the DAG-aware policy that decides
which rewrites to take, and the phases of a rewrite. The term files the
certificate is bound to are in docs/design/ArenaFormat.md; the
elimination of root equations (solve-eqs, drop-def) in
docs/design/SolveEqs.md.

Code map:

| part | code | tests |
|---|---|---|
| core, log | `include/sea/Expr/Arena/Arena.hh`, `ArenaLog.hh`, `lib/Expr/Arena.cpp` | `sea-arena-test`, `test/Expr/arena.test` |
| Expr import / export | `ExprBridge.hh`, `lib/Expr/ArenaBridge.cpp` | `sea-arena-test` |
| rule machine, engine | `Machine.hh`, `lib/Expr/ArenaMachine.cpp` | `sea-arena-test`, `test/Expr/arena-bv.test` |
| rules | `lib/Expr/ArenaBvRules.cpp` | `test/Expr/arena-*.test` |
| policies | `DagScheduler.hh`, `lib/Expr/ArenaDag.cpp` | `sea-arena-dag-test`, `test/Expr/arena-dag.test` |
| phases | `ArenaCompare.hh` (`runArena`), `RootElim.hh`, `SolveEqs.hh`, `LinEq.hh` | `test/Expr/arena-root-elim*.test`, `arena-solve-eqs.test`, `arena-lin-eq*.test` |
| checker | `utils/arena-check.py`, `utils/arena-certify.py` | `test/Expr/arena-check*.test`, `test/Tools/arena-certify.test` |
| obligations | `utils/arena-obligations.py`, `lib/Expr/ArenaObligations.def` | `test/Expr/arena-obligations.test` |
| drivers | `tools/sea-terms`, `tools/sea-rewrite-bench`, `sea-vc --x-arena-compare` | `test/Tools/sea-terms.test`, `test/VC/arena-*compare.test` |

Code comments name parts of the design by the stage that built them: P3
is the BV slice, P3b the matching machine (lemmas, facts, obligations),
P4a the DAG-aware scheduler.

## Phases of a rewrite

`runArena` (`lib/Expr/ArenaCompare.cpp`) runs, on one arena, one log
and one rule file:

1. the size phase: the policy's rules to their fixpoint;
2. root elimination (`--rewrite-root-elim`, off): rounds, each followed
   by a size phase ("Root elimination");
3. solve-eqs (on with `--rewrite=dag`): phases, each followed by a size
   phase (SolveEqs.md);
4. with drop-def on: the definitions drop-def will remove are marked
   dying ("The size phase before drop-def");
5. lin-eqs (on with `--rewrite=dag`), followed by a size phase when it
   fires ("Linear equations");
6. with drop-def on: a last size phase unless lin-eqs fired, then
   drop-def's `w` steps.

The size phases after a round or phase are incremental and end with a
whole-cone check of the fixpoint ("Rounds and the other phases").
`--rewrite-effort=fast` bounds the rounds and phases. Counters per phase:
`rewrite.root-elim`, `rewrite.solve-eqs`, `rewrite.solve-eqs2`,
`rewrite.lin-eqs` (`sea-terms --agent`).

## Arena core

### Data layout

Nodes are rows of a struct-of-arrays table, indexed by `NodeId` (u32).
A killed node stays in the table as a tombstone, so an id the log names
names one term for the life of the arena and of its log. The one
exception is a speculation's nodes that nobody saw: a rejected
speculation gives its rows back, and the next nodes reuse their ids
("Speculation").

| column | type | content |
|---|---|---|
| op | u8 | `arena::Op` |
| flags | u8 | killed, tentative, wide numeral, root |
| sort | u32 | `Sort`: 0 = Bool, w = bv(w), other, unknown |
| param | u64 | operator parameter (below) |
| argBegin, arity | u32 | the arguments: a slice of the edge pool |
| fanout | u32 | uses: argument edges of live nodes plus root slots |
| termKey | u64 | cached term key, 0 when stale ("Structural order keys") |
| rank | u32 | above every argument's rank (cycle guard, below) |
| firstUse | u32 | head of the node's use list |

The edge pool has one row per argument slot: target, user, and the next
and previous edge in the target's use list. The use lists are intrusive
and doubly linked: no allocation per node, removing an edge takes
constant time, and iterating the users of a node takes time proportional
to its fanout. A patch rewrites the edge's target in place and moves the
edge to the new target's list.

Roots are slots of a vector. A side map from a node to the root slots
that hold it lets a redirect move exactly those slots.

Two lookup tables are built on their first search and maintained from
then on: the index of leaves and the structural index of nodes with
arguments ("Hash-consing", "Structural index"). An import that no search
follows builds neither.

The parameter depends on the operator:

- `Extract`: `hi << 32 | lo`;
- `ZExt`, `SExt`: none (the target width is the node's sort);
- `Num`: the value, inline when it is non-negative and fits in 64 bits,
  otherwise an index into a side table of interned wide values (equal
  values share an index);
- `Atom`, `Opaque`: a key into the client's table of leaves or of foreign
  operators.

A numeral keeps its value as Expr wrote it, without reduction modulo
2^w: Expr distinguishes `-1 : bv8` from `255 : bv8`, and the round trip
must too. The value of a numeral is v mod 2^w.

Operators: the leaves `Atom`, `Num`, `True`, `False`; `Opaque`; the
Boolean `not and or xor => iff ite = distinct`; the bit-vector `bvnot
bvneg bvadd bvsub bvmul bvand bvor bvxor bvudiv bvsdiv bvurem bvsrem
bvsmod bvshl bvlshr bvashr concat extract zero_extend sign_extend` and
the eight comparisons. `and or xor bvadd bvmul bvand bvor bvxor` are
n-ary and marked AC (`opInfo(op).ac`), but the arena does not sort their
arguments: ordering is a rule.

An `Opaque` node is a foreign operator whose children are imported. The
arena does not interpret it; congruence passes through it, so a rewrite
below a `select` reaches the `select`'s users.

### Primitives and their log steps

| primitive | step | effect |
|---|---|---|
| `mk(op, sort, param, args)` | `d` | a new node; no lookup |
| `mkShared(op, sort, param, args)` | `d` on a miss | the live node of that structure, else a new one |
| `replace(a, b, Reason)` | `e` | the fact a = b; every use of a (edges and root slots) moves to b |
| `kill(n)` | `x` | n leaves the arena; requires fanout 0 |
| `hashcons()` | `x` per absorbed node | merges the live nodes of one structure |

`collect(n)` kills n and then every argument whose fanout drops to 0
(the nodes only n used), one `x` each.

`mk` does not normalize. It checks the arity, that the arguments are
live, the sort of a leaf and an extract's bounds. Under
`setParanoid(true)` it also checks that the argument sorts fit the
operator (an argument of unknown sort passes). A smart constructor is a
rule with its own `e`. The liveness check stays on in every mode: a dead
argument would corrupt the use lists.

`replace` takes a `Reason`: a `Rule` (an explicit wrapper of a rule
name, an untrusted label) and the facts it rests on (hints: ids of
earlier `e` or `f` steps). `Reason` has no default constructor, and
`Rule` is not implicitly constructible from a string, so
`replace(a, b)`, `replace(a, b, {})` and `replace(a, b, "name")` do not
compile (static assertions in `unittests/Arena/ArenaTest.cpp`).

`replace` requires a != b, both live, equal sorts where both are known,
hints that name earlier facts (`arena.hint`), and no open speculation.
If one side's sort is unknown (an `Opaque` node), it takes the other's.
It also requires that b does not contain a; the check is always on:

- Every node has a rank: 0 for a leaf, 1 + the largest argument rank at
  `mk`. A patch that gives a user an argument of rank >= its own raises
  the user, and its users in turn; ranks are never lowered. So
  rank(user) > rank(argument) on every edge, and a rank is an upper bound
  of the node's depth.
- b contains a only if rank(b) > rank(a). If rank(b) <= rank(a), the
  check is O(1). Otherwise it walks b's cone, pruning every node of rank
  <= rank(a).
- Under `setParanoid(true)` a full walk of b's cone cross-checks it.

A violation stops the process with `error: [arena.<kind>]`. Without the
guard, `replace(b, b & b)` would make a cycle, and export would not end.

After `replace`, a stays live with fanout 0 and forwards to b: `find(a)`
follows the forwards of replaces and merges to the node a stands for now
(none if the chain ends at a killed node). `mkShared` of a's structure
can still return a. The caller decides when to `collect` it.

### Patch invariant and merges

A patch is the move of one edge, or one root slot, from a to b inside
`replace`. Patches emit no step.

Invariant: for every live node n and argument slot i, the current
target of the slot is equal to its target when n was defined, by the
`e` facts of the log and congruence. Every root slot is likewise equal
to the node it held when it was added.

A patch keeps the invariant because it moves an edge from a to b right
after the fact a = b. A checker that keeps a union-find over the `e`
facts and closes it under congruence (as a DRUP checker derives units)
derives every equality the arena relies on without a step for it. Each
`d` node is immutable in the checker: its arguments are the ones the `d`
step names.

Patching can make a user u structurally equal to a live node v. The
arena leaves both, and `replace` does no cascade; `hashcons()` merges
them when a client wants it.

### Hash-consing

Hash-consing is a separate pass over the arena, not part of `mk`, import
or `replace`. `hashcons()` computes the congruence classes of the live
graph and merges every class into one node:

1. A post-order walk of the live nodes (arguments first; the outer loop
   visits nodes by id, arguments left to right) gives each node a class:
   that of the first node with its operator, sort, parameter and argument
   classes, else a new one. Class ids grow along edges, so one pass is
   the fixpoint.
2. Per class the survivor is a member that no replace forwarded, else any
   member; among those, the smallest id. A replaced node is not revived
   when a new node of its old structure shows up.
3. Every other member is absorbed: its uses move to the survivor, it
   forwards to the survivor (unless a replace forwarded it already), and
   it is killed with one `x` step that names the survivor (`into`).

It returns the number of absorbed nodes. An import of hash-consed Expr
gives one arena node per Expr node, so `hashcons()` right after an import
absorbs nothing. Rules that rely on "equal terms are one node" run after
a pass. A merge makes no cycle: congruent nodes have the same argument
classes, and class ids grow along edges.

A merge emits one `x` for the absorbed node, naming the survivor, and no
`e`: the equality follows by congruence, since u's `d` arguments are
equal to its current ones by the invariant, and those are v's. `x` means
"this node is not used as an argument from now on". It does not retract
facts: a killed node stays a member of its union-find class, so `q` may
name a node that was killed later (the root at import of a replaced
root).

`mkShared` is the find-or-make mode for rules that want reuse. A node
with arguments is searched in the structural index, whose answer is that
of a scan of the users of the argument of least fanout: the match with
the smallest id. Leaves have their own index, built by the first
`mkShared` of a leaf and kept up to date by `mk` from then on; it keeps
every live leaf of a key, and a kill removes it. `mkBool` is shared.
Import uses `mk` only.

### Structure keys

The structure of a node, for `hashcons` and `mkShared`, is (op, sort,
param, wide-numeral flag, argument ids in order). The sort is left out
for `Atom` and `Opaque`: their leaf or operator key fixes it, and the
bridge may resolve it later (`setSort`); a survivor of unknown sort takes
a known one from an absorbed member.

- A killed node is never found again (`mkShared` follows its forward, if
  any, to the node that replaced it).
- `mkShared` inside a speculation finds tentative nodes of that
  speculation and nodes that existed before it; a rejected candidate is
  removed (its row given back), so it is never found again.
- A pre-existing node that a candidate reuses keeps its key and is not
  touched by the reject.

Ids follow creation, including the creation order of candidates inside a
speculation. Where the arena needs a choice among nodes of one term (the
`hashcons` survivor, the `mkShared` hit, the tie of `termLess` between
congruent nodes) it takes the smallest id. Such nodes export to one
Expr, so the choice shows in the log only, never in a term. The order
the rules use between different terms is the term order ("Structural
order keys").

### Structural index

Code: `Arena::findShared`, `indexFind`, `indexInsert`, `indexErase`,
`buildStructIndex`, `lookupByWalk`, `verifyIndex`. Tests:
`sea-arena-test` (`index-fuzz`, the `index-mutant` runs of
`test/Expr/arena.test`), check mode in `sea-arena-dag-test`.

The search of a node with arguments (`mkShared`, `lookupShared`, and so
the dry-run estimators) answers the question of a walk of the users of
the argument of least fanout by hashing the structure. Arguments with
thousands of users (a constant, a shared sum) made the walk the main cost
of the order rule's estimator and of idle equation tries.

It is an open-addressing table with linear probing. A slot holds a node
id and the 32-bit hash of the node's current structure (the structure key
above). Invariant: every live node with arguments has exactly one slot,
under the hash of its current arguments, reachable from the hash's home
slot without an empty slot between; nothing else has one. A lookup hashes
the structure it is asked for, scans the cluster from the home slot to
the first empty slot, and keeps the smallest id among the entries of
that hash whose node has the structure and no forward. That is the
walk's answer: a live node with the structure is a user of the pivot
argument, so both range over the live nodes with the structure. Tentative
nodes are live, so a lookup in a speculation finds them. The key sort
leaves out the sort of `Atom` and `Opaque` nodes, so `setSort` and the
sort adoption of `replace` and `hashcons` change no entry.

The hash is the hash of the shallow part plus one term per argument slot,
`argHash(i, a)`, summed mod 2^32. A column keeps each node's current hash
once the index is built (4 bytes per row), so a patch of slot i from a
to b updates it by `argHash(i, b) - argHash(i, a)` in constant time, and
a kill or a patch finds the node's slot without hashing its arguments
(users of a replaced node are often wide sums).

The index follows `mk` (an entry), every kill and every row given back
(the entry goes), and every patch (before the edges move, each user of
the replaced node leaves the index under its old hash; after the
patches it comes back under its new one). The forward map is not part of
the key: a forwarded node keeps its entry, and the lookup tests the
forward. Deletion shifts the later entries of the cluster back (no
tombstones). The table grows by doubling at a load of three quarters
(untuned) and starts at twice the live nodes with arguments, at least 16
slots. Leaves keep their own index (`m_leaves`).

Checks: `verify()` checks the invariant entry by entry. Check mode
(`Arena::setCheckIndex`, set by `Machine::setCheck`, so by
`--arena-check-gain`) also walks on every lookup of a node with
arguments and stops with `arena.index` on a different answer; a missing
entry at a kill or a patch stops with `arena.index` in every mode. The
fuzz of `sea-arena-test` compares the index with `lookupByWalk` after
every step of random operations; each maintenance site dropped
(`dropIndexSites`) makes it stop with `arena.index`.

### Speculation

`Arena::Speculation` is an RAII scope. One is open at a time.

- Inside it, `mk` makes tentative nodes. A tentative node cannot be a
  root, cannot be used outside the scope and cannot be exported
  (`arena.export-tentative`: speculation never touches `ExprFactory`).
  `replace`, `hashcons` and import are refused, and so are `kill` and
  `collect` of a node that existed before the scope
  (`arena.kill-in-speculation`; `collect` of a candidate collects only
  tentative arguments). A pre-existing node therefore leaves a
  speculation exactly as it entered, which is what makes a reject
  traceless.
- `commit(roots)` keeps the tentative nodes reachable from the roots and
  kills the others; the dropped ones after the last kept one give their
  rows back (below).
- `reject()`, or the destructor without a commit, removes every
  tentative node, users first, and gives the rows back.

A rewrite is a commit followed by `replace(a, candidate, why)`. The log
shows only what a commit keeps: a tentative node gets its `d` step at the
commit that keeps it, in creation order, and a dropped one gets neither
`d` nor `x`. A rejected candidate leaves no step; a committed
speculation's dropped nodes before its last kept one leave a gap in the
node ids; the checker needs fresh ids, not dense ones.

#### Rows given back

Code: `Arena::truncate`, `Speculation` (marks of the rows, edge slots
and wide numerals at its start), `Arena::state`. Tests: `sea-arena-test`
(`trunc-fuzz`, the `trunc-mutant` runs of `test/Expr/arena.test`), check
mode in `sea-arena-dag-test`.

Every node at or above a speculation's mark is the speculation's, so the
rows from the mark up are a suffix of the table and of the edge pool. A
rejected speculation removes its live nodes from the end, users first
(their edges leave the use lists of the nodes that stay, their fanouts
drop, their entries leave both indexes), then truncates the node
columns, the cached columns (term key, cone flag, structure hash, leaf
identity), the edge pool and the wide numerals it interned. After a
reject the table, the edge pool, the use lists (in their order), the
fanouts, the live count, both indexes (as sets of entries) and the wide
numerals are what they were at the speculation's start, and the next
node made gets the mark's id. So the ids a rejected trial used cannot
shift a later choice that reads ids (queue ties, the `hashcons`
survivor, the `mkShared` hit).

What a rejected speculation may still leave, by design (each is a cache
of a function of the terms): term keys and cone flags of nodes that
existed before it, computed while it was open; `find`'s path
compression; a lookup table built inside it; the structural index's
capacity; the leaf identities of client keys first seen in it; the
`made` counter.

A committed speculation keeps its kept nodes and kills the dropped ones;
the dropped ones after the last kept one are a suffix too and give their
rows back (not the wide numerals: a kept node may use one). The dropped
nodes between kept ones stay tombstones (a renumbering would change the
log's ids).

Nobody may hold the id of a node a speculation dropped; the log never
names one. The arena checks at every truncation that no use list of a
node that stays starts in the edges given back, and `verify()` that
nothing names a row or an edge beyond the table. The engine records ids
only outside a speculation, of nodes that are not tentative (the queue
refuses a tentative node, `arena.scheduler`; a fanout wait on a row
given back stops the run, `arena.stale-id`), and check mode checks after
every round that the engine's and the scheduler's per-node state name
rows of the table. The fuzz compares `Arena::state()` before a
speculation with the state after its reject; each restore skipped
(`dropTruncSites`) makes it stop with `arena.truncate`.

### Import and export

`ExprBridge` is the only arena code that sees Expr. Export is the only
code that makes Expr nodes.

Import memoizes per `ENode`, so Expr sharing becomes arena sharing. The
memo is keyed by the `ENode` id (factory-local, never reused) in pages of
4096 entries allocated on first use, so no entry names another Expr and
no hash table is probed; an Expr of another factory is refused
(`arena.import-factory`). It walks with an explicit stack of small
frames. `ExprBridge::reserve(nodes, edges)` takes a size hint ("Table
sizes"). Dispatch is on `Operator::getFamilyId()` and the family's kind
field (`BoolOp`, `CompareOp`, `BindOp`, `BvOp`):

- the operators above map to their arena node. Extract bounds and
  extension widths become parameters, and the `UINT` / `BVSORT` children
  are not imported;
- `BIND(MPZ, BVSORT)` becomes `Num`;
- leaves become `Atom`, keyed by the `ENode` (pointer identity is
  structural identity under hash-consing): arity-0 nodes other than
  true / false, constants `FAPP(FDECL)`, `FDECL`s, nodes of mutable
  operators;
- everything else becomes `Opaque`, keyed by its `Operator` (by
  `Operator::operator==`), with its children imported. So do known
  operators of an unexpected shape (an arity outside the range, an
  extract without `UINT` bounds), counted in `BridgeStats::fallback`.

Sorts: a mapped operator's sort comes from its arguments; an `Atom`'s
from the constant's declared sort; an `Opaque` node's sort is unknown
until something needs it, when the bridge runs the type checker on the
node's origin (`resolveSort`) and records the result (`setSort`). Import
asks only when a parent's sort depends on it, for example a concat of
selects. A known operator whose sort still cannot be inferred is
imported as `Opaque`.

`setSort` is not logged: the sort of an `Opaque` or `Atom` node is a
function of its operator or leaf and its arguments, the `d` step says
`?`, and the checker reads sorts from the term files. It is checked
instead: a node equals every node on its forward chain, so `setSort` sets
the unknown sorts along the chain and stops the process (`arena.sort`)
at a known one that differs. An ill-sorted Expr input stops the process
only under `setParanoid(true)`; otherwise it is imported as it is (the
VC's `--vc-typecheck` is where such input is diagnosed).

Export rebuilds bottom-up from the roots. Its memo (by node id) lives
across calls until an edge is patched (`Arena::epoch`, bumped by
`replace` and `hashcons` merges), so exporting nodes one at a time costs
each cone once. A node with an origin is its origin when its exported
arguments are the origin's arguments; otherwise export builds it with
the factory. An untouched arena therefore exports the identical Expr
without making a node (`roundtrip` test). `exportRoots()` logs `q`.

An import after a mutation meets the memo of earlier imports. A memo hit
answers with `Arena::find` of the node: followed through the forwards of
replaces and merges, which are facts of the log, so linking a new parent
to the replacement is sound. A chain that ends at a killed node is a
miss: the Expr is imported again as a fresh node, equal to the killed one
by congruence (`memo` test).

What leaked from Expr into the design: operator identity (a family id
and a per-family kind, no global enum, foreign operators interned by
virtual `operator==` / `hash()`); numerals as written (the arena stores
the exact mpz, the checker reduces); parameters as children (`UINT`,
`BVSORT`); `=` and `iff` kept apart, as is n-ary `xor`; sorts of foreign
operators only from the type checker (hence `resolveSort`); and
`expr::mpz_class` for wide numerals. The arena itself has no Expr types:
`Opaque` and `Atom` carry client keys, and no rule needs Expr. The one
client service the rules use is the sort of an `Opaque` node
(`Machine::setSortResolver`).

### Log format

JSON lines, written as the arena mutates (`ArenaLog.hh`; a `"t"` tag,
`llvm::json::OStream`).

```
{"t":"arena","version":1}
{"t":"d","id":0,"op":"atom","sort":"bv8","text":"x","args":[]}
{"t":"d","id":3,"op":"bvadd","sort":"bv8","args":[1,2]}
{"t":"d","id":9,"op":"num","sort":"bv8","val":"255","args":[]}
{"t":"d","id":7,"op":"extract","sort":"bv4","hi":7,"lo":4,"args":[6]}
{"t":"d","id":6,"op":"select","opaque":true,"sort":"?","args":[5,3]}
{"t":"e","id":0,"a":3,"b":12,"rule":"bv.comm","hints":[]}
{"t":"x","id":3}
{"t":"x","id":15,"into":11}
{"t":"q","in":[4,8],"out":[13,8]}
```

Node ids and fact ids are separate counters (`e` and `f` steps share
one). The fields:

- `sort` is `bool`, `bv<w>`, `other` or `?` (unknown when defined; the
  `Opaque` node's operator and arguments determine it);
- an atom's `text` is a constant's name, otherwise the printed leaf;
- `zero_extend` / `sign_extend` carry the target sort, not the number of
  added bits;
- `x` without `into` is a kill of an unused node; `x` with `into` is a
  merge: the node's uses move to the live node `into`, and the two are
  equal by congruence. Naming the survivor makes the check of a merge
  independent of the order of the `x` steps;
- `q.in` lists the roots as imported and `q.out` the roots now.

A rule firing's `e` step also carries `rid`, `class`, `bind`, `adv` (and
`assume` / `oblige` premise instances); the header then carries
`"rules":"fnv1a64:<hex>"` ("Log and checker"). Lemma steps (`f`) are in
"The matching machine", drop-def's `w` steps in SolveEqs.md.

Logging off costs one pointer test per primitive. With logging on, JSON
formatting about doubles import plus export; the format is a prototype
and its cost is not optimized.

The input and output queries the log is checked against are written next
to it in the term format (docs/design/ArenaFormat.md), which also lets
the log refer to the input file by hash instead of defining it again.
SMT-LIB dumps of both can be written for solvers
(`--arena-dumps=terms,smt2`); the checker does not read them.

### Table sizes

`arena.rows: total=<rows> live=<nodes> killed=<tombstones> edges=<slots>`
(sea-rewrite-bench `--arena`, `sea-vc --x-arena-compare`) is the arena's
table at the end of a run: every row made and not given back, the live
nodes, the killed ones, and the edge slots of all rows.

A client that imports a query of known size reserves the tables first
(`ExprBridge::reserve`, from `runArena` with the Expr DAG's distinct
nodes and the sum of their arities, `SizeHint`): rows for 1.5 times the
nodes and edge slots for twice the arguments (`kRowHeadroom`,
`kEdgeHeadroom` in `ArenaCompare.hh`). The factors just cover the tables
measured at the end of normal runs on large queries; edge slots grow more
than rows under the DAG-aware policy, which flattens shared sums (a
candidate sum of 30 terms takes 30 slots, kept or not). The reserve buys
the import (no regrowth of the columns); larger factors did not change
the rewrite time and could raise the peak RSS, because glibc may place a
large block in heap memory that is resident. A run that outgrows the
reserve grows the tables geometrically.

### Memory and import cost

Bytes per node: 38 in node columns plus 16 per edge (12 of them the use
list links), 8 for the origin `Expr`, 4 per Expr id in the memo pages a
query touches. The columns are private to `Arena`, so a side table for
`param` or `rank` is a local change. Options left: lazy use lists (built
by a counting sort on first need, behind `users()`, `redirect` and
`linkEdge`; every rewrite needs users from its first step), and an import
without origins (export would rebuild every node through the factory,
several times slower; `resolveSort` needs the origin). Ids are
single-assignment names in the log, `find`, the bridge's memos and the
checker, so there is no compaction: only the rows of a rejected
speculation and the dropped tail of a commit are reused, at most 2^32 - 2
nodes and edges (`arena.ids-exhausted`). A change of the term hash or of
the leaf identities changes every rule output that sorts (not its
soundness).

## Forward checker

Code: `utils/arena-check.py` (Python 3, standard library only; `--agent`
prints its guide). Tests: `test/Expr/arena-check.test` (logs and term
files of `sea-arena-test emit <scenario>`, and hand mutations of them by
`test/Expr/Inputs/arena-mutate.py`), `arena-check-eval.test` (the `eval`
arithmetic against z3), `arena-check-scale.test` (the binding's size on
shared and chained sums, under memory and time limits),
`arena-check-const-array.test`, `arena-check-ite-push.test`,
`arena-terms.test` (the binding) and `arena-check-legacy-sort.test`
(logs that the removed SMT-LIB binding accepted).

The checker replays a log in order and then checks its claim against the
input and output term files of the arena (docs/design/ArenaFormat.md),
which it reads itself. It does not read SMT-LIB. Verdict `ok` means: the
output file is equivalent to the input file, that is, the same
interpretations of the atoms and foreign functions satisfy both. How the
files relate to a solver's SMT-LIB query is outside the claim.

### Trust base

Trusted: `arena-check.py` only. That is the log reader, the union-find
with congruence closure, the derivation of patches, the rule classes,
and the binding: the term reader, the trees of the two files and their
comparison with the log's roots (ArenaFormat.md, "Trust base").

Not trusted: the arena, import and export, the term writer, the
rewriter's rules and heuristics, rule labels, the sorts written in `d`
steps (checked; the files fix the sort of foreign nodes and atoms), the
root lists of `q` (checked against the term files), and every converter
between SMT-LIB and the term format. The term files are the queries the
claim is about.

With the log layer `ptr-erasure` (docs/design/RewriteLog.md,
"Pointers") the definitions of the pointer operators (`PTR_DEFS`) are part
of the trusted checker: they state what a pointer operator means, and must
be the erasure of the solver boundary.

Not in the trust base either: the opt-in oracle of `arena-check.py`
(`--oracle=z3`, docs/design/RewriteLog.md), a solver run on steps no
class decides; a step it accepts makes the verdict `partial`, never
`ok`.

### Checkers

Two checkers read the same log and term files:

- `utils/arena-check.py`, the Python reference checker described in this
  section. It also replays rule programs (`--rules`) and reports their
  obligation status.
- The Lean checker (the sea-arena-lean repository, not a build
  dependency): `sea-arena-elab` turns the log into an elaborated log (no
  union-find needed to check it), and `sea-arena-vcheck` checks that log
  and binds it to the term files. Its code is the subject of a soundness
  theorem (`V.check_sound`), and its rule classes (eval, ac, slice, lin,
  bool, subst, cmp) are proved procedures, so `verdict: checked` holds
  with no hypothesis. A step no class decides goes to a SAT fallback
  (counted, `lean.fallback: sat-calls`; `--no-fallback` rejects it). It
  does not replay rule programs and does not need the rule file.

`utils/arena-certify.py` is the entry point that tools and tests use. It
takes the arguments of `arena-check.py` and runs the Lean checker when
the directory of its binaries is named (`--lean-bin`, else the
environment variable `SEA_ARENA_LEAN`; never PATH: docs/Release.md,
"Certified workflow"), else the Python
checker; `--checker=lean|python|both` picks one (`both`: the run fails
with `verdict: differ` when the verdicts differ; `lean` without a Lean
directory is a usage error, not a fall-back). A release installs the two
scripts as `bin/sea-arena-certify` and `bin/sea-arena-check`. It prints
each checker's verdict and a common `verdict: ok | partial | rejected |
differ` (Lean `checked` is `ok`, `unbound` is `partial`).
`--require-proved` and `--rules` are Python options; the Lean elaborator
refuses a step with no class, so `--allow-unchecked` is in practice
Python-only. Users: `sea-terms --certify` (ArenaFormat.md, "Tools") and
the lit tests (`%arena_certify`: the Python checker, or both when the
feature `arena-lean` is present). The tests of the Python checker itself
call `arena-check.py` directly.

### State and steps

The checker keeps:

- the nodes: each `d` step's operator, sort, parameter and arguments,
  immutable;
- the killed nodes;
- a union-find over node ids, closed under congruence: a signature table
  keyed on (operator, parameter, find(arguments)) and a use list per
  class;
- the current structure: each live node's current arguments and each
  node's live users (the checker derives the arena's patches instead of
  reading them);
- the stated facts (`e` and `f` ids).

| step | check | effect |
|---|---|---|
| `d n` | n not defined before; known operator and arity; arguments defined and not killed; sorts fit the operator (an argument of sort `?` passes; only atoms and foreign operators may have the sort `?`) | node n; congruence may merge its class with an equal node's |
| `e f a b` | a, b defined and not killed; f new; hints are earlier facts; equal sorts where known; the rule class holds | union(a, b); every current use of a becomes a use of b |
| `x n into v` | n and v defined and not killed, n != v; n and v in one class (`x.merge` otherwise) | n's current uses move to v; n is killed |
| `x n` | n defined and not killed; n has no users (`x.used` otherwise) | n is killed |
| `q in out` | the last step; equal lengths; every output root live; in_i and out_i in one class; both root lists bind to the term files | the claim |

The parameter in a signature is the value mod 2^w for a numeral, so `-1`
and `255` of sort bv8 are one class. It is the (name, sort) pair for an
atom and for a foreign operator: the result sort is part of the function
symbol, so `f(x)` of sort bv8 and `f(x)` of sort bv16 are not congruent.
`iff` has the signature of `=`. Structurally equal `d` nodes fall into
one class by congruence, so the checker accepts logs with or without a
hash-consing pass.

`x` retracts nothing: a killed node stays in its class, so `q` may name
a killed input root. After `x n`, a `d`, `e` or `q.out` reference to n
is rejected.

### Patches and merges

The checker derives what the arena does without a step:

- after `e a b`, it moves every current use of a to b. This is sound
  because a = b is now proved, so each current argument stays in the
  class of the argument its `d` step named;
- at `x n into v`, it checks that n and v are live and in one class of
  the union-find (congruence closure over the `d` structure and the facts
  so far), then moves n's current uses to v. If they are not in one
  class, the step fails `x.merge`: the merge is not a consequence of the
  log.

The merge check reads only the union-find, not the current structure,
so the order of the `x` steps of one pass does not matter (a top-down
order is accepted, and tested).

Current arguments are equal to the `d` arguments by the proved facts, so
the current structure of an output root is a concrete term equal to that
root. Root slots are not tracked: `q.out` names the roots at the end,
and each must be live and in the class of its input root.

The arena must move every use of a on `replace(a, b)`: a replace that
moved only some uses would make the derived structure differ from the
arena's, and the output binding would fail (a completeness limit, not a
soundness one). A checker without congruence closure (the Lean checker
of the elaborated log) needs explicit congruence steps; the elaborator
produces them, not the arena. An explicit `e` by `cong` is accepted and
costs one find.

### Binding the log to the queries

What binds the log to the query is the checker's own reading of the two
term files (docs/design/ArenaFormat.md, "The certificate"):

- the input file's roots are, in order and as trees, the `d` structure
  of the roots of `q.in`;
- the output file's roots are, in order and as trees, the current
  structure of the roots of `q.out`;
- each input root is in the class of its output root.

Trees are compared as written: operator, sort, parameters and arguments,
numerals by value mod 2^w; ids and sharing do not matter. There is no
canonical form and no model of a printer, since the arena writes both
files from its own structure. Interning the trees visits each node of a
file once, so the binding is linear in the files and the root cones.

The files also fix the sort of every foreign node and atom of the log
before a rule class reads it (a `?` becomes the files' sort; another
sort, or a `?` the files do not fix, is `d.sort`). A foreign function
symbol is (name, argument sorts, result sort), in congruence and in the
tree comparison.

Constant arrays. Expr's `CONST_ARRAY` has two arguments, the domain sort
(an Expr term, which the import makes an atom of sort `other` named by
its printing) and the value. In the term files it is the `app`
`const-array` of those two arguments, uninterpreted like `select` and
`store`: no step can rely on what a read of it returns, and an array of
one domain never binds to one of another
(`arena-check-const-array.test`).

Naming. An atom's `text` in the log and its name in the files are the
same printing of Expr's name term (ExprToZ names a constant's z3 symbol
the same way). Foreign operators are bound by symbol, as uninterpreted
functions; the only rule that looks at them is congruence, which holds in
every interpretation, so a foreign name that means something else in
SMT-LIB than in Expr cannot make a wrong claim pass. Foreign operators
with parameter children (`rotate_left`'s amount, a `UINT`) bind as
`app`s whose parameter is an atom of sort `other`.

#### The SMT-LIB binding (removed)

The checker first bound the log to SMT-LIB dumps as z3 prints them,
modelling z3's printer with its own SMT-LIB reader. It was removed
because it was complex and because it could not fix the sort of a foreign
node: a dump's `select` of an array of bv16 elements was read as sort
`?`, so a log could call it bv8 and slice it as if `extract 7 0` were the
identity, and claim two non-equivalent queries equivalent
(`arena-check-legacy-sort.test` keeps those logs; against term files they
fail `d.sort`).

### Rule classes

An `e` step's rule label is untrusted. Its class is what the checker
checks: the step's `class` field if it has one, else the label's first
dot-separated component when that is a class name (`eval.fold` is
`eval`, `ac(bvadd).sort` is `ac` with parameter `bvadd`), else
`RULE_TABLE`, a map from labels to classes. A label with no class fails
`e.rule-unknown`, unless the label is given to `--allow-unchecked`; then
the step is trusted, counted in `unchecked:`, and the verdict is
`partial`.

A class is a function `(checker, step, parameter)` in `RULE_CLASSES`
that returns nothing when the fact holds, or what differed plus detail
lines. It reads the checker's state (find, values, the `d` structure,
the current structure) and never changes it; none trusts the rule. Each
reads a constant with its sort (3 of bv8 is not 3 of bv16, true is not 1
of bv1): a class constant of another sort, a compare of values of two
sorts and a numeral as a truth value are refused as `e.sort`; sides of
two sorts are refused by the class (`e.<class>`); an evaluated node
whose arguments have sorts its operator does not take is refused as
`d.sort`. Hints are checked to be earlier facts; the `bool` class
reads the facts a step cites, the others read the closed union-find.

- `cong`: a and b are already in one class (congruence and
  transitivity). No rule uses it.
- `eval`: both sides have one constant value. A node's value is its
  class's constant, or the operator applied to its arguments' values, in
  SMT-LIB semantics with numerals mod 2^w (`bvudiv x 0` is all ones,
  `bvurem x 0` is x, shifts by w or more give 0 or the sign fill,
  `bvsdiv` / `bvsrem` / `bvsmod` as SMT-LIB defines them). An `ite` takes
  the branch its constant condition picks. Checked against z3 at widths
  1-9 by `arena-check-eval.test`.
- `ac(op)`: both sides flattened through op, numerals folded, then op's
  laws: unit, zero, idempotence (and, or, bvand, bvor), pair cancellation
  (xor, bvxor), x with not x (and, or; x is a term, or a node of op that
  the flattening opened on that side: and(p, q, not(and(p, q))) is false,
  since the side implies each node it opens; dually for or; tried when the
  sides differ without it); compared as multisets or sets of classes. The
  Lean class ac has the law for terms only; a step that needs an opened node
  goes to its fallback. The witness (`adv`), when present, must name b's
  terms at those positions of a.
- `lin`: linear forms mod 2^w through bvadd, bvsub, bvneg, bvnot (read as
  -x - 1) and bvmul by a numeral. For an equation, b is true, false (a
  nonzero constant, or refuted by low zero bits: every term of l - r has
  z low zero bits by a structural lower bound, and its constant does
  not), or an equation with the form of l - r up to sign. The linear
  difference also decides the `diff` and `ne` atoms of `f` steps.
- `slice`: segment lists (constant bits and slices of terms by class)
  through concat, extract and the extensions. Boolean sides are
  equations against a constant ("Equations of extensions").
- `bool`: first the push check of `cmp.ite-push` ("cmp.ite-push"); else
  a decision tree over the Boolean atoms met while evaluating both sides.
  An ite of any sort evaluates to a leaf's class or constant; `=` is true
  on one class, false on two distinct constants of one sort, false or
  true by a cited fact (`ne`; `diff`: true on 0 mod 2^w), else an atom
  keyed by the unordered pair of values. An order (`bvult` .. `bvsge`)
  whose two arguments are one class or one numeral is false when strict
  and true otherwise; any other order is an atom. Nodes deeper than D
  from a or b are atoms, D = 1..6. At each depth the class tries twice:
  first the nodes within depth D + 1 of both a and b are atoms too (a
  subterm both sides share, such as a wide condition, is not expanded),
  then they are opened; the first try runs only when some shared node
  would be opened. At most 4096 assignments per try, at most 12 tries.
  Treating a subterm as a free atom loses completeness, never soundness
  (`arena-check-bool-shared.test`).
- `subst`: the elimination of a defined symbol inside a conjunction. a =
  and(a_1..a_n) and b = and(b_1..b_n) of one arity, and the witness
  `adv` is `[k]`, the index of the defining conjunct. a_k and b_k must be
  in one class. a_k gives the hypothesis pair: (p, q) for `= p q` or `iff
  p q`, (l, false) for `not l`, else (a_k, true). Every other pair a_i,
  b_i must be equal under the hypothesis (eqh): one class or one
  constant, the hypothesis pair in either order, or one head (operator,
  parameters) and sort with pairwise eqh arguments of the current
  structure; eqh is memoized per node pair. Soundness: if a_k is false, a
  and b are false; if it is true, the pair is equal and eqh's pairs are
  equal by congruence. So a = b holds without assumption. The one-head
  comparison counts `iff` and `=` as one operator; the Lean class does
  not, and such steps go to its fallback. Batch `subst` (several
  definitions in one step) is in SolveEqs.md. `arena-check-subst.test`
  pins it.
- `cmp`: comparisons with numerals over one base term ("The class cmp").
  `arena-check-cmp.test` pins it, with a differential against truth
  tables at widths 3 to 6.

### Failure report

A rejected log prints one line, then optional detail lines and the
verdict:

```
error: [e.eval] line 16 e 0: rule eval.fold [eval]: a = node 2 (bvadd bv8) evaluates to 1, b = node 112 (num bv8) to 7
verdict: rejected
```

The line names the kind (a stable tag), the log line, the step and its
id, the rule label and class for an `e`, and what differed. Binding
failures name the first node pair of the log and the file that differs.
The kinds are listed by `--agent`.

Exit status: 0 ok or partial (also `-h`, `--agent`); 1 rejected; 2 usage
error (bad arguments, a missing file, a file that is not a term file).
Any other exception, such as a `MemoryError` or a checker bug, prints
`error: [internal] <exception>` and `verdict: rejected`, exit 1: it
never passes as ok.

### Complexity

Union-find with path compression and union by size, plus a signature
table with per-class use lists: a use moves to the larger class, so
O(E log n) for bounded arity; a node of arity k whose argument classes
all merge costs O(k^2 log n), so wide n-ary sums are the expensive case.
Derived patches are the work the arena does; `eval` is memoized; the
binding is linear. The checker's speed is not a goal. The log reader
(`read_json_log`) is the only format-aware code, so a compact log format
replaces one function.

## Measurement drivers

`include/sea/Expr/RewriteBench.hh` runs a fresh `SeaMRewriter`, the
current (non-arena) rewriter, with the options SeaOpSem uses for
`--simplify` without `--seam`, `reps` times, and reports its time,
counters, node counts before and after, `fixpoint-fired` (0: the output
is a normal form) and `deterministic`. The arena comparison
(`ArenaCompare.hh`) runs the arena on the same input.

Front ends:

- `sea-vc --x-rewrite-bench=N` and `--x-arena-compare` (hidden) run on
  the query right before `--vc-canonical-sums`, the last encoding step,
  in the process that built it; the query is not changed. The in-process
  hook is the faithful measurement: BvRules orders AC operands by Expr
  node id, so a query read back from `--smt2` has other ids (and z3's
  binary `concat` chains) and is not a normal form for the current
  rewriter.
- `sea-rewrite-bench` (built, not installed) runs on scaled synthetic
  families built in the process (`--family`, `--scale`; `--agent` lists
  them), or on an SMT-LIB file; `--to-terms` converts an SMT-LIB file to
  the term format.
- `sea-terms` is the arena's own driver (ArenaFormat.md, "Tools").
- `sea-vc --solver=arena` solves sea-vc's queries with the rewrite in
  front of z3 (QfbvDriver.md, "The arena backend"): the query it
  rewrites is the one the solver gets, after the last encoding step.

The slice the comparison runs is more than BvRules: SeaM's `eq`, `ite`,
`neg`, `add` and `sub` rules run first for their operators also without
memory rules (`SeaMRewriteConfig::doRewrite`), and their pointer
decisions (`sameAddr`, `decidePair`) are part of its time even on inputs
without pointers; the arena's pure bit-vector slice does not do that
work.

Verdicts of the comparison (`ArenaCompare.hh`): `identical` (the same
Expr), `ac-order` (equal by hash, `acHash`, modulo the order of AC
arguments, of the sides of `=`, and linear equations up to sign),
`order-cascade` (not so, but both outputs become so after the arena
re-runs on each with fresh keys), `differ`. For `differ` each rewriter
runs on the other's output and the firings are listed. The remaining
`differ` cases are rules not ported: SeaM's compare decisions through
pointer views (same base, different bases, size-0 objects, ARM), its
views of pointers into registered objects (`view.offset-sum`,
`sub.same-base`, `sub.ite-same-base`, `add.pull-ite`) and the bases-first
order of sums (the arena has no base flag).

## The BV slice

The slice is what `SeaMRewriteConfig::doRewrite` runs on plain
bit-vectors under `--simplify` without memory rules: BvRules' extract /
concat / extension, AC, equality, ite and implication rules, and the SeaM
rules that come first for their operators (ite, not, distinct, bvsub,
the flatten / fold / sort of bvadd), plus `cmp.ite-push` with identity,
numeral and lemma decisions. `bvSlice()` is the port set; `bvSliceDag()`
adds the rules of the DAG-aware set ("Rules of the DAG-aware set").

### Rules as programs

A rule is data: a root operator, a checker class, schedule facts, and
either a program or a builtin. A program has four strata, in this order:

- structure (checked): `op`, `arity`, `arg`, `argi`, `args` (a list
  register), `width`, `hi` / `lo`, `num`, `same`, `len`, `sub`, `elem`,
  and `pick` (an argument index: the search tries each and writes the
  chosen one to the advice tape);
- Int guards (checked): `iconst`, `iadd`, `isub`, `imul`, `ishl`,
  `ishr`, `ineg`, `imod`, `isext`, `ieq`, `ine`, `ilt`, `ile`, on
  unbounded integers; the fact, premise and `lindiff` instructions of
  "The matching machine";
- search-only tests, skipped by the checker because soundness never
  rests on a failed match: `nsame`, `notop`, `opin2`, `keylt`;
- the right-hand side: `mk` (an operator over node and list registers,
  find-or-make; `collapse`: an n-ary result of one argument is that
  argument; a binary AC node is built in the order the AC builtins give),
  `mknum`, `mkbool`, `result`; or a lemma's conclusion.

Registers: 16 node, 16 Int, 4 list; n0 is the matched node. `RuleSet::
finish` checks register ranges, the stratum order, that the right-hand
side does not overwrite a register of the match, and derives the wake
entries and the hashcons need. The rule file is the table as JSON
(`RuleSet::json`; format in "The matching machine"); the log header
carries its FNV-1a hash.

Every fixed-shape rule is a program: the numeral folds, the identities
of ite, `=`, `not`, `=>`, `distinct`, `bvsub`, extract of extract, the
full extract, and the three concat rules (one nested concat, one
adjacent numeral pair, one adjacent extract pair per firing, at the
position `pick` chose). A rule that looks at all arguments of an n-ary
node together (sort, dedup, fold, cancel) is a builtin with a class: the
AC builtins (`bv.ac.*`, `add.normalize`, `bool.and`, `bool.or` and their
private variants), extract of concat, the linear equality, `cmp.ite-push`
and the rules of later sections. Each builtin's step is decided by a
class without the builtin's procedure.

Guards that the vocabulary does not express directly:

- SeaM's `ite.same` asks `sameAddr(t, e)`; on plain bit-vectors the
  program asks node identity (`same`).
- No disjunction of guards and no symmetry: `bv.eq.ite-const` is eight
  programs and `bool.ite-and-or` six, one per case of the C++ if-chain.
- `bool.neg-ite` pushes `not` into an ite only if an arm is a literal or
  a negation (`opin2`, a profitability test: search-only).
- `bv.ite-merge` asks `d != c`, and `bv.eq.order` asks "neither side is
  a sum or a numeral" (else the linear builtin owns the equation):
  negative tests, priorities, search-only.
- `bv.eq.order` orients by the term order (`keylt`). Keys are not in the
  log, so the checker skips the test; a swap of `=` is sound either way.
- The linear builtin's orientation (`linearSwap`) and every AC sort are
  procedure, decided by the `lin` and `ac` classes.

Writing a rule as a program costs a register allocation by hand and one
program per case of a disjunction; a surface syntax that compiles to the
instruction arrays would remove both (open), and the arrays would stay
the trusted form. The stratum rule (no structural test after the
right-hand side begins) is what lets the engine split match from build
and makes a candidate replayable from bind and adv.

### Candidates, engine, scheduler

Rules propose; only the engine commits. `Machine::match` runs a program
up to its right-hand side and returns a `Candidate` (rule id, root,
bind, adv, class); nothing is built. A rule whose machine option is off
is skipped (`RuleDef::option`; `lin.sum` reads its option in its
builtin). The engine costs the candidate (built in a speculation by
`Machine::build`, or by a dry run, "Dry-run estimators") and asks the
scheduler to accept. A candidate that changes nothing (an identical
rebuild, a builtin that finds nothing) or that the scheduler rejects is
dropped: no node, no log step. An accepted one is committed (`commit`,
`replace`, `collect`); the engine queues the committed nodes itself,
wakes the users the wake table names, and reports fanout events.

`Scheduler` (`Machine.hh`) has `start`, `next`, `candidates`, `accept`,
`normal`, `added`, `woken`, `fanoutDropped`. `PortScheduler` is the
current rewriter's behaviour as one policy: bottom-up by rank, ties by
id (the import's post-order, then creation order); a node's rules in
table order (the doRewrite if-chain, then the textual order inside each
BvRules function, with `RuleDef::before` placing an appended rule, as
`cmp.ite-push` before `bv.eq.refl`); every candidate accepted; the first
match fires. A test scheduler that rejects everything leaves the input
Expr, the term keys and the log (no `e`, no `x`) as they were.

Wake table: for each rule, the operators of the nodes its program tests
at depth 1 (`wake1`) and of the depth-1 nodes whose own arguments it
tests (`wake2`), derived from `op` and `num` instructions on registers
read through `arg` / `argi` / `elem`; `same`, the negative tests and
`keylt` set `wakeAny` (`keylt` also `wakeStale`: "Structural order
keys"). Builtins declare theirs (the AC rules wake on any
argument change, since sorting depends on the argument's identity). When
`replace(a, b)` patches a user u, u is woken if its operator's rules test
b's operator at depth 1 (or wake on any change), and u's users if they
test u's operator at depth 2. A hashcons merge wakes every user of each
survivor. Stale term keys wake the users whose rules set
`wakeStale`.

Fanout events: `Arena::setFanoutWatch(1, sink)` reports nodes whose
fanout drops to 1 through a kill, not counting the kills that end a
speculation. The port policy ignores them; the DAG-aware policy wakes the
users (a sum that became private is opened by its last user).

Rounds: the scheduler's nodes until it has none, then a hashcons pass;
merges wake their survivors' users and start another round. The fire
limit (`Rewriter::setFireLimit`, `arena.rw-limit`) is the backstop.

Counters of the roots' cones (`coneCounters`): nodes, edges,
adder-equivalents (w * (arity - 1) per bvadd, w per bvsub), sums with
fanout above 1, the largest sum, the cost.

### Rules and schedules

The rule table records what a scheduler may assume: gate (never-raises /
cost-gated / enabler-only), argument precondition (any / kids-normal),
the component of the set's measure the rule decreases (size, nest, neg,
order), required precedences (`after`), and the hashcons need. The DAG-
aware policy reads the gate ("The policy"); the potential, not the
declared measure, is what its termination rests on. The classification
is untuned. A rule that declares no gate is cost-gated.

The entanglements of schedule and rules:

1. Normal kids. The AC builtins, `add.normalize` and `bv.eq.linear` read
   one level of nesting; that is complete only bottom-up. Declared
   `kids-normal`; the rank order provides it.
2. Enablers. `bv.eq.linear` cancels common terms by node identity, so it
   finds them only after flattening; a policy that gates flatten must
   still give the equation its enabler (`bv.eq.linear-deep`, lookahead).
3. Orientation. `bv.eq.order` and the orientation inside `bv.eq.linear`
   terminate because the term order is a strict total order and
   `linearSwap` a function of the equation. The one required precedence
   is `bv.eq.order` after `bv.eq.linear`; the order rule's search-only
   guards repeat it, because the two orientations could otherwise undo
   each other.
4. Priority as position. The table order is the port policy and copies
   the if-chain, including SeaM-before-BvRules for ite. Whether another
   order of the free priorities changes a normal form is not tested (a
   lint that runs two policies with permuted priorities and compares
   normal forms modulo AC is not built).

### The never-raises claim

A never-raises rule has gain >= 0 wherever it applies, also when every
node below its root is shared and stays. The claim is about the rule's
own cost, or `adderCost` if it has none. The root n is always freed, so
it is enough that the new nodes cost at most cost(n):

- No new node with arguments: the result is a numeral, true, false or a
  node below n, and the gain is at least cost(n) > 0. `ite.true`,
  `ite.false`, `ite.same`, `bv.eq.refl`, `bool.neg`, `sub.self`,
  `bv.extract.num`, `bv.extract.full`, `bv.zext.num`, `bv.sext.num`,
  `bv.cmp.num`, `bv.cmp.refl`, `bv.not.num`, `bv.neg.num`,
  `bv.shift.num`, `bv.neg.neg`, `bv.not.not`, `bv.eq.ite-distinct`, and
  the shapes of `ite.bool`, `bv.eq.bool`, `bv.eq.ite-const` and `bool.impl`
  that make no `not`.
- One new node of n's cost: an ite for an ite (`ite.neg-cond`,
  `bool.ite-same-cond`), an extract for an extract (`bv.extract.extract`),
  an extension for an extension (`bv.ext.ext`), a concat for a concat of
  the same width (`bv.concat.num`), and, all of width 1 and cost 1, a `not`
  for an ite, `=` or `=>` (the other shapes of the four rules above) or a
  two-argument connective for an ite (`bool.ite-and-or` without a `not`).
- The private AC variants: every node they open dies with n, and the new
  node has at most the arguments of n and of those nodes.

Three rules look alike but can raise the cost below shared arguments, so
they are cost-gated. `bv.extract.concat` makes an extract per cut part
beside the new concat. `bv.concat.merge` makes one wider extract beside
the other parts. `bool.ite-and-or` makes a `not` and a connective for
ite(c, x, true) and ite(c, false, x).

The claim does not say that a step lowers the potential. At gain 0 a
step of the second kind can add a use of a shared sum or of a negation,
or a leaf, and is then not admitted: `x = false` becomes `not x` only when
something else pays. So these rules are still costed.

The check mode stops with `arena.gate` at a costed never-raises candidate
of negative gain, and `sea-arena-dag-test` (`gates`) costs every such rule
on a redex whose arguments are shared.

The gate also decides whether the search stops at the first match, so gating
the two `bool.ite-and-or` shapes can change which step is taken: at a node
whose rank is too high, a gain-0 step to `or(not c, x)` no longer hides a
later candidate of higher gain. The final cost can be lower or, since the
policy is greedy, higher.

### The rule table of the port set

`bvSlice()`: 67 entries for 40 labels (54 programs, 10 builtins, 3
lemmas); `sea-arena-test rules-json <path>` writes it with every schedule
fact. Gates: cost-gated are `bv.ite-merge`, `bv.eq.linear` (with its
labels `bv.eq.low-zero`, `low-zero2`), `cmp.ite-push`, `bool.neg-ite`,
`bool.and`, `bool.or`, `add.normalize`, `bv.concat.flatten`, `bv.ac.*`,
`bv.extract.concat`, `bv.concat.merge` and the two shapes of
`bool.ite-and-or` that make a `not`; enabler-only are
`bool.ite-neg-cond`, `bv.eq.order`, `cmp.neq` and `sub.const`; every other
rule is never-raises ("The never-raises claim"). The AC
builtins and `bv.eq.linear` are `kids-normal`. Classes: the ite, `=`,
`not`, `=>` and `distinct` programs and `cmp.ite-push` are `bool`; the
extract and concat rules `slice` (the numeral folds `eval`); `sub.*` and
`bv.eq.linear` `lin`; the AC builtins `ac(op)`; the lemmas `lin`.

### Log and checker

An `e` step of a rule firing carries `rule` (the label), `rid` (index in
the rule file), `class`, `bind` (the node registers of the match), `adv`
(the advice tape: pick indices; the AC builtins' witness, the position of
each kept term in the one-level flattened arguments of a) and `hints`
(the facts it cites).

`arena-check.py --rules <file>` checks the hash and replays each step
with a rule id: the program runs in check mode on a's current structure
(the checker derives the same patches as the arena, so `arg` reads the
same arguments); `pick` reads the advice; search-only instructions are
skipped; `mk` does not build, it looks up the signature (operator,
parameters, argument classes) among defined nodes, which is matching the
right-hand side against b by congruence (a binary AC node in either
argument order); `result` must be in b's class; the node registers must
equal `bind` by class. The step's class runs as well: it is the
soundness check of the rule. With `--no-programs` only classes run. A
program step needs `bind`, and its length must be one more than the
largest node register the left-hand side writes. Under `--rules` a step
without `rid` is not replayed and is counted in `programs: ...
unchecked=`. The rule file's `search` flag is not trusted: only `nsame`,
`notop`, `opin2` and `keylt` are skipped; the flag on another instruction
fails `e.program`. An `e` step whose patch would make a cycle (b reaches a
through the current structure, as in `x = x + 0`) fails `e.cycle`.

Mutations (`arena-bv.test`): a step of each class whose b is a fresh
atom is rejected by the class alone (`--no-programs`) and by the
program; a corrupted `bind`, `adv` or `rid` is rejected by the program
check; a tampered rule file fails the hash; a forged `ite(c, t, e) = e`
by `ite.false` is rejected by the program; with `ite.false`'s test of c
dropped from the rule file (hash made to match) the program replays it
and the `bool` class rejects it; `not f(x) = false` for a foreign Boolean
of unknown sort is rejected.

## The matching machine

Code: `Machine.hh` / `lib/Expr/ArenaMachine.cpp` (`Machine::prove`,
`Machine::stateLemmas`, `Machine::linDiff`, the rule file),
`Arena::stateFact` and the `f` step (`Arena.hh`, `ArenaLog.hh`), the
lemma programs and `cmp.ite-push`'s leaf decisions in
`lib/Expr/ArenaBvRules.cpp`, `utils/arena-check.py` (lemma replay,
facts, premises), `utils/arena-obligations.py` and
`lib/Expr/ArenaObligations.def`. Tests: `test/Expr/arena-lemmas.test`,
`test/Expr/arena-obligations.test`, `sea-arena-test` (`facts`).

A side condition that a C++ procedure decides cannot be exported,
checked by a third party or proved. Here a side condition is a program
of the same instruction set as the rules: the rewriter runs it to
search, the checker runs it on the logged step, and a generator turns it
into a proof obligation. Its conclusion is a fact of the log, and the
steps that rely on it cite it.

### Programs and facts

A rule program is one of two kinds:

- a rewrite rule: its root operator, a match, and a right-hand side that
  ends in `result`; the step is `a = b`;
- a lemma: its input registers n0 (and n1) are the nodes of an atom, and
  it ends in a conclusion; the step (`f`) states the atom.

The atoms, over bit-vector nodes of one width w:

| atom | meaning |
|---|---|
| `ne(a, b)` | a != b |
| `diff(a, b, c)` | a - b = c (mod 2^w) |
| `range(a, lo, hi)` | lo <= a <= hi, unsigned |

The instructions of facts (machine version 2):

| instruction | stratum | meaning |
|---|---|---|
| `lindiff a b -> t, c` | builtin judgment | lin(a) - lin(b) = sum c_k x_k + c (mod 2^w), t = min(w, the least trailing-zero count of the c_k), so a - b = c (mod 2^t); fails unless a, b are bit-vectors of one width |
| `fact.ne a b`, `fact.diff a b -> c`, `fact.range a -> lo, hi` | guard | cite a fact over the registers |
| `assume P(n..)`, `oblige P(n..)` | guard | use a named premise of the rule file |
| `concl.ne a b`, `concl.diff a b c`, `concl.range a lo hi` | conclusion | the lemma's atom |

`lindiff`'s `lin` reads through `bvadd`, `bvsub`, `bvneg` and `bvmul`
with at most one non-numeral argument; any other node is a variable x_k
(by node identity in the arena, by class in the checker). It is a fixed
unfolding that the checker replays as the arena computes it
(`lin_diff(..., nots=False)`). The `lin` class reads more operators than
the builtin (`bvnot`, as -x - 1); a difference that cancels two
different nodes of one congruence class only as leaves (such as `bvnot
x` and a node proved equal to it) may not be decided by the class once it
opens the `bvnot`; such a step falls to the SAT fallback in Lean and is
rejected by the Python class. The rules rely only on the contract, a - b
= c (mod 2^t), which the obligations take as the hypothesis.

A `fact` instruction is advice of another kind. In search it asks
`Machine::prove` for the atom: a fact stated earlier (a memo of stated
lemmas, keyed by atom and nodes), a lemma the same firing derived
already, or the first lemma program of that atom (table order, enabled
by its option) whose run succeeds. In check mode it reads the next fact
id of the step's `hints` and checks that fact's atom against the
registers; Ints come from the fact. A builtin can call `prove` too and
cite the result in its hints.

Lemmas a firing derives are pending until its commit. The commit states
them (`f` steps, dependencies first), then logs the firing's own step,
whose hints name them. A rejected candidate leaves no fact. Lemma
programs that cite each other are bounded by a depth of 4.

The lemmas of the slice are SeaM's premise-free, pure bit-vector compare
decisions (`decidePair`'s `cmp.cancel` and `cmp.congruence`):

```
cmp.cancel     (diff)  opin2 n0 n1 {bvadd}      search-only: SeaM asks for a sum
                       lindiff n0 n1 -> i0, i1
                       width n0 -> i2; ieq i0 i2          no variable part
                       concl.diff n0 n1 i1
ne.diff        (ne)    fact.diff n0 n1 -> i0
                       width n0 -> i1; imod i2 := i0 mod 2^i1
                       iconst i3 0; ine i2 i3
                       concl.ne n0 n1
cmp.congruence (ne)    lindiff n0 n1 -> i0, i1
                       imod i2 := i1 mod 2^i0; iconst i3 0; ine i2 i3
                       concl.ne n0 n1               option: congruence
```

`cmp.ite-push` decides a leaf pair equal by `diff(l, r, 0)` and
different by `ne(l, r)`, after identity and numerals, in SeaM's order,
and cites the fact. A leaf decided by `x + 4 = x + 8` logs three steps:

```
{"t":"f","id":2,"atom":"diff","args":[3,7],"ints":["252"],"rule":"cmp.cancel",...}
{"t":"f","id":3,"atom":"ne","args":[3,7],"ints":[],"rule":"ne.diff",...,"hints":[2]}
{"t":"e","id":4,"a":8,"b":29,"rule":"cmp.ite-push",...,"hints":[3]}
```

`cmp.congruence` is off in the plain slice (`plainSimplifyOptions`), so
it is a machine option (`RuleDef::option`): the comparison turns it on
exactly when the current rewriter's options do (`sea-rewrite-bench
--congruence`). The checker replays it either way.

### Facts in the DAG-aware engine

Facts follow the engine's other per-step state. A dry run of
`cmp.ite-push` proves its leaf decisions as the build does, into a copy
of the candidate's record (an atom over a planned node gives the dry run
up); check mode compares the dry run's hints, premises and pending
lemmas with the build's. Joint costings and replays drop the lemmas they
derive; the commit of each step states its own. Facts are stated after
the commit of the speculation, over live committed nodes
(`Arena::stateFact` refuses others), so the memo of stated facts never
names a row given back (checked by `Rewriter::checkIds`).

### Premises

A rule file declares its premises: name, `assume` or `oblige`, the
number of node arguments, a statement in words and one in SMT-LIB over
`$0, $1`. An `assume` is an assumption of the run (A-SEP when memory
rules come); an `oblige` is an instance that a separate check discharges
(A-INB of an access). A step lists the premise instances its program used
(`"assume"`, `"oblige"`: `[[name, node..]]`); the checker requires the
list to be what the replay derived, and `q` to list every instance a step
used. The claim is then "input <=> output under the premises". The BV
slice declares none; a test uses a rule file with a premise added.

### What the checker does with facts

An `f` step's nodes are live bit-vectors of one width and its hints
earlier facts; under `--rules` its lemma program replays; its class
checks it on its own (`lin`; `range` has no class yet). An `e` step's
`fact.*` instructions read its hints in order, all of them. A dropped or
wrong citation leaves the compare an atom and the step fails.
`obligations:` counts the steps by their rule's obligation status;
`--require-proved` makes the verdict partial if one is not discharged.

### Obligations

`utils/arena-obligations.py` reads the rule file and, per program, runs
it symbolically on a pattern whose shape the program fixes:

- each structural instruction refines the pattern (`op` fixes an
  operator, `arg` names an argument, `pick` forks over the indices);
- free choices fork: an ite's sort or an equation's sides (Bool or
  bv(W)), the arity of an n-ary operator (1 to A, below), extract bounds,
  extension and concat widths, the modulus t of `lindiff` (every 0..w), a
  shift amount read from a numeral (every amount up to the bound its
  guard states; a symbolic amount without such a guard is unsupported);
- numerals are symbolic, guards on concrete values prune the path,
  guards on symbolic ones are hypotheses, `same` is an equality, cited
  facts and premises are their statements, `lindiff` is its contract;
  search-only instructions are not hypotheses;
- the obligation of an instance: hypotheses imply lhs = rhs (a rewrite)
  or the atom (a lemma).

Arities. A program sees an argument list only through indices and
lengths, so an arity bound A per program suffices when two conditions
hold, which the generator checks on the code (`arity_bound`):

1. every list index or length is an anchor (0, a `pick`, a `len`) plus a
   constant c with |c| <= C, C the largest constant of the program; no
   index goes through `imul`, a shift, `imod`, or a sum of two indices,
   and none is compared with a value;
2. every list that `mk` splices is a segment of the argument list of an
   associative operator (`and or xor bvadd bvmul bvand bvor bvxor
   concat`) spliced into that same operator.

The anchors cut the list into P + 1 segments for P picks. A guard
compares anchor + c terms; once a segment is longer than 2C + 1, its
length decides no guard that a segment of 2C + 1 does not. By (2), a
segment appears only folded by its own operator, so one fresh argument
stands for a segment of any positive length (length 0 is enumerated
too). Arity A = (P + 1)(2C + 2) + P (at least 4) therefore realizes every
path with every segment length that matters. A program for which (1) or
(2) fails gets the status `smt-sampled`, not `smt-bounded`. A rule that
keeps the first four summands of a sum, wrong only for five or more,
fails at arity 5 (`arena-obligations.test`).

Widths: W in 1-8, 16, 32, 64. Every sub-width and extract bound for W <=
8; above, sampled: widths 1, 2, W/2, W-1, W, extract offsets 0, 1, the
middle and the last, and three concat partitions per arity. At most
20000 instances per rule and width; a rule that reaches the cap is
`smt-sampled`. Int registers are encoded as two's complement bit-vectors
of a width that interval bounds show is never exceeded, so the queries
are pure bit-vector (with `bv2nat` / `int2bv` and integer arithmetic, z3
gave up within the rlimit on several numeral folds). Each instance is
also checked with its hypotheses alone: a rule none of whose instances
has satisfiable hypotheses is `vacuous`, not proved. z3 runs under an
rlimit, never a time limit.

Status: all 98 programs of the DAG-aware set (95 rewrite programs, 3
lemmas) are `smt-bounded`. A guard dropped makes its obligation fail
(`ne.diff` without `ine`, `cmp.cancel` without `ieq`, `ite.false` without
its test of the condition, `bv.concat.merge` without `same`:
`arena-obligations.test`).

The obligation hash of a program is FNV-1a 64 over a canonical text
(sorted-key JSON of the machine version, its root, atom, code and the
premises it names: a change of what an instruction means bumps the
version and invalidates every status). `lib/Expr/ArenaObligations.def`
records name, hash and status, and `RuleSet::finish` applies a row only
when the hash matches, so an edited program reads `unproved` until
`arena-obligations.py <rules.json> --emit-table
lib/Expr/ArenaObligations.def` is run again (the lit test fails until
then). The status is in the rule file, so the log's rule hash covers it.

`smt-bounded` is bounded, not a proof: it covers the widths and shapes
above. A proof for every width is a Lean obligation (not built: a Lean
export would map each instruction to a definition of the machine's step
and state per rule `run P σ = ok -> [[lhs]] = [[rhs]]`; the rule file has
what it needs). The checker does not trust the recorded status: it
recomputes each program's hash and counts a status recorded for another
hash as `stale`. `--require-proved` means bounded-proved: a step not
replayed, or of a rule whose status is not `smt-bounded`, makes the
verdict partial. The rule classes stay the soundness check of every step,
proved rule or not. The obligations run in lit at small widths on a few
rules; the full set at all widths is a gate (docs/agents/gates.md,
"arena obligations").

### Trust base of the programs

Trusted:

- the machine semantics, written twice: the checker's check-mode
  interpreter and the obligation generator's symbolic reading. Both are
  Python and read the same instruction names; a difference between them
  is the residual shared risk. One definition of the semantics (Lean)
  with a differential test of both is the fix;
- the rule file: each program's code, and each premise's statement;
- the builtins' contracts: `lindiff` (a - b = c mod 2^t), and the
  classes, which decide the builtin steps;
- z3 for `smt-bounded`.

Not trusted: the rewriter, the search, `Machine::prove`, the C++
`linDiff`, the memo, the heuristics, the status table (rerun the
generator), and the order in which lemmas are tried.

What stays procedural: builtins whose step a class decides, with a
witness where one helps (AC flatten / fold / sort with `adv` positions,
`add.normalize`, the linear equality, extract of concat, the group
rules). `cmp.ite-push` stays a builtin: the ite tree it builds is a
procedure that the `bool` class decides; its leaf decisions are cited
facts. Lemmas of a memory port (`cmp.diff-base` with `assume A-SEP`, ARM
as `range` lemmas) would use the same instructions.

### Rule file format

The rule file (`RuleSet::json`, `sea-arena-test rules-json <path>
[dag]`):

```
{"machine":2,
 "premises":[{"name","kind":"assume"|"oblige","nodes","statement","smt"}],
 "rules":[{"id","name","root","class",["option"],
           "kind":"program"|"lemma"|"builtin",["atom"],
           schedule facts (rewrite rules),
           "obligation":{"status","hash"},
           "code":[{"i","x":[regs],["op"],["imm"],["refs"],["params"],
                    ["premise"],["search"]}]}]}
```

## cmp.ite-push

Code: `itePushBuiltin` in `lib/Expr/ArenaBvRules.cpp`; the port order
field `RuleDef::before`. Tests: `test/Expr/arena-bv.test` (the `bool`
family, the `decide` mutation), `test/Expr/arena-check-ite-push.test`,
`sea-arena-test` (`rules`).

SeaM's `eq` (`SeaMRules.hh`, ITE-EQ) pushes `l = r` into the ites of its
sides when one leaf pair resolves. The arena's rule is its pure
bit-vector part:

- The leaf pairs are SeaM's `eqPairs`: an ite on both sides with one
  condition node pairs the arms, else the ite side is split; at most 4
  pairs (`maxEqLeaves`).
- A pair is decided by node identity (equal), two numerals (their values
  mod 2^w), true / false, or a lemma fact (`cmp.cancel`, `ne.diff`,
  `cmp.congruence`: "The matching machine"). SeaM's decisions through
  pointer views and its leaf reductions (`cmp.same-base`, `cmp.cancel`'s
  reduction of an undecided leaf to `y = z`) are not ported.
- The rule fires if a pair is decided. The result is the ite tree of the
  leaf compares, decided leaves true / false; if every pair is decided
  alike, that constant.

It is a builtin, class `bool`. The class first checks the step against
the rule's construction, top-down on the current structure: b is an ite
on a condition c (by class) of an ite of l or r, and its arms are the
pushes of the arms that c selects, by `(ite(c, x, y) = r) = ite(c, x =
r, y = r)`, `(ite(c, x, y) = ite(c, u, v)) = ite(c, x = u, y = v)` and
`(l = r) = ite(c, l = r, l = r)`; at a leaf, b is in the class of the
node `l = r` (or `r = l`), or it is the constant the compare is decided
to (true on one class, false on two distinct constants, a cited fact);
when b is a constant and the compare is open, an ite of l or r is split
and both arms must decide to it. Each identity holds in every
interpretation, and the check is linear in the trees (memoized on (l, r,
b)). Only when it fails does the class evaluate both sides with its
decision tree. The push check never opens a condition: it compares it by
class, so a wide path condition that both sides share costs nothing. A
rejected step names the first leaf at which the push failed (`detail:
ite-push: ...`). A decision by a linear difference inside the push
without a cited fact would need a class that combines `lin` and `bool`;
not done.

Port order: SeaM's `eq` runs before BvRules' `eq`, so the rule is tried
first at `=` (`before = "bv.eq.refl"`). Schedule facts: cost-gated (a
shared ite stays, so the compare tree can cost more than the `=` and the
ites it frees), needs hashcons (identity tests), wakes on any change.

## DAG-aware scheduler

Code: `include/sea/Expr/Arena/DagScheduler.hh` and
`lib/Expr/ArenaDag.cpp` (the policies), the costed engine in
`Machine.hh` / `ArenaMachine.cpp` (`CandidateView`, `Potential`,
`Rewriter::shadow`, groups), the rules in `ArenaBvRules.cpp`
(`bvSliceDag`), the families in `include/sea/Expr/DagFamilies.hh`. Front
ends: `sea-terms --rewrite=dag`, `sea-rewrite-bench --arena
--arena-policy=port|dag|reject [--arena-check-gain]` and `sea-vc
--x-arena-compare --x-arena-policy=...` (hidden). Tests:
`sea-arena-dag-test`, `test/Expr/arena-dag.test`,
`test/VC/arena-dag-compare.test`.

The port policy fires every candidate, as the current rewriter does. On
a DAG that flattens every shared sum into each of its users (quadratic
edges on a chain of partial sums) and opens shared terms that stay
alive. The DAG-aware policy costs each candidate with sharing and takes
a step only when the cost does not rise and a potential drops. Rules
propose, the engine builds and costs, the policy chooses.

### Gain by shadow build

A candidate is built in a speculation. Its gain is

    gain = cost(MFFC(a) less the nodes the new cone or the replacement
           still uses) - cost(the tentative nodes reachable from the
           replacement)

computed by a trial dereference over fanout: the tentative nodes already
hold their edges, so the fanout a commit would leave is the current
fanout less the uses of the tentative nodes the commit drops; a node is
freed when that reaches 0 and it is not the replacement. `mkShared` finds
live nodes, so a reused node costs nothing. The speculation is then
rejected; the chosen candidate is built again (deterministic) and
committed, and the engine checks that the second build has the same
gain. Most candidates are costed without a build ("Dry-run
estimators"); the shadow build is the fallback and the check. A group
(several roots) is costed the same way with every root dereferenced at
once.

The cost is pluggable (`Rewriter::setCost`, additive per node; a rule
may carry its own, "Per-rule costs"). `adderCost`, untuned: w * (arity -
1) for an n-ary AC operator (bvadd, bvmul, bvand, bvor, bvxor, and, or,
xor), w for every other operator, 0 for a leaf; w is the width of a
bit-vector node and 1 otherwise. Under it a concat costs w whatever its
arity, so flattening a shared concat is free.

Check mode (`Rewriter::setCheckGain`, `--arena-check-gain`) recounts the
cost of the roots' cones before and after every commit and stops with
`arena.gain` if the change is not the gain; it also recounts the
potential below. `sea-arena-dag-test` runs it on the synthetic families
under the DAG-aware and the port policy, and plants an off-by-one in the
dereference and a cost that is not additive (one that reads fanout);
both are caught at the first firing.

### Per-rule costs

A rule may carry its own cost (`RuleDef::cost`, a `NodeCost`; null: the
run's). Its steps are judged by that cost and every other rule's by the
run's: `cmp.slice` and `cmp.range` carry `cmpCost` ("Comparisons with
numerals"), and the other rules keep `adderCost`. Like `RuleDef::option`
the cost is search side only: it is not in the rule file, and the
certificate does not change.

Where it is honoured (`Rewriter::costOf`): the shadow build and the
dry-run estimate of a candidate (with the cost's shape form,
`shapeCostOf`; a cost without one is shadow-built), the bound of
`rejectsByGain`, the rebuild of the chosen candidate, and the check mode,
which recounts the gain and the potential around the step under the
rule's cost. `RewriteStats::gainTotal` sums each step's gain in its own
rule's cost.

Joint views have one cost, the run's. So `RuleSet::finish` rejects
(`arena.rule`) a table in which two rules of one root operator differ in
cost (the policy compares the gains of a node's candidates), or a rule
with a cost of its own enables follow-ups, is enabled by one, or is a
group rule. `mffc.users` takes no candidate of such a rule into a group.
The root elimination's estimates count `adderCost` throughout; the trial
applies the size rules ungated and takes no step of a rule with a cost of
its own (`RootElim::normalize`).

Termination with two costs: each step lowers the potential under its own
rule's cost, so no single Phi covers a run. The argument adds a component
in front of Phi: N, the multiset of the comparator widths of the order
comparisons (bvult ... bvsge) in the roots' cones, under the multiset
order (well-founded: Dershowitz and Manna). Two premises:

1. No step judged by the run's cost makes an order comparison: only
   `cmp.slice` and `cmp.range` build one. Such a step lowers Phi under
   the run's cost and leaves N or lowers it.
2. Every order comparison a `cmp` step makes is narrower than its root's
   comparator, and the root dies. So the step replaces one element w of
   N by elements below w: N drops, whatever the step does to Phi under
   the run's cost.

A hashcons round leaves N or lowers it and lowers Phi. Hence (N, Phi
under the run's cost) drops lexicographically at every step and merging
round. The check mode checks both premises at every commit
(`arena.potential`). A new rule with a cost of its own needs its own
premise of this kind.

### Termination

Every step the DAG-aware engine commits lowers a potential Phi of the
roots' cones, compared lexicographically (`Potential` in `Machine.hh`;
the cost component is that of the step's rule):

1. elim: nodes of distinct, bvsub and =>. No rule makes one without
   freeing one, so `cmp.neq`, `sub.const` and `bool.impl` lower it,
   whatever they cost.
2. cost: the cost summed over the cones.
3. ops: nodes with arguments.
4. sharedRefs: uses of shared sums, the fanout summed over the bvadd
   nodes of fanout > 1.
5. ranks: the ranks summed. A replacement of lower rank than its root is
   a step toward a smaller term, also when the root's arguments are
   shared (`bv.extract.concat` below a shared concat, `bv.concat.merge`
   of shared extracts).
6. nest: arguments of an AC node (or concat) with the node's operator.
7. negRefs: uses of negations, the fanout summed over the not nodes.
8. leaves: nodes without arguments. Counted after the use components, so
   a step that makes a numeral and drops a use of a shared sum is
   admitted (`bv.eq.linear` on `eq(c, m + k)` with `m + k` shared makes
   `eq(m, c - k)`).
9. order: a vector by rank, each entry the AC arguments out of the term
   order (a numeral last: `orderLess`) and the equations whose sides are
   out of the orientation of `bv.eq.linear` (`linearSwap`) /
   `bv.eq.order` at that rank; compared from rank 0 up.

The shadow build computes the change of components 1-8 exactly, as
global counts: the freed and the kept nodes, the fanout of every node
whose uses change (a root's uses move to its replacement), and the nest
of the root's users when the replacement has another operator. Ranks are
known only when no replacement ranks above its root: then `replace`
raises no rank. Otherwise components 5-9 do not decide, and the step must
lower 1-4. The order component is computed only for a single-root step
whose ranks are known. The freed and kept nodes rank at most the root,
and the users whose order may change rank above it, so the lowest changed
rank among the freed and kept nodes decides. A node's term key changes
only if its cone holds the root, and such a node ranks above the root,
so every other node up to the root's rank keeps its place, and the kept
nodes are counted by their own terms. A group must lower 1-8.

Admitted means: Phi drops, and a cost-gated rule's gain is >= 0. The
engine stops with `arena.scheduler` if a policy picks a step that does
not lower Phi, so the argument does not rest on the policy. A hashcons
round that merges lowers ops, or (merging leaves only) lowers leaves and
changes none of 1-7. This assumes the cost of a node depends only on the
node (operator, sort, arity, and for cmpCost its first argument's sort,
which a patch keeps), not on its uses, and is nonnegative.

Why this terminates: components 1-8 are natural numbers and each
admitted step or merging round lowers Phi. While 1-8 stay equal, only
order steps fire. They change no rank and make no node above the root's
rank, so the order vector keeps a fixed length R + 1, and the
lexicographic order on the naturals to the power R + 1 is well-founded. A
run of the engine has finitely many firings, merging rounds and group
phases that fire. Every other loop iteration consumes a queued node, and
nodes are queued only at the start, by a firing, by a merge or by a wake
(finitely many per firing or round). Assumption: the arena's ranks bound
every argument's rank from above (the rank invariant of `replace`). The
check mode recounts Phi around every firing and merging round, and stops
with `arena.potential` if 1-8 changed otherwise than predicted or Phi did
not drop; `sea-arena-dag-test` runs it on the families and plants a
policy that takes any candidate and one that takes any `mffc.users`
group (the engine stops both). The check recounts the whole query after
every firing, so it is slow on large queries.

`arena.rw-limit` stays for the port and reject policies (their
termination rests on the per-rule measure claims, unchecked) and as a
backstop against a defect of the shadow build when the check mode is
off. `sea-arena-dag-test` sets a fire limit, so a regression fails
instead of hanging.

The limit of per-candidate gain: `bv.eq.linear` on `eq(m1 + k1, m2 +
k2)` with both sums shared makes the new sum `m2 + (k2 - k1)`: gain -w.
When every user of the two sums is such an equation, all of them
together free both sums, which the port finds by firing every step. No
single step lowers the cost. MFFC groups and lookahead close part of
this; the rest needs whole-query costing.

### The policy

`DagScheduler` keeps the port's node order by rank (ties: "Term-order
ties in the queue") and its rule priorities. At a node, the first
candidate that changes something fires as in the port unless its rule is
cost-gated. Otherwise every candidate at the node is costed (at most
`candidatesPerNode`), and the policy takes the admissible one of highest
gain, ties by rule priority. A never-raises rule taken at a negative gain
would break its claim; it is counted (`rule-negative`), and the check mode
stops (`arena.gate`). A costed candidate that does not lower the potential
is counted per rule (`rule-no-drop`).

Groups are proposed after the nodes of a round, costed one speculation
each (at most `groupCandidates`), and taken by gain, then (rank, term
key, rule priority) of the first root. The engine skips a group whose
roots an earlier group touched (or whose roots' arguments changed since
the proposal), re-costs each at its commit, and normalizes what a group
made before proposing again, the Boolean layer excepted ("Group phases to a
fixpoint"). Fanout events wake the users of a node whose
fanout dropped to 1. Group proposals order the sums by term key, then
the term order.

The policy sees the rule (for its gate), the gain, whether the potential
dropped, and the rank and term key of a group's first root. It does not
need fanout, MFFC, node ids, `bind` or `adv`: the rules read fanout (the
private guards) and the engine computes MFFCs.

Budgets (`Budgets` in `Machine.hh`, counters, untuned):
`candidatesPerNode` 16, `groupCandidates` 4096, `groupArity` 16,
`eqLeaves` 64, `linLeaves` 64, `iteNodes` 4096, `groupUsers` 64,
`groupNodes` 4096, `lookaheadSteps` 16, `lookaheadUsers` 64,
`lookaheadWalk` 4096. A budget that drops a try, a candidate or a group
counts `overBudget`.

### Rules of the DAG-aware set

`bvSliceDag()` is `bvSlice()` with these rules appended (139 entries for
61 labels: 95 programs, 41 builtins, 3 lemmas):

| label | root | kind | class | gate | default in `sea-terms --rewrite=dag` |
|---|---|---|---|---|---|
| `add.private`, `bv.ac.private`, `bool.private` | bvadd; bvmul, bvand, bvor, bvxor; and, or | builtin | ac(op) | never-raises | on |
| `bv.eq.linear-deep` (+ low-zero, low-zero2) | = | builtin | lin | cost-gated | on |
| `add.extract` | bvadd (group) | builtin | ac(bvadd) | cost-gated | on |
| `mffc.users` | the users of a shared bvadd (group) | engine | the members' | cost-gated | on |
| `lin.sum` (option `lin.sum`) | bvadd, bvsub | builtin | lin | cost-gated | off, `--rewrite-lin-sums` |
| `ite.chain` (option `ite.chain`) | ite | program x4 | bool | cost-gated | on, `--rewrite-ite-chains` |
| `cmp.slice`, `cmp.range` (option `cmp`) | the eight orders | builtin | cmp | cost-gated, own cost cmpCost | on, `--rewrite-cmp` |
| `bv.extract.ext` (option `extract.ext`) | extract | builtin | slice | cost-gated | on, `--rewrite-extract-ext` |
| `bv.eq.ext` (option `eq.ext`) | = | builtin | slice | cost-gated | on, `--rewrite-eq-ext` |
| `bv.cmp.num` | the eight orders | program x16 | eval | never-raises | on |
| `bv.not.num`, `bv.neg.num`, `bv.shift.num` | bvnot, bvneg, shifts | program x1, x1, x6 | eval | never-raises | on |
| `bv.neg.neg`, `bv.not.not` | bvneg, bvnot | program | lin | never-raises | on |
| `bv.cmp.refl` | the eight orders | program x8 | bool | never-raises | on |
| `bv.ext.ext` | zero_extend, sign_extend | program x3 | slice | never-raises | on |
| `bv.eq.ite-distinct` | = | builtin | bool | never-raises | on |

The machine options are on in `sea-terms --rewrite=dag` as listed;
sea-rewrite-bench and `sea-vc --x-arena-compare` mirror SeaM's own
options (`machineOptions`) and leave them off, so the comparison is of
the same rules, except for the rules without an option (`bv.cmp.refl`,
`bv.ext.ext`, `bv.eq.ite-distinct`), which run there too. `runArena`
takes the machine options from its caller and has no default of its own.

- The `private` variants are the AC builtins opening only arguments of
  fanout 1: they die with their user, so the step never raises the cost
  (CanonicalSums' `SharedLeaf` made per node; fanout events keep it
  current). When an argument of the node's operator stays closed, no
  witness is written: the class checks the step on its own. At a node
  without a shared argument of its operator a private variant is idle, not
  costed: it would open what the full rule, earlier in the table, opens, so
  the two candidates would be equal. Equal candidates have one gain, and
  the policy's tie goes to the earlier rule; the full rule's gain is not
  negative there under `adderCost` (every opened node dies), so its gate
  admits it whenever the private one would be. The output is therefore the
  same. With a shared argument both are costed, also when the full rule is
  admitted: the private variant leaves the shared node closed and can have
  the higher gain.
- `bv.eq.linear-deep` reads through nested sums ("virtual flattening").
  After the one-level cancellation by identity, a sum term of either side
  is opened, recursively, only if its leaves meet the other side's. The
  equation is then built directly (the tail of `bv.eq.linear`), as one
  `lin` step; nothing is materialized. Budget: `eqLeaves` (64) leaves per
  side; over it, the rule does nothing.
- `add.extract`: a pair of terms (x, y) that occurs in two or more sums
  of arity >= 3 (or in one, when a live x + y exists) becomes t = x + y,
  and each sum is rebuilt over t. The gain is (k - 1) * w for k sums,
  negative for any single sum, so no per-root choice finds it. Iterated,
  pairs grow into larger common parts. Sums of at most `groupArity` (16)
  arguments propose pairs. The commit is one speculation, `commit` with
  all the new roots, then one `replace` and `collect` per root, each
  logged as an `e` step of class ac(bvadd).
- `mffc.users`: "MFFC groups".
- The others: their own sections below.

`add.normalize`, `bool.and`, `bool.or`, `bv.ac.*`, `bv.concat.flatten`,
`bv.eq.linear`, `bv.ite-merge` and `bool.neg-ite` are gated by the
policy as declared (cost-gated).

### MFFC groups

`mffc.users` (`Rewriter::proposeUsers` in `ArenaMachine.cpp`) is a
group rule over all users of one shared sum. A step on one user leaves
the sum alive, so a single candidate is credited only with what that
user frees; a rewrite that makes a new sum has a negative gain alone even
when all users rewritten together free the sum.

In each group phase, for every bvadd s of fanout > 1 in the roots' cones
(in the term order), every distinct user u of s gets the candidate, among
the candidates of the existing rules at u, of highest gain alone (ties by
rule priority) whose commit leaves s fewer uses. The shadow build
reports the fanout the step leaves to each shared-sum argument of u. The
users that have such a candidate form the group: one speculation builds
every member's replacement, the shadow build costs all roots at once (s
is freed only if all its uses go), and a commit replaces each root and
logs each root's step as the step of its own rule (rule id, class, bind,
witness). The checker therefore checks the members as ordinary steps;
the group rule's entry in the rule file is never cited by a step.

A user without such a candidate stays out, and the group of the others is
still costed, although s then stays. It can pay without s: the members'
replacements can share a new node, or free together another node they
share. Example: s = m + n + 6 with an opaque user and three equations s =
p_i + q_i + 5. `bv.eq.linear` makes each m + n + 1 = p_i + q_i, which
alone frees 2w and makes 3w; the three share the new m + n + 1, so
together they free 6w and make 5w. So the search does not stop at the
first user without a step (`sea-arena-dag-test`, `users partial`).

Constraints: at least two roots; a root in the cone of another root
stays out, and a group is not built if a replacement is another root or
a new node of the build has another root as an argument (the replace of
one root would patch the other's logged replacement). Existing nodes
over a root are allowed in a replacement: the commit patches them in
place. At the commit each member is matched again before its build, then
the group is costed again and must still be admitted: gain >= 0 and Phi
lowered in components 1-8. The check mode recounts the cost and Phi
around every group commit.

Budgets: `groupUsers` (64), a shared sum with more users proposes no
group; `groupNodes` (4096), a group whose build makes more nodes is
dropped; the members' candidates fall under `candidatesPerNode`.
Variants that grew groups transitively over the users of other shared
sums, or that grouped the users of any shared node with arguments, did
not pay and were not kept.

### Synthetic families

`DagFamilies.hh` (scale N; the sums' users are opaque to the rules), run
by `sea-rewrite-bench --family` and `sea-arena-dag-test`: F1 `fan` and
F2 `prefix` (a shared sum or a chain of partial sums with many users:
the DAG-aware policy keeps the input's adders, linear in N, where the
port's grow quadratically), F3 `overlap` (`add.extract`), F4 `enabler`
and `enabler-partial` (cancellation through a shared sum,
`bv.eq.linear-deep`), F5 `neutral` (no shared sum: port and DAG-aware
agree), F6 `users` (`mffc.users`), F7 `chain` (lookahead). One checker,
unchanged, accepts the port, DAG-aware and all-reject logs; all-reject
leaves no `e` step and the exported query equals the input
(`arena-dag.test`). Exploration is quadratic on `fan`: the rejected
`add.normalize` candidate is costed at full arity at each user; a budget
on the size of a speculative build would bound it (open).

## Structural order keys

Code: `Arena::termKey`, `termCompare`, `termLess` (`Arena.hh`,
`lib/Expr/Arena.cpp`), the leaf identities of the bridge
(`ExprBridge::leafIdentity`), `rw::orderLess` and `rw::linearSwap`
(`Machine.hh`). Tests: `sea-arena-test` (`termorder`, `notrace`, the
re-import check of `rules`, the fuzz), `sea-arena-dag-test` (the
re-import check of `families`).

Rules read an order of nodes that is a function of the terms, so a
normal form does not depend on history: a query exported and read into
a fresh arena is a fixpoint of the same rules. (Creation keys, the
earlier design, made outputs re-sort on re-import.)

### The order

- The term key of a node is a 64-bit hash of its term: operator, sort
  (not of `Atom` / `Opaque`), parameter (a numeral's value as written),
  the identity of a leaf or foreign operator, arity, and the term keys of
  the arguments. Leaf identities come from the client
  (`LogNames::leafIdentity`): the bridge gives a constant's name and sort,
  another leaf its printed form, a foreign operator its name. Without a
  client the identity is the client key. Two leaves whose identities are
  one text have one term key and are told apart by their client keys
  (`leafRank`); the bridge's constants never meet this.
- `termCompare` compares the node's own operator, sort, parameter, leaf
  identity (by text) and arity first, then the arguments
  lexicographically for `kLexDepth` levels (0), then the term keys, and on
  equal keys the structure all the way down. It is a total order on
  terms; 0 means one term.
- `termLess` breaks the tie between two nodes of one term (congruent, not
  merged yet) by id. They export to one Expr; dedup by node identity in
  the AC builtins needs a strict order.
- The order the rules use (`orderLess`): the term order, a numeral last.

Cost: one hash per node, computed when a rule first reads the order. A
patch marks the patched user and every user above it stale (the walk
stops at a stale node: the invariant is that a cached key's arguments are
cached), and the next read recomputes the stale part of the cone.
`tryRules` reads the key of the node it visits, so its cone is cached and
a later patch below it reports the change. Leaf identity texts are
ranked once, so comparing two leaves is an integer comparison. The AC
builtins sort by merging the sorted runs of their argument list: a node
woken because one argument changed costs about one comparison per
argument. Tried and not kept: a pure hash order (re-sorts cascade after
every rewrite below) and lexicographic levels 1-3 (slower comparisons).

Stale events. A term key can change while a node keeps its arguments (a
rewrite deep below), so the order of its users' arguments can change
without a patch of theirs. `Arena::setStaleWatch` reports each node whose
cached key goes stale, and the engine wakes its users whose rules read
the order, a fact, or more than two levels (`wakeStale`: `keylt`, the
fact instructions, a `wakeAny` program of depth above 2 or with
`lindiff`, and every `wakeAny` builtin). The operators whose rules read at
most two levels and no order (`not`, `ite`, `=>` and `concat`) are left
out: a patch wakes two levels of users itself. This covers what the
rules read, not all that a costing reads: the order component and the
ranks of a rejected candidate's view can change by a rewrite deeper
below, and no wake follows from that at these operators ("Revisiting
rejected candidates", what is not covered). A node whose key was stale
already is not reported again. Test: `sea-arena-dag-test` (`stale
order`).

What still uses ids: nothing that a term depends on. Ids decide among
nodes of one term (the `hashcons` survivor, the `mkShared` hit, the
`termLess` tie), the port queue breaks rank ties by id (reading keys at
push would compute them above the frontier, and every rewrite below
would then walk the whole cone above), and the DAG-aware queue does too
by default ("Term-order ties in the queue").

### Orientation of a linear equation

`linearSwap`: P + cp = N + cn with terms on both sides, d = cp - cn (mod
2^w); the normal form puts d on the left side. The first of these
decides which side is left:

1. d = 0: the side whose terms come first in the term order.
2. one side has a constant: that side; the constant stays with its terms
   (x + 255 = y stays as written: the input's sum is kept, no new sum).
3. both sides have one: the side with fewer terms takes d, so the larger
   sum stays constant-free (a family S + k_i = T + k'_i shares S).
4. equal counts: the smaller of d and -d (mod 2^w) stays left; on d = -d
   (2^(w-1)), rule 1.

A constant moves to the other side only under rule 3 or 4. The rule is a
function of the equation, so the output is a fixpoint of it, but two
equations that differ only by moving a constant (x + 1 = y, x = y + 255)
keep two normal forms: the input's shape is kept over one canonical
form. Rule 4 alone moved constants off their side in about half the
equations, and each move makes a new sum: large sums with one constant
per equation stopped being shared. Rules 2 and 3 are untuned: rule 2
keeps a private input sum with its constant where moving it would share
the other side; rule 3 makes a new sum where the larger side's sum with
its constant already exists. Cost-aware orientation (the side whose sum
exists stays) would depend on the arena's contents, not the term. The
potential's order component counts an equation against the same rule.

### Certificates

AC sort steps carry their witness (the position of each kept term) and
the `ac` class checks it against the multiset; neither depends on the
order. Orientations are not replayed (`keylt` is search-only), and the
`lin` class accepts an equation up to sign. The checker's `mk` finds a
binary AC node in either argument order (`lookup` in
`utils/arena-check.py`); op(x, y) = op(y, x) holds for each of them, and
the step's class still checks the step.

## Dry-run estimators

Code: `Machine::dryBuild`, `PlanNode`, `DryReads`, `estimateProgram`,
`estimateBuiltin` (`Machine.hh`, `ArenaMachine.cpp`),
`Rewriter::dryShadow`, `costCandidate`, `computeProbes`,
`Arena::lookupShared`, `lookupNum`, `coneClean` / `cleanCone`,
`termKeyOfParts`. Tests: `sea-arena-dag-test` (`estimates`),
`sea-arena-test` (`lookup-cone`).

A candidate is costed without a build, and only the winner is built.

### Estimators

Each rule-table entry has an `estimate` (`RuleDef::estimate`), the
rule's builder run in dry mode:

- A program: the interpreter in count mode (`estimateProgram`). The
  match is replayed from the advice; `mk`, `mknum` and `mkbool` look the
  node up (`Arena::lookupShared`, the search of `mkShared` without the
  make) and, if it does not exist, plan it: a `PlanNode` (operator, sort,
  parameter, arguments that are arena or planned nodes, rank as `mk`
  gives it), with a planned-node id above the arena's. A node planned
  twice in one run is one planned node, as `mkShared` finds the tentative
  node it made.
- A builtin: its own code in dry mode (`estimateBuiltin`). A builtin
  that reads a node it made only through the Machine (`opOf`, `argsOf`,
  `numVal`, `sortOf`, `mkBool`; `zeroLow` of a planned sum, `numVal` of a
  planned numeral) is its own estimator: the rule-specific analysis runs
  once, and its result is planned instead of made. A builtin that does
  not keep to this leaves `estimate` null.
- The group rules (`add.extract`, the `mffc.users` group's commit) have
  none: they are built and shadow-costed.

A dry run gives up (and the candidate is built) when it needs what a
planned node does not have: a term comparison that the top level does
not decide (equal term keys), or a sort that cannot be inferred. The term
order of a planned node is its shallow part and its term key, computed
from its parts (`Arena::termKeyOfParts`), as `termCompare` does for a
tentative node.

`shadow` and `dryShadow` are one routine (`Rewriter::shadowOver`) over
the step's new nodes: the tentative nodes of a speculation, or the
planned nodes of a dry run. An arena node's fanout counts the uses by
tentative nodes and not by planned ones; the routine takes those out
(`newUses`) and adds the kept new nodes' uses either way. The cost of a
planned node is the cost function's shape form (`ShapeCost`: operator,
sort, arity; `adderShapeCost` for `adderCost`). A cost given without one
disables the estimators.

What the policy relies on: the estimate is the shadow build's view,
every component (gain, freed and new cost, components 1-8, ranks known,
order). By construction: the dry run executes the builder's code with
the same inputs, a lookup returns what `mkShared` would return, and one
routine costs both. Planned nodes skip `Arena::checkMk`: only the
winner's build goes through it, and in check mode every candidate's.
Checked: the winner is built and shadow-costed before its commit,
always, and a different view stops with `arena.estimate`; under
`--arena-check-gain` every estimated candidate is also built and
compared (label, witness, view, probe fanouts). `Rewriter::setEstimates`
turns the estimators off (`sea-arena-dag-test` compares: the same Expr,
the same log up to node ids, the same firings).

### Bound

`Scheduler::rejectsByGain(rule, gain)`: the policy never takes a
single-root candidate of that rule at that gain. `DagScheduler` says so
for a cost-gated rule at a negative gain. The costing computes the gain
first; when the policy rejects it there, the view is marked `bound` and
the fanout and nest components are skipped. The order part of the kept
nodes is still computed and dropped, so a bound view reads the term keys
the full view reads; the freed nodes' part is skipped, since their keys
lie in the root's cone, which `tryRules` made current, and reading a
current key changes nothing. A bound view is never admitted, and a
policy that chooses one stops with `arena.scheduler`. The decision is
unchanged: such a candidate was inadmissible with the full view as well,
and the index order of the others is kept. `rule-no-drop` does not count
bound views.

### Same decisions

Besides the views, a costing can influence later decisions only through
what it leaves in the arena. A dry run leaves none of:

- node ids: every order that reads ids reads the order of two live
  nodes, and ids of live nodes keep their creation order;
- fanout events: a speculation's kills raise none;
- term keys: the dry run executes the build's code, so it reads the same
  keys (a planned node's key reads its arguments' keys), and a bound view
  reads the same keys;
- sorts resolved on demand: the dry `mk` resolves the same ones;
- wide numerals: the build interns a value, a lookup does not.

### Probe cache

An `mffc.users` probe (a user's candidates, each with its gain and the
fanout it leaves to the user's shared sums) is kept across group phases
and reused while valid:

- the user is cone-clean (`Arena::coneClean`): no argument edge in its
  cone was patched since the probe. A patch marks the patched user and
  every user above it, stopping at a marked node; `cleanCone` clears a
  node only after its arguments, which keeps "a clean node's arguments
  are clean". The probe of a user above clears the marks of its whole
  cone, so a user below whose mark it clears loses its probe then (the
  mark said a patch came after that probe);
- what the probe read beyond its cone's structure is the same
  (`DryReads::valid`): every fanout read (including the dying-aware and
  the full count, "The size phase before drop-def"), every lookup (run
  again), and the users of a root whose users' operators were read;
- every candidate was estimated.

A reused probe would have read the same keys again, all current, so
skipping it changes no stale event. Check mode recomputes every reused
probe and stops with `arena.probe-cache` if it differs. The cache is
kept across the size phases of one `runArena` (`Rewriter::takeProbes`,
`giveProbes`; `--arena-keep-probes=false` starts each phase empty, an
A/B switch).

### Idle tries at equations

At an equation the DAG-aware set tries `bv.eq.linear`,
`bv.eq.linear-deep` and `cmp.ite-push` besides the programs. Most tries
are idle: the equation is in their normal form, and the try follows a
patch below a term of a side that changed its key. Such a try is made
cheap rather than skipped:

- a numeral of width at most 64 written as a value below 2^64 is read in
  a word (`Machine::numVal64`), also by `numVal`, `zeroLow` and the
  constants' sums; `linearSwap` makes its tests in words for w <= 64;
  `modPow2` divides by 2^w with a shift (`sea-arena-test` compares the
  word arithmetic with GMP over widths 1 to 128);
- `bv.eq.linear-deep` stops at once when no term of either side is a sum
  and neither side has more terms than its leaf budget (the leaf sets do
  not meet); otherwise its sets are small inline sets. Check mode runs
  the general path anyway and stops with `arena.eq-deep` unless it is
  idle without a budget note;
- the leaves of a sum are memoized (`Machine::sumLeaves`): per sum node,
  its leaves or "over the budget", computed once from its arguments'
  entries and kept until the arena's next edge patch (`Arena::epoch`); a
  tentative sum is walked each time. Check mode compares each memo answer
  with the walk (`arena.sum-leaves`).

An exact skip of a costed try that commits nothing (log every read of
changing state, skip the next try when the replayed log reads the same)
was built and measured: the reads of idle tries differ even when their
views do not, and logging every read cost more than the skips saved. A
memo of the self-lookups gained near the noise once the structural index
answered lookups.

## Revisiting rejected candidates

Code: `Rewriter::collectFrontier`, `Rewriter::exists` (`Machine.hh`,
`ArenaMachine.cpp`); `Rewriter::setRevisit` (off: no structure waits;
`sea-rewrite-bench` and `sea-terms --arena-no-revisit`, `sea-vc
--x-arena-no-revisit`);
fanout waits: `Rewriter::flushFanoutWaits`,
`Arena::setFanoutChangeWatch`, `Rewriter::setFanoutRevisit` (off:
`--arena-no-fanout-revisit` of the same two tools,
`--x-arena-no-fanout-revisit`). Tests:
`sea-arena-dag-test` (`revisit`, `fanout revisit`).

A candidate's gain counts the cost of the nodes it would make, and reads
fanouts. When a later commit makes one of those nodes, or changes a
fanout it read, a rejected candidate may be admitted. Without a wake the
output would not be a fixpoint under re-import: a fresh arena, in which
that node exists from the start, takes the step.

Structure waits. When every costed candidate at a node is rejected, the
engine keeps, per candidate, the new nodes whose arguments all exist
(planned nodes of a dry run, tentative nodes of a build): the frontier of
what the candidate would make. The node waits on a hash of each frontier
node's structure, the structure `lookupShared` matches. A node gets such
a structure when a commit makes it, or when a patch moves an edge of a
node so that its arguments match. The engine looks up the nodes a commit
made, the users it patched and the users of hashcons survivors, and
wakes the nodes that wait on them. A wait counts until it wakes its node
or the node is tried again; waits that no longer count, and waits of
dead nodes, are dropped when their hash next appears or at the end of a
round that merged nodes.

Wide nodes. A node of more than 64 arguments (`kWideArity`, untuned) is
looked up by a cheap key first: operator, sort, parameter, arity and the
first and last 8 argument ids (`wideKey`). The engine keeps the keys of
every wide frontier node it collected (and those carried in by
`giveWaits`), a superset of the keys of the wide nodes waited for; a new
wide node whose key is not among them matches no wait, and its full hash
is skipped. A root `and` of many conjuncts, rebuilt at every commit,
then costs a few argument reads instead of a hash over all conjuncts.
The wakes are the same, except that a hash collision between such a
node and a wait no longer wakes anything. Check mode hashes every node
`exists()` sees and stops with `arena.wide-key` if the filter skipped a
waited-for structure; the same check runs in `WaitCarry::triggered` for
carried waits.

Fanout waits. When every costed candidate is rejected, the node also
waits on the fanout of:

- every arena sum the step touches and keeps (an argument of a freed or
  a new node, a replacement): its part of sharedRefs is `sharedRefsOf(k
  + c) - sharedRefsOf(k)` for its fanout k before the step and the
  step's change c of it; the wait holds the range of k with the same part
  (from `max(2, 2 - c)` on the part is c, so the range is open above
  there);
- every arena node an edge from a freed node reaches that the step
  keeps: it is freed too once its fanout drops to the uses the step
  removes (the wait holds the fanouts above that);
- the root, when a replacement is a sum: the root's uses move to it (any
  change).

`Arena::setFanoutChangeWatch` reports the fanout changes of watched
nodes (a flag per node) outside a speculation. After a commit and after a
hashcons round the engine wakes the waiters whose node's fanout left the
range. Not covered: the nest component when no replacement is a sum; a
root that is a sum or a `not` when its replacement is not of the same
operator; the order component; ranks; rejected groups.

Soundness and termination: a wake only queues a node for another try,
which decides as any other. A commit or a hashcons round wakes finitely
many nodes, so the termination argument stands. A hash collision wakes a
node for nothing; the decisions stay a function of the input.

A wake can also lead the greedy policy to a worse result: an equation
woken by a fanout change takes a gain-0 step whose new sum then stays
(the per-candidate limit of "Termination").

## Term-order ties in the queue

Code: `PortScheduler::Ties`, `PortScheduler::nextByTerm`,
`PortScheduler::startWalk` (`Machine.hh`, `ArenaMachine.cpp`);
`DagScheduler` takes `kDefaultTies` (`DagScheduler.hh`; `Ties::Id`, the
one line that sets the default; `Ties::Term` and `Ties::Walk` are
opt-in), switched by `sea-rewrite-bench --arena-ties=id|term|walk` and
`sea-vc --x-arena-ties=id|term|walk`. Tests: `sea-arena-dag-test` (`term
ties`).

The DAG-aware policy's steps depend on the order in which it visits the
nodes of one rank: a step at one node can make another's candidate
cheaper or take a shared node it needed. With ties by id that order is
the import's post-order, so the output depends on the order of the
input's terms.

- `Ties::Id` (default): the import's post-order, then creation order. The
  queue keeps the ids of each rank apart (`RankQueue`: a sorted run and a
  heap of the ids that came out of order) and the ranks with a queued id
  in a bitmap with summary levels (`RankSet`), so taking the least
  (rank, id) does not walk the empty ranks. On a deep DAG almost every
  commit queues a node far below the present rank; a walk from there
  would make the queue quadratic in the depth (`sea-arena-dag-test`,
  `queue`, counts the words visited).
- `Ties::Term`: the queue takes the queued nodes of its lowest rank at
  once, as a batch, and sorts them by `termLess` when the batch starts
  (their arguments rank lower and were visited, so the keys read are at
  the frontier). A node of that rank queued during the batch waits for
  the next batch; a node of a lower rank comes first, in a batch of its
  own; a node whose rank a patch raised is queued again at its rank.
  Interleaving the cones of a rank (in effect a hash order) raised the
  cost slightly and slowed the rewrite.
- `Ties::Walk`: the position of the node in a walk made at start, a
  post-order of the roots' cones with the roots and each node's arguments
  sorted by `termLess`. The walk is a function of the terms and keeps the
  nodes of one cone together, as the import's post-order does. A node a
  commit makes takes the position of the root it replaces
  (`Scheduler::replacing`, called from `commitStep` for every commit: a
  single step, a group, a revisit and each step of a joint step); nodes
  of one position are ordered by id. The walk drops the keys it computed
  when it ends (`Arena::forgetTermKeys`), so the key cache is as with
  ties by id. Positions are recorded only for nodes that are not
  tentative.

What still depends on the input's order with term or walk ties: the id
tie of two nodes of one term, group proposals among equal keys, and with
term ties the batches. Ties by id stay the default: the walk matches
them in cost and is a function of the terms, at a higher rewrite time
(the sorts, and a visit order far from the memory order of ids). Open:
whether to make the walk the default; an import that makes the nodes in
the walk's order would give both the order and the memory order.

## Lookahead

Code: `RuleDef::enables`, `Enable`, `EnableAt` (`Machine.hh`; resolved
by `RuleSet::finish`), `Rewriter::lookahead`, `followUp`, `replayChain`,
`commitChain` (`ArenaMachine.cpp`), the declarations at the end of
`makeBvSliceDag` (`ArenaBvRules.cpp`); `Rewriter::setLookahead` (default
`kDefaultLookahead`, on), switched by `sea-rewrite-bench` and `sea-terms
--arena-no-lookahead` and by `sea-vc --x-arena-no-lookahead`. Tests:
`sea-arena-dag-test` (`lookahead`, `lookahead replay`, the `chain`
family), `test/Expr/arena-dag.test`, `test/VC/arena-dag-compare.test`.

A step that raises the cost alone may pay with the steps it makes
possible: the port takes them, the policy rejects the first one and never
sees the rest. Lookahead lets a rule declare what its step enables, and
the engine costs the step together with those follow-ups.

### Declarations

Each rule-table entry may list follow-up rules by name and where they
apply (`Enable`, search side only: not in the rule file):

- `Result`: at the step's replacement, a node the step made;
- `Users`: at each user of the step's root, rebuilt over the
  replacement.

At a target the follow-ups are tried in the port order of the target's
operator; the first that changes it fires. A follow-up's own `Result`
declarations are followed from its result, so chains compose; `Users`
declarations are followed only from the first step. The declarations
(untuned):

| rule | at | enables |
|---|---|---|
| `add.normalize` | users | `bv.eq.linear` |
| `cmp.ite-push` | result | `ite.true`, `ite.false`, `ite.same`, `ite.bool`, `bool.ite-and-or` |

### The joint step

When the policy rejects a candidate alone and its rule declares
follow-ups, the engine builds the candidate and its follow-ups in one
speculation (`Rewriter::lookahead`): the step, then the `Result` chain
from its replacement, then each user u of the root rebuilt as u's
operator over u's arguments with the root replaced by the end of its
chain, the follow-up at that node, and the `Result` chain from there.
One shadow costing over the speculation gives the joint view: the roots
are the step's root and every user a follow-up rewrote, the replacements
are the ends of their chains. A root all of whose uses are by such users
is left out of the roots and dies with them. If the policy admits the
joint view, it takes the candidate's place among the node's views and
competes with the node's other candidates by gain. A candidate the policy
admits alone is never costed jointly, and with lookahead off no joint
view is computed.

The engine leaves out what it cannot predict exactly:

- a follow-up that reads a fanout (the private AC variants): a tentative
  node has no users yet (counted, `fanout=`);
- a result that existed before the step;
- a user in whose cone the root occurs other than as its argument (a walk
  of the nodes ranked above the root, at most `lookaheadWalk` per user);
- a user whose rebuilt form already exists, or whose last result is the
  root, the user, or an existing node over the root.

Budgets: `lookaheadSteps` (16) follow-up firings per joint step,
`lookaheadUsers` (64) users of the root, `lookaheadWalk` (4096) nodes
per user.

### Commit, log and termination

A chosen joint step is committed one step at a time (`commitChain`): the
candidate's step, then each follow-up matched again at its target as the
arena is then, built and committed. Every step is logged as its own
rule's step, exactly as if the policy had fired the steps one after the
other, so the log format and the checker are unchanged.

The joint view was costed in one speculation, in which every node that
existed before stays as it was. The commit's steps change what the next
step's build finds (forwarded targets, collected nodes made again at a
lower rank, patched users, a user's step built at the user rather than
its rebuilt form). Before committing, the engine therefore replays the
chain (`replayChain`) in a speculation, in the commit's order, and checks
that no build depends on one of these differences:

| reason | the replay's step |
|---|---|
| `no-match`, `no-build`, `fanout` | does not match or build again, or a follow-up reads a fanout |
| `user-exists` | a user's rebuilt form is a node that exists |
| `user-reused` | the user's result holds its rebuilt form |
| `forwarded` | the new cone reaches a target replaced earlier in the chain |
| `rank` | the new cone reaches an existing node in the MFFC of the targets replaced so far whose rank is not that of a new node over its arguments (only if the joint view's ranks are known) |
| `patched-user` | a new node over the end of a replaced target's chain has the structure of a surviving user of that target, patched |
| `view` | the replay's joint view is not the costed one |

`rank` and `patched-user` are upper bounds, so a replay may disagree
where the commit would have agreed, never the other way round. If the
replay disagrees, the joint step is not committed: the candidate's own
view takes its place and the policy chooses again (counted, `fallback=`
and `lookahead-fallback: <reason> <n>`). Committing the candidate's step
alone instead would break the termination argument: the step alone need
not lower the potential. The engine still stops with `arena.lookahead`
if a follow-up does not match or build at the commit, if a user's
arguments are not the predicted ones, or if the steps' changes do not add
up to the joint view's gain and potential components; after an agreeing
replay that is a bug of the replay. The comparison costs nothing beyond
the per-step costings the commit makes anyway, so it stays on in every
mode.

Termination: the joint view is a change of the potential like a
group's. It must lower components 1-8 when it has more than one root,
and the steps' sum must be that change, so every joint step lowers the
potential as one step does. A step inside a joint step need not lower it
alone; the check mode recounts the cost and the potential around the
whole joint step. If a step of the chain ranks its replacement above its
target, the ranks and order components of the joint view do not decide.

Revisits: a joint view registers waits as a candidate's view does (the
fanout ranges its shadow costing reads and the frontier of the nodes it
would make).

A declaration that requires its follow-ups to fire (a predicate on the
joint result, not a cost) would express a split of `concat(a, b) = c`
into slice equations only when every slice simplifies, as Bitwuzla's
variable substitution does; not implemented.

## Group phases to a fixpoint

Code: `Rewriter::setGroupFixpoint`, `hold`, `releaseHeld` (`Machine.hh`,
`ArenaMachine.cpp`); `SchedTuning::groupFixpoint` (default
`kDefaultGroupFixpoint`, on; untuned), off with
`--arena-no-group-fixpoint` of `sea-terms`, `sea-rewrite-bench` and
`sea-qfbv` and `sea-vc --x-arena-no-group-fixpoint`. No effect under a policy
without groups (port, reject). Tests: `test/Expr/arena-group-fixpoint.test`,
`test/VC/arena-dag-compare.test`, `sea-arena-dag-test` (`group fixpoint`).

A group phase extracts one pair per sum, so nested shared sums take one
phase per level: about 16 on large verification conditions, each with few
groups. Every step changes the term keys of the nodes above it, and a stale
key wakes the users that sort by it: without this section's rule each phase
is followed by a visit of most equations and of the whole Boolean layer.

After a phase that fired a group, and until one fires nothing, the engine
holds two kinds of nodes back:

- the users a stale term key would wake, of any operator: they are not
  queued;
- `not`, `and`, `or` and `=>` taken from the queue, whatever queued them:
  they are not tried. Their arguments are Boolean, so none of them uses a
  sum, and no group has one as a root.

All other nodes are normalized between the phases as before. When a phase
fires nothing, the held nodes are queued and the run goes on: they are
normalized, and the group phases start again on what that changed.

- One entry per node (`m_holdState`). A held node that is tried before the
  release (an equation woken by a changed argument) is settled: the try read
  the order of its arguments as it is then, so it is not queued again
  unless something later wakes it.
- A held node may be patched or die. The entry is the node's id, the release
  reads the node as it is then and skips a dead one. Only nodes outside a
  speculation are held, so no entry names a row given back (`checkIds`).
- The end. The engine reaches a hashcons round, and so the end of the run,
  only after a phase that fired nothing with nothing held; `arena.held` stops
  a run that ends otherwise. So every wake of a run is followed by a try
  before its end, and the waits left to an incremental phase are those of
  normalized nodes. Each size phase after solve-eqs is a run of its own and
  holds nothing over.
- Termination. Holding starts only after a group, a step that lowers the
  potential. Between two steps the queue empties (a held node is out of it,
  and holding queues nothing), a phase that fires nothing ends the holding,
  and the release queues each held node once.
- Deferral of AC chains runs inside: the deferred nodes are tried before
  each group phase. An `and` or `or` is held before it could be deferred.
  Revisits (`exists`, the fanout waits) wake as before; a woken Boolean node
  is held when it is taken from the queue.
- Order. The held nodes go back into the scheduler's queue, which orders
  them as any others; the order in which they were held is not read.

The output can differ from the run without it, since the groups of a phase
see Boolean nodes that are not normalized yet, whose terms still count as
uses.

Measured (after v0.15.0), on against off, `sea-terms --rewrite=dag`; user
instructions of the whole run as in "Deferral of AC chains". "Without": also
`--solve-eqs=false --rewrite-lin-eqs=false`.

| queries | options | cost: smaller / same / larger | instructions: geo. mean | sum |
|---|---|---|---|---|
| 157 of SMT-LIB QF_BV | defaults | 0 / 157 / 0 | 1.00 | 1.00 |
| 157 of SMT-LIB QF_BV | without | 0 / 157 / 0 | 1.00 | 1.00 |
| 61 verification conditions | defaults | 1 / 59 / 1 | 0.97 | 0.87 |
| 61 verification conditions | without | 2 / 57 / 2 | 0.96 | 0.79 |

The query with the most instructions takes 0.72 of them without the two
phases and 0.87 with them. No cost changes by more than 0.1%. A run whose
groups need one phase only pays for one more: at most 1.8% more instructions.

## Deferral of AC chains

Code: `Rewriter::setDefer`, `defers`, `flushDeferred` (`Machine.hh`,
`ArenaMachine.cpp`), `Machine::setDeepOpen`, `flatten1` (`ArenaBvRules.cpp`);
`SchedTuning::defer`; `--arena-defer=0|1|2` of `sea-terms`,
`sea-rewrite-bench` and `sea-qfbv`, `sea-vc --x-arena-defer` (another value is
an error). Tests: `test/Expr/arena-defer.test`, `sea-arena-dag-test` (`deep
open`, `defer default`, `defer shared`, `defer permuted`, `defer leftover`).

On by default under the dag policy, at level 2; the level is untuned. The
default is `kDefaultDefer` (`DagScheduler.hh`), which `DagScheduler`
returns as `Scheduler::defaultDefer` and each `Rewriter` starts with, so it
is the same for every client of the policy: `runArena` (`sea-terms`,
`sea-qfbv` through it, `sea-rewrite-bench`, `sea-vc --x-arena-compare`) and
code that makes a `Rewriter` itself. `--arena-defer=0` turns it off. The
port and reject policies defer nothing unless a level is given.

The AC rules open one level per step. The queue is bottom-up, so a chain
of n nested nodes of one operator is flattened from its innermost node
outwards: n steps, each of which sorts and builds a wider node that the
next step frees.

At level 1 (`and` and `or`) or 2 (every AC operator), a node whose
one use is an argument of a node of its own operator is not tried when it
is taken from the queue, unless its terms repeat or it is over a shared node
of the operator (both below). The top of the chain, which has another use,
opens an argument and then the nodes of its operator below it that have
one user, to any depth, in one step. When the queue is empty, the
deferred nodes that are still there (the top was rejected, or stopped at
a shared node) are tried once as without deferral. A run that ends with a
queued node stops with `arena.queue`.

- No witness. The witness of class `ac` lists positions in the list
  flattened one level; a step that opened more has none (`"adv":[]`), and
  the checkers find the matching themselves. The step is an ordinary
  `ac` step otherwise.
- Shared arguments. The nodes opened below a private argument (fanout 1)
  die with the root. The rules that open shared arguments
  (`add.normalize`, `bv.ac.*`) also open below them, and there the
  "private" child does not die with the root: its one user is the shared
  argument, which stays. The step then copies the operands of that child
  into the root. The costing counts this as any other step, so the
  policy may reject a deep step whose one-level form it would take.
- Repeated terms. The inner nodes are not normalized before they are opened,
  so two private chains over the same terms in different orders would be
  opened each into its own top, where sorting them first gives one shared
  node: n chains over m terms would cost about n * m instead of n + m. Each
  node of a deferred operator that is taken from the queue therefore gets a
  print of what it is made of (`Rewriter::chainPrint`): a sum of mixed term
  keys over its arguments, those of its own operator opened to any depth (an
  exclusive or for `xor`, where equal terms cancel), and its numerals folded
  into one. The print of a node is computed from those of its arguments, so
  all of them together take time linear in the edges. A node whose print
  another live node has or had is not deferred: both are normalized as without
  deferral and hash-consing merges them; the first of the two, if it was
  deferred, is queued again. The print reads no ids. It decides only what is
  deferred: a collision costs time, a pair missed costs sharing. A print is
  valid for the term key it was computed at, and a change below a node queues
  the node again ("Stale events"), so terms that become equal later are found
  too. Check mode (`--arena-check-gain`) stops with `arena.print` when a print
  is used at another key.
- Terms repeated within a chain: a known loss. `x | (y | x)` and `y | x`
  normalize to the same node, but the print of an `and`, `or`, `bvand` or
  `bvor` chain is a sum, in which `x` counts twice. Chains that become equal
  only when repeated terms are removed therefore have different prints and are
  deferred: each top opens its own, and n chains over m terms can cost n * m
  instead of n + m. In 100 random queries (2 to 16 private chains or trees of
  one of five bit-vector operators over the same 3 to 20 terms, each with two
  terms repeated) 22 cost more than at level 0, at most 8.9 times as much.
  None of the 157 SMT-LIB queries and 61 verification conditions measured
  shows it. An exact fix takes the sum over the distinct terms, so the set of
  terms of each node, in sets that share their common parts between chains
  (about 190 lines). One set per chain, handed from a node to the one above
  it, is not enough: 15 of the 100 still cost more.
  `test/Expr/arena-defer.test` records the loss.
- Shared arguments of the chain. A node over an argument of its operator
  that has other users is not deferred. Its step lets go of that argument,
  and the other users would else be costed with the use still there: in
  `Sage2/bench_17319` comparisons of a sum kept the sum alive that way (cost
  +2.4%).
- Other terms that normalization removes or folds. Numerals, also 0, 1 and all
  ones, are folded in the print. `x ^ x` cancels in it. `x` and `not x` in
  `and` or `or` make the whole chain a constant, at every level. The AC rules
  do not simplify `x` and `bvnot x` in `bvand`, `bvor` and `bvxor`, nor `x`
  and `bvneg x` in `bvadd`: chains with and without them are different nodes
  at every level, so nothing is lost.
- Still flattened level by level, in quadratic time as at level 0: a chain
  with a shared node of its operator at many links, since each node over one
  is tried, and chains whose prefixes repeat in another chain (two chains over
  the same terms, the second with neighbours swapped), since the nodes that
  repeat are tried. For `bvadd` chains of 2000 links, user instructions at
  level 2 against v0.15.0: every link shared 40.0 of 45.0 G, every 10th link
  2.4 of 23.7 G, neighbours swapped 12.0 of 14.3 G.
- What else can be lost against level 0. Terms of different height: the lower
  one may be opened by its top before the higher one is reached, at level 0 as
  here, and the two levels differ in which pairs they lose. Trees (not chains)
  of `bvxor` in which terms cancel, for another reason than the repeated terms
  above, since the prints are equal there: equal small parts are merged before
  the nodes above them are opened, those then contain different shared nodes,
  and the costing keeps them apart, where level 0 often opens the small parts
  first. 16 random trees over the same 14 terms, each with one pair that
  cancels, cost 1.7 times as much as at level 0 on average. An incremental
  phase (after solve-eqs or a round of root elimination) sees only the nodes
  it queues, not an equal node that it does not visit.
- `add.extract` does not repair what is lost: it restores common pairs, only
  of `bvadd`, only in sums of at most `groupArity` (16) terms, and after the
  queue is empty, so that the nodes above are tried again.

Measured (after v0.15.0, with "Group phases to a fixpoint"), level 2 against
0, `sea-terms --rewrite=dag`. "Without": also `--solve-eqs=false
--rewrite-lin-eqs=false`. Instructions are user instructions of the whole
run, parsing included.

| queries | options | cost: smaller / same / larger | instructions: geo. mean | sum |
|---|---|---|---|---|
| 157 of SMT-LIB QF_BV | defaults | 1 / 156 / 0 | 0.72 | 0.71 |
| 157 of SMT-LIB QF_BV | without | 1 / 156 / 0 | 0.69 | 0.38 |
| 61 verification conditions | defaults | 0 / 61 / 0 | 1.01 | 1.03 |
| 61 verification conditions | without | 0 / 61 / 0 | 1.00 | 1.00 |

The one cost that changes is smaller by 1. The largest gains are long chains
(`float/sin.c.125`: 11.9 G instructions instead of 148.5 G). The largest
increase is 4%. Queries without long chains pay for the prints, which every
engine computes anew: two verification conditions with 440 incremental size
phases take 3.5% more, 7 of 240 G instructions.

## Root elimination

Code: `include/sea/Expr/Arena/RootElim.hh`, `lib/Expr/ArenaRootElim.cpp`,
`runArena`'s `rootElim`. Front end: `sea-terms --rewrite=dag
--rewrite-root-elim` (off by default) and the `--root-elim-*` options.
Tests: `test/Expr/arena-root-elim.test`, `arena-root-elim-trial.test`,
`arena-root-elim-fixpoint.test`, `arena-effort.test`.

A costed, DAG-aware replacement for the root-level passes of a solver
preamble (z3's `propagate-values` and `solve-eqs`): a root conjunct that
defines a term lets the term's other occurrences become its value.
Unlike those passes it keeps the defining conjunct, so the output is
equivalent to the input, not only equisatisfiable (a definition `x = t`
can itself be unsat when neither side is free). It reads no sea-vc
structure, so it applies to queries of any producer. SolveEqs.md
generalizes it (solve-eqs, the default with `--rewrite=dag`; root
elimination alone: `--rewrite-root-elim --solve-eqs=false`).

### Candidates

The root is one conjunction `and(c_1..c_n)` (sea-terms rewrites the
conjunction of a file's roots as one root). A conjunct c_k defines x :=
t when it is:

| conjunct | x := t | kind |
|---|---|---|
| `x = c`, `c = x`, `iff` alike; x an atom, c a numeral, `true` or `false` | x := c | const |
| `x` (a Boolean atom), `not x` | x := true, x := false | lit |
| `T = c`, `not T`, any other Boolean conjunct T (not `=`, `iff`, `not`, `distinct`) | T := c, T := false, T := true | const-term |
| `x = y`, both atoms | the one with fewer uses := the other | atom |
| `x = t`, `t = x`, x an atom, t not a constant | x := t | term |
| `T = t`, neither side an atom or a constant (`--root-elim-term-terms`) | T := t or t := T | term-term |

These are the pairs the `subst` class takes from a conjunct, so every
substitution is one checked step. const-term is
`--root-elim-const-terms` (on). `x = y` eliminates the atom with fewer
uses; a tie keeps the one first in the term order.

A candidate needs x to occur in another conjunct, and x must not occur
in t (`skip-occurs`). x occurs in t exactly when t is an ancestor of x,
which the step computes anyway. Whether x occurs in another conjunct is
read from the same walk (an edge from the root to a marked node at a slot
other than k), so a candidate costs the ancestors of x, not the arity of
the root `and`.

### The step

For x := t at conjunct k: mark the ancestors of x (its users,
transitively, through the use lists), rebuild every marked node below
the root except through conjunct k, over the rebuilt arguments, with x
replaced by t (`mkShared`: a rebuilt node that exists is reused), and
make the new root `and` with c_k at position k. Then `replace(old root,
new root)` as one `e` step of class `subst`, `adv [k]`, label
`root-elim.<kind>`, and `collect` of the old root. The step is a pure
substitution: no folding inside it; the size rules fold what it exposes,
in the size phase after the round. The rebuild runs in a speculation; a
rejected candidate leaves no trace. The subst steps have no rule program
(`rid`), only the class.

### Cost

The gain of a step is adderCost of the nodes it frees minus that of the
nodes it makes:

- freed: every rebuilt ancestor (all die: none is in c_k's cone except
  c_k, since t does not contain x), c_k excluded;
- made: the new nodes of the rebuild (a node `mkShared` found is free).
  A new node is free also when the size rules will fold it: every
  argument a constant (or such a node), `=` / `iff` of one node, `or`
  with `true`, `and` with `false`, `=>` from `false` or to `true`; an
  `ite` with a constant condition goes too. The same test on the old
  ancestors: a fold that was possible before the step is not its gain.

The rebuild makes at most one node per ancestor and the old ancestors
die, so a substitution at the root grows the DAG by at most one node per
copy of c_k inside another conjunct, and never reduces sharing. The gain
is 0 unless nodes merge or fold.

Policy (each number an option, untuned):

- const, lit, const-term fire whenever x occurs in another conjunct, also
  at gain 0: a constant shrinks the circuit a bit-blaster makes even when
  the DAG keeps its size (a hypothesis, not ablated).
  `--root-elim-const-costed` costs them like the others.
- atom and term fire at gain >= `--root-elim-min-gain` (1): only when
  something merges or folds (`skip-gain` otherwise).
- term: `--root-elim-max-def-nodes` bounds t's cone (default 0, no
  bound; for consumers that expand terms).

The gain is an estimate (`--root-elim-estimate=folds`, the default):
values other than `true` / `false` are not computed, and what other
rules make of the result (`x - y` after x := y) is not seen. The trial
estimate sees them.

### The trial estimate

`--root-elim-estimate=trial` (`RootElimOptions::Estimate::Trial`). The
gain of a costed definition is measured on the substitution as the size
rules would leave it:

- The rebuild runs in a speculation, as the step does. Each tentative
  node it makes or finds gets the size rules before its users are
  rebuilt over it: the rules of its operator in the port order, the
  first that changes it fires, again on the result, up to
  `--root-elim-trial-steps` (16) firings or a node that existed. The
  rules run through a `Machine` of the run's rule set, options and sort
  resolver.
- A fanout read in a rule's match or build answers "shared" (at least 2;
  counted, `trial-fanout=`): a new node has no users yet and an arena
  node's fanout after the commit is not known. Every rule that reads a
  fanout reads it only to open a node of fanout 1 (the private AC
  variants, `lin.sum`), so "shared" opens less, never more; `lin.sum`
  still opens a linear node whose bases meet another argument's, which
  is the cancellation of `(y + 1) - y`.
- The gain is a trial dereference over fanout, as the shadow build's: the
  new nodes a commit would keep are the tentative nodes reachable from
  the new conjuncts; an arena node loses the uses of the dropped
  tentative nodes and of the old root at the rebuilt slots, and gains the
  new root's; a node whose fanout drops to 0 is freed and its arguments
  lose a use.
- Then the speculation is rejected, and a candidate that passes is built
  again as the pure substitution and committed: the step and its
  certificate are those of the folds estimate. The size phase after the
  round makes the folds the trial predicted.

What the trial does not model: the policy's cost gates (a trial fires
the first rule that changes a node, as the port does), rules at the
nodes a rule build makes below its result, and rules at the old nodes.
Within a round, an earlier step leaves its substitution unnormalized
until the size phase, so under the trial the costed kinds (atom, term,
term-term) run only in a round in which no constant definition fired.
The trial takes no step of a rule with a cost of its own ("Per-rule
costs"). A trial sees only what the size rules do: without `lin.sum` they
do not cancel a linear term outside an equation, so x := y + 1 over `(y +
1) - y` is skipped at gain 0 by the trial too; with `--rewrite-lin-sums`
it fires.

### T = t and the orientation

`--root-elim-term-terms` (`RootElimOptions::termTerms`, off). A root `T =
t` whose sides are neither atoms nor constants is a definition in both
orientations, and so is an `x = t` with x an atom (t := x). Both
orientations go through the checks and the estimate; the one of larger
gain is taken, against `--root-elim-min-gain`. Ties keep the base
orientation: x := t for an atom x, and for T = t the side of higher rank
replaced by the other, the term order breaking a rank tie. A step whose
x is not an atom is labelled `root-elim.term-term`; `reversed=` counts
the x = t read as t := x. The certificate is unchanged: `subst` reads
(p, q) from the `=` in either order. The reversal wins only through rule
folds that are asymmetric between x and t; no input where it wins
strictly is known, so `reversed=` is 0 in the tests and that path is
untested. A non-atomic x joins the eliminated set (its node id) as an
atom does, and the cone walk of t refuses any eliminated node.

Orientation, cycles, order:

- A constant side is t; an atom side is x; two atoms by uses.
- No cycles: x does not occur in t. A non-constant definition eliminates
  x for the rest of the run, and a later x = t whose x or t holds an
  eliminated atom is skipped (`skip-eliminated`), so a definition is
  never read back the other way. After x := t, x occurs only in c_k.
- Order in a round: const, lit, const-term, atom, term, term-term;
  within a kind by conjunct position. Positions are stable within a
  round (a step keeps the root's arity), and each step re-reads its
  conjunct from the current root.

### Rounds and the other phases

The size phase, then rounds of root elimination, each followed by a size
phase on the same arena and log; a round that substitutes nothing ends
the loop, which runs to the fixpoint. `--root-elim-rounds` (10000) is a
safeguard, not a tuning: an atom that a round substitutes never occurs
outside its definition again (no rule makes an atom), but a non-atomic
term with a constant value (const-term) can be made again by the size
rules, so no measure bounds the rounds. A run that reaches the bound
prints `capped=1` and warns `root-elim.round-cap`. The size phase folds
what a round exposed: new constant conjuncts (an `and` flattened into the
root, `x = 5 + 3` folded) are the next round's definitions. A chain of
guard literals needs one round per link, each literal exposed only by
the size rules folding the previous one; queries with hundreds of such
links exist, hence the large bound. The size rules never undo a
substitution (no rule replaces a constant by a term).

Incremental size phases (`--root-elim-incremental`, on; solve-eqs'
phase loop the same, `--solve-eqs-incremental`):

- A phase starts from the nodes the round made, the nodes it left
  private and their users (a fanout guard may hold now), and the waiters
  of the last phase whose trigger the round fired
  (`Rewriter::WaitCarry::triggered`: a watched fanout out of its range,
  a node made with a waited-for structure), not from every node
  (`Scheduler::restrictStart`).
- The last phase's open waits are open again in the next one
  (`Rewriter::giveWaits`), as if one Rewriter had run both, and so is the
  probe cache. Two triggers are not seen across the runs: a structure
  that appears by patching an existing node between them, and a fanout
  that leaves its range and returns between them.
- The engine's wakes do not cover every retry that a whole-cone phase
  makes. So when a round substitutes nothing, a whole-cone size phase
  checks the fixpoint (`sweep-fired=`); if it folds anything, the rounds
  go on. A whole-cone phase after the result fires nothing.

The incremental path does not reach the whole-cone path's output byte
for byte: a different order of the same rules can reach another fixpoint.
`--root-elim-incremental=false` runs whole-cone phases.

Effort (`sea-terms --rewrite-effort=full|fast`, full by default): fast
bounds root elimination and solve-eqs to 32 rounds / phases each, never
runs the whole-cone check of the fixpoint, and does not warn when that
preset bound is reached (`capped=` is still reported). The steps are
those of full, fewer: every log certifies the same way. An explicit
`--root-elim-rounds` or `--solve-eqs-rounds` replaces the preset bound
and warns when it is reached; the whole-cone check stays off. Fast is
several times faster on queries with long guard chains, at a larger
output.

z3's `solve_eqs` orients `x = t` by fixed tests and moves the definition
to the model converter (equisatisfiable only). A z3-native form of this
pass would keep the definition and decide each substitution by its
effect on the shared size of the conjuncts that contain x; it would need
a parent index over the goal (the arena's use lists), a rewriter cache
that survives the trials, and a per-term cost.

## Linear sums

Code: `linSumBuiltin` (`lib/Expr/ArenaBvRules.cpp`), the rule `lin.sum`
of `bvSliceDag`, `Budgets::linLeaves`. Front end: `sea-terms
--rewrite=dag --rewrite-lin-sums` (off by default; the machine option
`lin.sum`, read by the builtin). Test: `test/Expr/arena-lin-sum.test`.

The size rules normalize a sum as a multiset of terms (`add.normalize`,
`add.private`) and decide equations as linear forms (`bv.eq.linear`).
Outside equations nothing reads a sum as a linear combination: `y + y *
255` keeps both terms, and `(y + 1) - y` and `x - (x - z)` stay, because
`bvsub` is folded only for a numeral (`sub.const`) or one node on both
sides (`sub.self`).

`lin.sum` (class `lin`, cost-gated) rewrites a `bvadd` or `bvsub` as one
linear combination mod 2^w:

- The root's arguments are read through `bvadd`, `bvsub` and `bvneg`. A
  nested linear node is opened when it dies with the root (fanout 1 under
  opened nodes that die), or when its bases meet another argument's (a
  cancellation or merge is possible). Any other node is a term with
  coefficient 1; `t * k` (a binary `bvmul` by a numeral) is the base t
  with coefficient k, and t is not opened: a constant is not distributed
  over a sum.
- Coefficients of one base (node identity) are added mod 2^w, zero ones
  dropped, numerals folded into one constant.
- Emitted: a coefficient k at most 2^(w-1) is positive (the term, or `t
  * k`); a larger one is negative, -k mod 2^w, and its term goes to N.
  With N empty the result is the sum of P, the constant last (the form of
  `add.normalize`). Otherwise it is `P + c - N`, `-N` (`bvneg`) when P
  and c are empty, or `P + c + -N` when no `bvsub` may be made (below).
- Budget: 64 bases over all arguments (`linLeaves`, untuned); over it the
  rule does nothing (counted).

Constraints from the engine:

- The potential counts `bvsub` nodes first (elim), so a step that makes a
  `bvsub` and frees none is never admitted. The rule emits `P - N` only
  when the step frees one: the root is a `bvsub`, or an opened `bvsub`
  dies with it. Otherwise it emits `P + c + -N`.
- The rule is cost-gated: opening a shared node keeps it alive, so `(a +
  b + c + d) - a` with the sum used elsewhere would make `b + c + d` next
  to it (gain -w) and is rejected; `x - (x - z)` with `x - z` shared folds
  to z (gain w).
- `P - N` and `P + -N` cost the same under adderCost, and `P - N` is one
  adder with a carry-in in a bit-blaster, so it is taken where allowed.
  adderCost would prefer `t * (2^w - k)` for a negative term, but it
  counts a `bvmul` as w whatever its constant, while a bit-blaster builds
  one adder per set bit of the constant, and -k has the high bits set.
  Negative coefficients therefore never become multipliers: a bit-level
  decision that adderCost cannot express.

Certification: each step is one `e` step of class `lin`, which compares
the linear forms of both sides read through every linear node.

The rule never raises adderCost; on the measured queries its effect at
the bit level was small and mixed, so it stays off. Its gain shows after
root substitutions with arithmetic sides, which the measured queries
have only under guards (contextual substitution, open).

z3's `poly_rewriter` normalizes by term the same way but has no notion of
a shared sum (with `flat`, a shared sum's terms are copied into each
user); the DAG-aware version adds a use count per node, a cost guard on
the whole step, and an emitted form chosen by adder cost.

## ite chains

Code: the four `ite.chain` programs of `bvSliceDag`. Front end:
`sea-terms --rewrite=dag --rewrite-ite-chains` (on by default; the
machine option `ite.chain`). Test: `test/Expr/arena-ite-chain.test`.

An ite whose arm repeats an arm of an inner ite selects between two
values only, under a combined condition. `bv.ite-merge` covers two of
z3's four one-sided cases; `ite.chain` covers the other two, and two
inner ites over one pair of arms.

`ite.chain` (class `bool`, cost-gated), four programs, any sort:

| program | left | right |
|---|---|---|
| 1 | `ite(c, x, ite(d, y, x))` | `ite(c or not d, x, y)` |
| 2 | `ite(c, ite(d, x, y), x)` | `ite(c and not d, y, x)` |
| 3 | `ite(c, ite(d, x, y), ite(e, x, y))` | `ite(ite(c, d, e), x, y)` |
| 4 | `ite(c, ite(d, x, y), ite(e, y, x))` | `ite(ite(c, d, not e), x, y)` |

Arms are compared by node identity (`same`). `d != c` (1, 2) and two
distinct inner nodes (3) or arms (4) are search-only tests: in those
cases `bool.ite-same-cond` and `ite.same` give the smaller result, and
the rewrite is sound without the test. The combined condition is left to
the other rules.

The gate: the engine's gain decides. For an ite of width w (adderCost:
w per ite, 1 per not, and, or, Boolean ite): programs 1 and 2 gain w - 2
for a private inner ite and -2 for a shared one (a width-1 ite never
pays; at w = 2 the potential's ops component rises); programs 3 and 4
gain 2w - 1 (or 2w - 2) when both inner ites are private, w - 1 (w - 2)
when one is shared, below 0 when both are. The test pins the rejected
cases. A shared inner ite whose every user is an ite.chain root dies only
when all fire; no single step sees that (an `mffc.users` group over an
ite would; not done).

Certification: one `e` step of class `bool` per firing, decided as a
truth table over the conditions with the arms as leaves; the class keeps
the nodes both sides share as atoms first, so a wide shared condition
does not exhaust its bound. The four programs are `smt-bounded`.

z3's `bool_rewriter::mk_ite_core` (`ite_extra_rules`) applies the same
rules to every ite whatever the inner ite's other users; the DAG-aware
version gates them on the step's gain with sharing.

## Comparisons with numerals

Code: `cmpSliceBuiltin`, `cmpRangeBuiltin`, `CmpBuild`
(`lib/Expr/ArenaBvRules.cpp`), `cmpCost` (`ArenaMachine.cpp`), the class
`check_cmp` (`utils/arena-check.py`). Front end: `sea-terms
--rewrite=dag` (on by default, `--rewrite-cmp=false` turns it off; the
machine option `cmp`). Tests: `test/Expr/arena-cmp.test`,
`test/Expr/arena-check-cmp.test`, `sea-arena-dag-test` ("rule cost").

A comparison of a term with a numeral is a w-bit comparator. When the
numeral has low zero bits or high zero (or one) bits, the comparison
reads fewer bits: `x <u 16` is `x[7:4] = 0`.

### The rules

`cmp.slice` (class `cmp`, cost-gated), for the eight orders with one
numeral side, normalized to `x < k` or its negation:

- unsigned `x <u c`, 0 < c < 2^w: drop the j low zero bits of c (`x <u
  c` iff `x[w-1:j] <u c >> j`); with C = c >> j odd and p its bit length,
  - C = 1: `x[w-1:j] = 0`;
  - high zeros (p < w - j): `x[w-1:j+p] = 0 and x[j+p-1:j] <u C`;
  - high ones (C has q leading ones, then a zero): `not(x[w-1:w-q] =
    ones) or x[w-q-1:j] <u r`, r the bits below the ones; C all ones:
    `not(x[w-1:j] = ones)`;
  - a narrow compare `x[hi:lo] <u C'` is itself a zero or all-ones test
    when C' is a power of two or its low zeros follow ones only;
- signed `x <s c`: the sign test `x[w-1:w-1] = 1` for c = 0, `sign or x
  <u c` for c > 0, `sign and x <u c` for c < 0 (the unsigned part
  narrowed as above); `x >=s 0` is `x[w-1:w-1] = 0`;
- `<=`, `>`, `>=` through `x < c + 1` and the negation; the bounds of the
  domain decide to true or false.

When x is an extract, the slices are taken of its argument (one base
term for the class).

`cmp.range` (class `cmp`, cost-gated): `(x + k) op c`, with `x + k` a
`bvadd` of two arguments, one a numeral, and private (fanout 1). The set
of values of `x + k` that satisfy op c is an interval mod 2^w (a signed
order shifts by 2^(w-1)); subtracting k gives an interval [a, b) of x,
mod 2^w: empty or everything gives false or true; a = 0 gives `x <u b`;
b = 0 gives `x >=u a`; a < b gives `x >=u a and x <u b`; a > b (it
wraps) gives `x <u b or x >=u a`; each bound narrowed as `cmp.slice`
narrows it, in the same step. x must not be an extract or another `y +
k'` (the class reads `x + k` as k added to x from its bit 0).

`bv.cmp.num` (class eval, never-raises) folds an order comparison of two
numerals to true or false.

### The cost

Under adderCost a comparison costs 1 (a Boolean node) and an extract its
width, so no narrowing can pay. The two rules are judged by `cmpCost`
(their own cost, "Per-rule costs"): adderCost, except that an order
comparison costs its operands' width w (a comparator is a w-bit carry
chain) and an extract costs 0 (wiring). `=` keeps adderCost's 1, so a
zero test of a slice costs 1: cmpCost underestimates the slice tests and
favours the rewrite, like z3, which applies it unconditionally. Untuned.
Every other rule keeps adderCost; a global cmpCost would have changed the
decisions of other rules (an extract free under cmpCost makes
`bv.extract.concat` on the low half of a shared concat lose its tie).

### Sharing

A bound and a bit test on one term (`bit7(u) = 1 and u <u 63`) must stay
on one term for a SAT solver to relate them. z3 turns the bound into a
slice of u and its extract push turns the bit into a narrower sum, so
the two sit on different terms. Here:

- `cmp.slice` reads slices of the compared node itself; the node stays,
  and its other users read the same node. The arena has no
  extract-over-arithmetic push, so the slice is never moved into the sum.
- `cmp.range` moves a bound from `x + k` to x, so it fires only on a
  private `x + k`. A shared one keeps its comparison, which `cmp.slice`
  may still narrow on the sum (`arena-cmp.test`, the shared case).

### The class cmp

`check_cmp` (about 120 trusted code lines): a and b are Boolean; not /
and / or are opened, Boolean constants are values, every other node must
be an atom: an order, = or distinct with exactly one numeral side (by
class constant), the other side a view of a base term t (by class):

    [extract hi lo of] [t + kf, a bvadd of t and one numeral, read as t,
    else] t

The atom holds iff rel(y, c) with y = ((((v + kf) mod 2^w) >> lo) mod
2^m + ks) mod 2^m, v the value of t, m the width of the view; a signed
order sets ks = 2^(m-1) and adds it to c, which makes it the unsigned
order.

The class reads the sides twice, and either reading may decide the step.
The first takes the constant of a node's class (above). It can lose a view
or an atom: when an earlier step proved `extract 31 21 (zero_extend 32 x)`
equal to 0, `= (extract 31 21 ..) 2047` has two numerals and no base, and
once that comparison is proved false it is only false, while the other side
still ranges over every value of the base. The second takes only num, true
and false nodes as constants and reads every other node by its operator, as
the Lean class does on the current structure (its direct path). A node has
the value of its current structure in every interpretation, so each reading
is sound alone.

All atoms must read one base t (at most 64 atoms); the Lean class
bounds 128 entries with repeats and the not / and / or depth at 16, and a
step outside its bounds goes to its fallback.

The decision is by bits. Each atom is a small automaton over the bits of
v from bit 0 up: the carry of + kf from bit 0, the carry of + ks from bit
lo, and the order of the sum bits against c so far (a differing higher
bit decides). The class runs all atoms together: level 0 is the initial
vector, level i + 1 the successors of every vector of level i under bit 0
and bit 1, merged (at most 4096 vectors per level). After w levels each
vector gives every atom's value; a and b must agree on each.

Soundness: every value v of t takes a path through the levels, so its
vector is among the final ones, and that vector's atom values are the
atoms' values at v. So a and b agree under every interpretation: a plain
equality. Complete for the fragment (one base, the bounds). The Lean
checker's class (sea-arena-lean `V/Cmp.lean`, `cmp_sound`) is the same
procedure on the step's view, proved: the automaton's invariant
(`crun_inv`, `crun_final`), the exploration's coverage
(`cexplore_covers`), the atoms' meaning (`cAtom_ok`), and the Boolean
evaluation (`cEval_ok`). A step costs about w * atoms * vectors; a rule
step has at most four atoms.

The class reads one level of extract and one `t + k`; a range over an
extract (a field of a word plus a numeral) would need the adder to start
at the field's bit, and `cmp.range` does not fire on it.

z3's `bv_le2extract` (`bv_rewriter::mk_leq_core`) narrows every `bvule`
by the high zero bits of the numeral, drops no low bits, has no
high-ones case, and reads no sharing.

### Orders of a term with itself

`bv.cmp.refl` (class bool, never-raises) folds an order of a term with
itself: `t <u t`, `t >u t`, `t <s t` and `t >s t` to false, `t <=u t`,
`t >=u t`, `t <=s t` and `t >=s t` to true. One program per order; the
two arguments must be one node. The other rules of an order need a
numeral side, so `t <u t` stayed when a substitution made both sides one
term. The bool class decides an order whose two arguments are one class
or one numeral (strict: false, else true); an order of two other values
stays an atom. Like `bv.cmp.num`, the rule takes the cost of the order's
other rules (cmpCost; one cost per operator). Test:
`arena-cmp-refl.test`.

## Extracts of extensions

Code: `extractExtBuiltin` (`lib/Expr/ArenaBvRules.cpp`). Front end:
`sea-terms --rewrite=dag` (on by default, `--rewrite-extract-ext=false`
turns it off; the machine option `extract.ext`). Test:
`test/Expr/arena-extract-ext.test`.

`bv.extract.ext` (class `slice`, cost-gated under adderCost) reads
`extract(hi, lo, zext / sext(v))`, v of width n, through the extension:

- hi < n: `extract(hi, lo, v)` (v itself for all of its bits);
- zero_extend, lo >= n: the numeral 0;
- lo < n <= hi: the extension of v's part, `zext / sext(hi - n + 1,
  v[n-1:lo])`;
- sign_extend, lo >= n: copies of the sign bit, `sext(hi - lo,
  v[n-1:n-1])` (the sign bit itself for one bit).

z3 reads a zero_extend as `concat(0, v)` and pushes the extract into the
concat; this is the same rewrite for both extensions. It is wiring: the
bit-blasted form does not change, and the gain is in what reads the
result. Under adderCost a slice inside v replaces an extract by an
extract (gain 0, plus the extension when it dies; the potential's rank
component admits it), and a straddling slice or a slice of sign copies of
a shared extension adds a node and is rejected. It is not an extract
over arithmetic, which the arena does not push.

## Equations of extensions

Code: `eqExtBuiltin` (`lib/Expr/ArenaBvRules.cpp`), `seg_eq_lits` and
`check_slice` (`utils/arena-check.py`). Front end: `sea-terms
--rewrite=dag` (on by default, `--rewrite-eq-ext=false` turns it off; the
machine option `eq.ext`). Tests: `test/Expr/arena-eq-ext.test`,
`test/Expr/arena-check-slice-eq.test` (the class, with a differential
against truth tables).

`cmp.slice` turns a bound on an extension into tests of its slices, and
`bv.extract.ext` reads the slices through the extension; an equation of
a zero_extend with a numeral, `zext(c) = 97`, is also common on its own
(byte compares widened to a word).

### The rule

`bv.eq.ext` (class `slice`, cost-gated, adderCost): `X = K`, K a numeral
on either side, X `zext / sext(v)` or `extract(hi, lo, zext / sext(v))`,
v of width n. Bit j of X is bit lo + j of v below n, then a zero bit
(zero_extend) or a copy of v's sign bit (sign_extend):

- zero_extend: a one bit of K at a zero bit of X makes it false; X all
  zero bits (lo >= n) and K = 0 makes it true;
- sign_extend: the bits of K at the copies and at v's sign bit (when the
  slice holds it) not all equal make it false;
- otherwise `v[min(hi, n-1):lo'] = K'`, lo' = min(lo, n - 1), K' the bits
  of K over v's part (the sign bit's for a slice of copies only); v
  itself for all of its bits.

It covers the zero tests, the all-ones tests (`cmp.slice`'s `not(... =
ones)`) and any numeral. It makes no order comparison, so the
termination argument with two costs is unchanged. An equation of two
non-constant sides (`zext(a) = zext(b)`) is outside the class, and the
rule does not fire on it.

### The class: an equation against a constant

The class `slice` decides bit-vector sides by their segment lists. For
Boolean sides it reads each side as an equation against a constant:

- a side is a Boolean constant (the constant of its class): true is the
  empty set of literals, false is false;
- or `S = T` (two arguments) with S and T bit-vectors of one width w,
  and the segment list of T all constant bits, else that of S; any other
  Boolean node is outside the fragment and the step is rejected;
- the constant side gives a w-bit value K. Bit j of the other side's
  segment list against bit j of K: a constant bit that differs makes the
  side false; bit i of a term class c gives the literal ((c, i), K's bit
  j); one (c, i) required 0 and 1 makes the side false. Otherwise the
  side is its set of literals.

a = b holds iff both sides are false, or both have one set of literals.
Soundness: an equation holds iff each of its bits agrees, and bit j of a
segment list is the constant bit or bit i of term c; so it holds iff
every literal holds, and it is false in every interpretation when two of
its bits cannot agree. `arena-check-slice-eq.test` pins it: the
narrowings the rule makes, rejections, and random steps over views of
two atoms against their truth tables. The Lean checker's class
(sea-arena-lean `V/Slice.lean`, `sliceEq`, in `slice_sound`) is the same
procedure; a Lean checker without the class sends these steps to its
fallback.

## Linear equations

Code: `lib/Expr/ArenaLinEq.cpp` (`include/sea/Expr/Arena/LinEq.hh`),
`runArena`'s linEq. Front end: `sea-terms --rewrite-lin-eqs` (on by
default with `--rewrite=dag`, off with `--rewrite=port`;
`--rewrite-lin-eqs=false` turns it off) and the `--lin-eqs-*` options.
Tests: `test/Expr/arena-lin-eq.test`, `arena-lin-eq-usage.test`.

Equalities between linear forms of wide sums are a large part of what a
word-level preprocessor such as Bitwuzla's normalize gains over the size
rules: cancellations across the two sides, negative terms moved over, one
canonical difference shared by several equations. `bv.eq.linear` cancels
terms by node identity only and does not read through `bvsub`, `bvneg`
or a product by a numeral.

### The rule

A phase after root elimination and solve-eqs, followed by the size
rules. Every live equation `l = r` of bit-vectors with a linear side
(`bvadd`, `bvsub`, `bvneg`, `bvmul` by a numeral) is read as linear forms
over its bases (every other node, by identity after a hashcons pass; a
product by a numeral is distributed, as the class `lin` reads it). D is
the form of l - r without its constant c0, its terms in the chain order,
the leading coefficient at most 2^(w-1) (else D and c0 are negated). The
equation becomes:

- no base: true or false (`lin.eq-const`);
- one base: `k * T = c` (`lin.eq-num`);
- more: `P - N = c` (`diff`) or `P + c' = N` (`bal`; c' = -c), P and N
  the terms of positive and negative coefficient (negated), each a
  left-associated chain of binary sums, a term `t` or `t * k`
  (`lin.eq-diff`).

The chain order (`--lin-eqs-order`): bases that occur in more equations
first, ties by term key (`freq`, default), or the term key (`key`); a
family of equations over common bases then shares the prefixes of its
chains. The size phase after the phase flattens a prefix that only one
equation uses (`add.private`); that changes neither the adder count nor
the AIG, and a shared prefix stays a node, so the gate's estimate of
shared prefixes holds; the phase runs once, so no later lin-eqs phase
loses the chain. One `e` step per equation, class `lin`, which accepts an
equation whose l - r has the input's form up to sign: no checker code of
its own. Equations with more than `--lin-eqs-max-bases` (64) bases are
left (counted, `over-budget=`).

### The gate

A single equation rarely pays: the first equation of a family pays for
the chain the others reuse. The phase therefore decides for all
equations at once: an AIG estimate of the whole query, by reference
counts over the DAG in which every candidate equation is a switch between
its forms (the old one, diff, bal); a node that exists and stays costs
nothing. Moving a switch adds the nodes that become live and removes the
ones that die. Costs per effective bit (e: the bits that are not
constant; a sum of zero-extended k-bit terms has k + ceil(log2 terms), a
product by a numeral adds its bit length, a numeral has its bit length;
for a `bvsub` and for the `=` that reads it, the larger operand width
plus one):

| node | AND gates |
|---|---|
| `=` of two terms | 4 e |
| `=` with a numeral | 1 e |
| `bvadd` of k terms | 7 e per adder, 4 e for the numeral |
| `bvsub` | 10 e |
| `bvmul` by k | 7 (w - tz(k)) per set bit of k after the first |

The constants follow sea-arena-solve's bit-blaster (an adder about 7 w,
an adder with a numeral about 3.5 w, a `bvsub` about 10 w since it
negates then adds, `=` of terms about 4 w and with a numeral about w).
`--lin-eqs-cost` sets them; untuned.

`--lin-eqs-gate`: `site` takes the equations one by one from none, each
in the form that lowers the estimate most; `global` (default) also starts
from all equations in their first new form and puts each in its best form
given the others, passes until nothing moves, and keeps the better of the
two; `none` takes every equation. `--lin-eqs-form`: `bal` (default;
untuned), `diff`, or `best` (the gate chooses per equation; it follows
the estimate, which does not always see what makes bal smaller). Counters:
`rewrite.lin-eqs` (`sites`, `fired`, `gated`, `bal`, the estimate before
and its change).

With drop-def on, the phase runs before drop-def and does not see the
definitions it will remove ("The size phase before drop-def"); after a
`w` step the log admits no `e` step (the checkers reject it, `w.phase`).

## The size phase before drop-def

Code: `runArena` (`lib/Expr/ArenaCompare.cpp`), `Arena::setDying`,
`Arena::settleDying`, `solve::pendingDrops`
(`lib/Expr/ArenaSolveEqs.cpp`). Tests: `test/Expr/arena-drop-last.test`,
`test/Expr/arena-drop-cycle.test`.

drop-def is the final phase: after a `w` step the log admits only `d`,
`w`, `x` and `q` steps (SolveEqs.md, "drop-def"), so no size rule can run
on what a drop exposes. A definition that drop-def removes would still
count as a use for every phase before it: in a commutativity miter the
kept definitions `a = v3 * v2` and `b = v3 * v4` gave the inner products
of `(v3 * v2) * v4 = (v3 * v4) * v2` a fanout of 2, `bv.ac.private` opens
only arguments of fanout 1, and the output kept the miter.

The phase order with drop-def on (`--solve-eqs-drop-defs`,
`SolveEqsRun::dropDefsOutput`):

1. the size phase, root elimination's rounds (if on), solve-eqs' phases,
   each followed by a size phase;
2. `pendingDrops`: the root conjuncts drop-def will remove, to its
   fixpoint, and the nodes only they use (their MFFC, as `residualCost`
   computes it); `Arena::setDying` marks these nodes dying;
3. lin-eqs, which skips dying nodes (no site, no cost) and is followed
   by a whole-cone size phase when it fires;
4. otherwise a last size phase: incremental from the nodes that lost a
   use to a dying node and their users; with the sweep (full effort) a
   whole-cone phase follows when the incremental one fired;
5. `clearDying`, then drop-def's `w` steps.

Dying nodes are a search-only view; the structure, the log and the
certificate do not change. `Arena::fanout` leaves out the argument edges
from dying nodes, so every reader of a fanout sees the definitions as
gone: the `*.private` builtins' fanout guards, the shadow build's MFFC
gain, the group phase, the lookahead and the probe cache. A patch of a
dying node's argument moves the discount from the old target to the new
one, a kill ends it. The engine tries no rule at a dying node, the group
phase does not walk into one or take one as a root (`arena.group` if a
proposal does), and neither the group phase nor the lookahead counts one
as a user, so no step changes a definition into a form drop-def cannot
remove. Kill and collect read every use (`fanoutAll`), so no node a
dying definition still uses is removed.

A definition `x = t` whose term a step rewrites follows it: the step's
`e` replaces t, the patch moves the definition's edge to the
replacement, and the definition stays droppable. drop-def checks every
definition again on the structure at its time (`dropDefs`: atom of one
use, conjunct of one use); a definition the phase made not droppable
stays (`drop-pending` larger than `dropped`).

The set is closed after every change outside a speculation
(`Arena::settleDying`): a node that is still held but only by dying nodes
becomes dying, so its own argument edges leave the fanouts too, to any
depth; a dying node that a node not dying uses again (a hash-consing hit)
stops being dying, and its arguments count its edges again. The dropped
conjuncts are pinned: the root `and` uses them, and they stay dying while
they live. So the search sees the cone of the roots through nodes that
are not dying, and fanout 0 says a node is gone.

The gain is that view's: the trial dereference frees a node once its last
counted use goes (a freed dying node, a pinned conjunct, takes no use
from its arguments), and a step that uses a gone node again
(`Rewriter::shadowOver`) pays its cost; if the node is dying and not
pinned, its argument edges count again before the trial dereference, and
the arguments that were gone are paid too, to any depth. Freeing a set
and building it again cost the same. Without that charge the phase
cycled: a flatten freed a sum that only a dying definition still held,
and `add.extract` rebuilt it at no cost, until the fire limit
(`arena-drop-cycle.test`). The check mode recounts the potential over
the cones of the roots without entering dying nodes (`potentialOf`).

Counters (`rewrite.solve-eqs`): `drop-pending=` the definitions the
phase took as gone, `drop-size-fired=` its steps.

## Numeral folds and double negation

Code: `makeBvSliceDag` (`lib/Expr/ArenaBvRules.cpp`). Tests:
`test/Expr/arena-num-folds.test`, `test/Expr/arena-not-not.test`.

A substitution that makes the argument of a `bvnot`, `bvneg` or shift a
numeral would otherwise leave `bvnot #b1` or `bvshl #x01 #x09` in the
output. The DAG-aware set has these programs (the port set is
unchanged):

| label | root | programs | class | gate |
|---|---|---|---|---|
| `bv.not.num` | bvnot | 1: `-k - 1` mod 2^w | eval | never-raises |
| `bv.neg.num` | bvneg | 1: `-k` mod 2^w | eval | never-raises |
| `bv.shift.num` | bvshl, bvlshr, bvashr | 6: per operator an amount below w and one at least w (0, or the sign: a shift by w - 1) | eval | never-raises |
| `bv.neg.neg` | bvneg | 1: `bvneg(bvneg x) = x` | lin | never-raises |
| `bv.not.not` | bvnot | 1: `bvnot(bvnot x) = x` | lin | never-raises |
| `bv.cmp.num` | the eight orders | 16: two numerals | eval | never-raises |

The eval class of both checkers evaluates every bit-vector operator. lin
reads `bvneg`, and `bvnot x` as `-x - 1`, in both, so `bvnot(bvnot x)` is
`-(-x - 1) - 1 = x`. A Lean checker whose lin class does not read `bvnot`
decides `bv.not.not` only through its SAT fallback. The lit tests run the
Lean checker only with the feature `arena-lean`, so CI checks the step
with the Python checker of the same commit.

## Nested extensions

Code: `makeBvSliceDag` (`lib/Expr/ArenaBvRules.cpp`). Test:
`test/Expr/arena-ext-ext.test`.

`bv.ext.ext` (class `slice`, never-raises) reads an extension of an
extension as one extension of the innermost source:

- `zext(zext v) = zext v`;
- `sext(sext v) = sext v`;
- `sext(zext v) = zext v`, if the inner extension adds at least one bit
  (the sign bit read is then a zero; an extension by 0 bits is v).

`zext(sext v)` is no single extension and stays. The step makes one
extension for the one it replaces, over a node that exists: gain 0, or
the inner extension's width when it dies with the step. A shared inner
extension stays for its other users, and the rank component of the
potential admits the step, as for `bv.extract.extract`.

## Ite trees without the numeral

Code: `eqIteDistinctBuiltin` (`lib/Expr/ArenaBvRules.cpp`),
`Budgets::iteNodes`. Tests: `test/Expr/arena-ite-distinct.test`,
`sea-arena-dag-test` (`ite distinct`).

`bv.eq.ite-distinct` (class `bool`, never-raises): `t = v` or `v = t`,
t an ite tree and v a numeral, is false if every leaf of t is a numeral
other than v (mod 2^w). The conditions are not read. The result is a
constant, so the step adds no cost when t or its arms are shared; a
shared tree stays for its other users. `bv.eq.ite-const` decides one ite
and `cmp.ite-push` trees of at most 4 leaves; this rule has no such leaf
limit because it builds nothing. It is tried first at `=` (`before =
"cmp.ite-push"`): when it applies, no other rule of `=` is costed.

Negated forms need no rule of their own: `cmp.neq` makes `distinct` of
two arguments a negated equation first, and `bool.neg` folds the negated
constant. Order comparisons (`bvult` .. `bvsge`) of a tree of numerals
with a numeral are not covered.

The walk. It opens each ite node once, however many arms share it, and
stops at the first leaf that is not a numeral or is v. It is linear in
the nodes of the tree, and bounded by `iteNodes` (4096, untuned) distinct
ites; a tree over the bound is left alone and counted
(`RewriteStats::overBudget`; `over-budget=` in `sea-terms
--report-phases`, which counts every budget of the first size phase). No
summary is kept per node: a tree is walked again at every try of each of its
equations, and most walks end at an early leaf. Most equations have no ite
side; `RuleDef::argOps` lets the match drop them before the builtin runs.

The certificate is one step `t = v ~> false`, whatever the size of the tree.
The push check of the class `bool` ("cmp.ite-push") decides it: b is
the constant false, so each ite of t is split and every leaf's compare must
be decided false by two distinct numerals. The check is memoized per
node, at most `iteNodes` ites and as many leaves plus one, below its limit of
100000 calls. A step over a tree that holds v, or a leaf that is no
numeral, is rejected.

The Lean checker's class has the same procedure and decides the step,
except for some trees of 7 or more nested ites. Its elaborator lists the
current structure of the ites down to the depth of the class's decision
tree; when a leaf below that depth was rewritten, the class reads the
leaf's old form and, unless a linear form decides it, the step goes to
the SAT fallback, which proves it. In a query whose leaves are themselves
rewritten, every step can take this path. The fallback also reads the
conditions: a step can take seconds, and a few such steps can dominate the
check of a log. See "Open items".

## Performance notes

Choices that measurements decided:

- Matching is a few percent of a rewriter's time; the time is in making
  and looking up nodes, costing candidates and numerals. Hence no
  compiled patterns, the structural index (with a per-row hash so a patch
  is constant-time on wide users), word arithmetic for numerals of at
  most 64 bits, and rows given back by rejected speculations.
- Dry runs alone are about as fast as builds (lookups dominate both); the
  gain bound and the probe cache earn the rest.
- The DAG-aware policy runs the rules' analysis several times as often
  as the port (a rejected candidate is woken by every change below):
  idle tries are made cheap, not skipped ("Idle tries at equations").
- Quadratic paths removed on wide roots: `bool.and` / `bool.or` find x
  and not x with one hash set; waits filter wide nodes by a key
  ("Revisiting rejected candidates"); solve-eqs keeps its congruence signatures in a hash map and
  its admissibility test sorts nothing.
- Incremental size phases with carried waits and probes, plus one
  whole-cone check, replace whole-cone phases after every round.

## Open items

- Bit-vector identities that no class decides, so no rule makes them: a slice
  of `bvand`, `bvor` or `bvxor` with a numeral that is constant on the slice
  (slice reads the operator as one term); `x | ~x`, `x & ~x`, `x ^ ~x` (ac
  has the complement law for `and` and `or` only); `s * (t << a) = (s * t)
  << a` (no class reads `bvshl`); and a low slice of a sum or product as the
  sum or product of the low slices.
- Costs: adderCost (concat at w, leaves at 0, Booleans at 1, a `bvmul` by
  a numeral at w whatever its constant) and cmpCost are not tuned against
  a solver; the potential's components and their order are a first
  choice; the declared per-rule measure is unused.
- Per-candidate gain: steps whose collective effect frees a shared node,
  each of negative gain, beyond what `mffc.users` (sums only) and the two
  lookahead declarations reach; whole-query costing is not built.
- `mffc.users` costs every user's candidates once per group phase and
  walks the whole cone each phase (`proposeUsers`): propose only for the
  shared sums whose users the phase touched.
- Groups are pairs, greedy by gain, one batch per phase; no budget on the
  size of a speculative build (`fan`); `rejected` counts revisits.
- The schedule facts are declared, not checked; no lint compares normal
  forms under permuted free priorities.
- The probe cache invalidates on any patch in the user's cone.
- A dry run gives up on a term comparison that equal keys leave open.
- Ties: whether to make the walk the default.
- Root elimination: contextual substitution under `or`, `=>` and `ite`
  guards (the `subst` class is the base); a root `concat(a, b) = c`
  stays one const-term definition (a split would make the atoms
  constants); the trial estimate is not the default; one verification
  query whose CNF after z3's full pipeline grows under root elimination
  while the size after z3's preamble is the same (mechanism not found);
  every number and switch is untuned.
- The Lean checker reads the hypothesis's constant of a `subst` step by
  the view's handle of its class; when a step rebuilds a node congruent
  to one an earlier step proved `false`, the elaborator can make that node
  the handle of `false`'s class and the step goes to the SAT fallback
  (the Python class reads the class's constant and accepts). A fix belongs
  in the checker.
- The Lean elaborator's walk for the class `bool` (`walkBool`) opens the
  ites of a pushed equation only where its depth-bounded walk did not mark
  them before, so a deep ite tree with a rewritten leaf is not listed in
  full and its step goes to the SAT fallback ("Ite trees without the
  numeral"). The fix is in the elaborator, which is not trusted: walk the
  ites of the equation with a visited set of its own. No theorem changes.
- `bv.eq.linear` cancels by node identity only (`x * 3 = x + y` is not
  `x * 2 = y`); order comparisons with linear sides are not normalized.
- lin-eqs: the estimate misses some queries in both directions (diff
  against bal); the bal default is untuned.
- drop-def: the `true` conjuncts it leaves in the root `and` stay
  (removing them needs a `w` form that also drops them, a change of both
  checkers and the format); a node that stops being dying is not queued;
  a pinned conjunct used again stays dying (search only); `bv.eq.bool` is
  not retried in an incremental phase when a user is patched to `(= p
  true)` (the whole-cone phase catches it).
- The root is redefined in the log at every change of a conjunct (most
  of a full log of a query with a large root); `Arena::hashcons` runs on
  the whole arena per round.
- `range` has no lemma and no class; port fidelity left: `cmp.cancel`'s
  leaf reduction, `LinearForms`' reading of an ite whose arms share a
  constant, and the pointer views.
- The leaf index could fold into the structural index.
- Lazy use lists and an import without origins are options left for
  memory or import time.
