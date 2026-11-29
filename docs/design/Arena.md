# Arena rewriter: notes

Status: experiment. This page records the questions of each stage of an
arena-based bit-vector rewriter and their answers, starting with the
baseline it is compared to.

## Arena core

Code: `include/sea/Expr/Arena/` (`Arena.hh` core, `ArenaLog.hh` log,
`ExprBridge.hh` import and export), `lib/Expr/Arena.cpp`,
`lib/Expr/ArenaBridge.cpp`. Tests: `unittests/Arena` (`sea-arena-test`,
`test/Expr/arena.test`). Nothing in sea-vc uses it yet.

The arena is a mutable, transient term DAG. A client imports a query from
Expr, rewrites it in place through three logged primitives and exports the
result. The log is a certificate: a checker that knows neither the arena
nor its rules replays it against the input and output queries.

### Data layout

Nodes are rows of a struct-of-arrays table, indexed by `NodeId` (u32).
Ids are never reused. A killed node stays in the table as a tombstone, so an
id names one term for the life of the arena and of its log.

| column | type | content |
|---|---|---|
| op | u8 | `arena::Op` |
| flags | u8 | killed, tentative, wide numeral, root |
| sort | u32 | `Sort`: 0 = Bool, w = bv(w), other, unknown |
| param | u64 | operator parameter (below) |
| argBegin, arity | u32 | the arguments: a slice of the edge pool |
| fanout | u32 | uses: argument edges of live nodes plus root slots |
| orderKey | u32 | explicit order key (below) |
| rank | u32 | above every argument's rank (cycle guard, below) |
| firstUse | u32 | head of the node's use list |

The edge pool has one row per argument slot: target, user, and the next and
previous edge in the target's use list. The use lists are intrusive and
doubly linked, so there is no allocation per node, removing an edge takes
constant time and iterating the users of a node takes time proportional to
its fanout. A patch rewrites the edge's target in place and moves the edge
to the new target's list.

Roots are slots of a vector. A side map from a node to the root slots that
hold it lets a redirect move exactly those slots (no scan of all roots).

The parameter depends on the operator:

- `Extract`: `hi << 32 | lo`;
- `ZExt`, `SExt`: none (the target width is the node's sort);
- `Num`: the value, inline when it is non-negative and fits in 64 bits,
  otherwise an index into a side table of interned wide values (equal values
  share an index, so equal numerals have equal parameters);
- `Atom`, `Opaque`: a key into the client's table of leaves or of foreign
  operators.

A numeral keeps its value as Expr wrote it, without reduction modulo 2^w.
Expr distinguishes `-1 : bv8` from `255 : bv8`, and the round trip must too.
The value of a numeral is v mod 2^w.

Operators: the leaves `Atom`, `Num`, `True`, `False`; `Opaque`; the
Boolean `not and or xor => iff ite = distinct`; the bit-vector `bvnot bvneg
bvadd bvsub bvmul bvand bvor bvxor bvudiv bvsdiv bvurem bvsrem bvsmod bvshl
bvlshr bvashr concat extract zero_extend sign_extend` and the eight
comparisons. `and or xor bvadd bvmul bvand bvor bvxor` are n-ary and marked
AC (`opInfo(op).ac`), but the arena does not sort their arguments: ordering
is a rule.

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

`collect(n)` kills n and then every argument whose fanout drops to 0 (the
nodes only n used), one `x` each.

`mk` does not normalize. It checks the arity, that the arguments are live,
the sort of a leaf and an extract's bounds. Under `setParanoid(true)` it also
checks that the argument sorts fit the operator (an argument of unknown sort
passes). A smart constructor is a rule with its own `e`. The liveness check
stays on in every mode: a dead argument would corrupt the use lists. The
sort checks cost about 3% of an import and are a caller's bug, not an input
error, except for ill-sorted Expr input (see "Import and export").

`replace` takes a `Reason`: a `Rule` (an explicit wrapper of a rule name,
an untrusted label) and the facts it rests on (hints: ids of earlier `e`
steps). `Reason` has no default constructor, and `Rule` is not implicitly
constructible from a string. `replace(a, b)`, `replace(a, b, {})` and
`replace(a, b, "name")` do not compile; static assertions in
`unittests/Arena/ArenaTest.cpp` check this.

`replace` requires a != b, both live, equal sorts where both are known,
hints that name earlier facts (`arena.hint`), and no open speculation. If
one side's sort is unknown (an `Opaque` node), it takes the other's. It
also requires that b does not contain a; the check is always on:

- Every node has a rank: 0 for a leaf, 1 + the largest argument rank at
  `mk`. A patch that gives a user an argument of rank >= its own raises the
  user, and its users in turn; ranks are never lowered. So rank(user) >
  rank(argument) on every edge, and after patches a rank is an upper bound
  of the node's depth.
- b contains a only if rank(b) > rank(a). If rank(b) <= rank(a), the check
  is O(1). Otherwise it walks b's cone, pruning every node of rank <=
  rank(a): the new part of b above a's level, not its shared base.
- Under `setParanoid(true)` a full walk of b's cone cross-checks it.

A violation stops the process with `error: [arena.<kind>]`. Without the
guard, `replace(b, b & b)` would make a cycle, and export (and the rank
update) would not end. The rank column is one u32 per node; P4's "level"
can start from it.

After `replace`, a stays live with fanout 0 and forwards to b: `find(a)`
follows the forwards of replaces and merges to the node a stands for now
(none if the chain ends at a killed node). `mkShared` of a's structure can
still return a. The caller decides when to `collect` it.

### Patch invariant and merges

A patch is the move of one edge, or one root slot, from a to b inside
`replace`. Patches emit no step.

Invariant: for every live node n and argument slot i, the current target
of the slot is equal to its target when n was defined, by the `e` facts of
the log and congruence. Every root slot is likewise equal to the node it
held when it was added.

A patch keeps the invariant because it moves an edge from a to b right
after the fact a = b. A checker that keeps a union-find over the `e` facts
and closes it under congruence (as a DRUP checker derives units) derives
every equality the arena relies on without a step for it. Each `d` node is
immutable in the checker: its arguments are the ones the `d` step names.

Patching can make a user u structurally equal to a live node v. The arena
leaves both: there is no structural table to keep consistent, and `replace`
does no cascade. `hashcons()` merges them when a client wants it.

### Hash-consing

Hash-consing is a separate pass over the arena, not part of `mk`, import or
`replace`. `hashcons()` computes the classes of congruence of the live
graph and merges every class into one node:

1. A post-order walk of the live nodes (arguments first; the outer loop
   visits nodes by order key, arguments left to right) gives each node a
   class: that of the first node with its operator, sort, parameter and
   argument classes, else a new one. Class ids grow along edges, so one
   pass is the fixpoint that a worklist of rehashed users would reach.
2. Per class the survivor is a member that no replace forwarded, else any
   member; among those, the smallest order key. A replaced node is not
   revived when a new node of its old structure shows up.
3. Every other member is absorbed: its uses (edges and root slots) move to
   the survivor, it forwards to the survivor (unless a replace forwarded
   it already), and it is killed with one `x`. The `x` step names
   the survivor (`into`); the steps come in class order, arguments' classes
   first, though with `into` a checker does not depend on that order.

It returns the number of absorbed nodes. An import of hash-consed Expr
gives one arena node per Expr node and no two of one structure, so
`hashcons()` right after an import absorbs nothing: a check
(`hashcons` test). Rules that rely on "equal terms are one node" run after
a pass.

Logging decision for merges: a merge emits one `x` for the absorbed node,
naming the survivor (`"into"`), and no `e`. The equality u = v follows by congruence: u's `d` arguments
are equal to its current ones by the invariant, and those are v's. With
hints, the checker never needs these equalities as explicit facts. It
needs them only to bind the output query at `q`, and closure gives them
there. If P2 wants explicit steps (a `cong` record per merge), the place to
emit them is the absorb loop of `Arena::hashcons`.

`x` means "this node is not used as an argument from now on". It does not
retract facts: a killed node stays a member of its union-find class, so
`q` may name a node that was killed later (the root at import of a replaced
root).

A merge makes no cycle: congruent nodes have the same argument classes,
and class ids grow along edges.

`mkShared` is the find-or-make mode for rules that want reuse. It needs no
index for a node with arguments: it scans the users of the argument of
least fanout and returns the match with the smallest order key. Leaves
have no argument to search from; they use an index of leaves that the
first `mkShared` of a leaf builds (one scan) and that `mk` keeps up to date
from then on. Until then, `mk` hashes nothing. `mkBool` is shared.
Import uses `mk` only.

### Order keys

Rules need a deterministic total order of nodes, for example to sort AC
arguments. BvRules orders by Expr creation ids (`BvRules.hh`, "Term
order"). The arena keeps an explicit order key per node instead:

- imported nodes: post-order of the import (roots in order, arguments left
  to right): a function of the input DAG;
- nodes made outside a speculation: the next key at `mk`;
- nodes made inside a speculation: no key (`kNoKey`) until commit, which
  gives keys in post-order from the commit roots, arguments left to right.

Keys are never reused. A rejected speculation leaves gaps in the key
sequence but does not change the relative order of any two surviving
nodes. Assigning keys at commit, not at `mk`, makes them independent of the
order in which a heuristic explored candidates, and of candidates it
dropped. A run that explores a candidate's parts in a different order and
tries extra nodes ends with the same order of keys as a run that builds
only the candidate (`notrace` test). [HYP] This avoids a problem seen
with z3's size guard, whose node ids are recycled (LIFO): a rejected
candidate's freed ids were reused by later nodes and perturbed the order
that ties were broken by.

Keys are a total order, not a topological one after a `replace`: a
user made early can take an argument made later (b). Clients that need an
order iterate by key (`orderKey`), not by id, and walk the edges when they
need arguments first (as `hashcons` does). Ids follow creation, including
the creation order of candidates inside a speculation.

A merge keeps the survivor's key. P3 must pick its AC order on these keys.
They follow the import order, not Expr creation order, so P3's output
differs from BvRules' by AC order. The head-to-head compares outputs
modulo AC order, as planned.

### Structure keys

The structure of a node, for `hashcons` and `mkShared`, is (op, sort,
param, wide-numeral flag, argument ids in order). The sort is left out for
`Atom` and `Opaque`: their leaf or operator key fixes it, and the bridge
may resolve it later (`setSort`); a survivor of unknown sort takes a known
one from an absorbed member.

Killed and tentative nodes:

- A killed node is never found again (`mkShared` follows its forward, if
  any, to the node that replaced it).
- `mkShared` inside a speculation finds tentative nodes of that
  speculation and nodes that existed before it; a rejected candidate is
  killed, so it is never found again.
- A pre-existing node that a candidate reuses keeps its key and is not
  touched by the reject.

### Speculation

`Arena::Speculation` is an RAII scope. One is open at a time.

- Inside it, `mk` makes tentative nodes. A tentative node cannot be a root,
  cannot be used outside the scope and cannot be exported
  (`arena.export-tentative`: speculation never touches `ExprFactory`).
  `replace`, `hashcons` and import are refused, and so are `kill` and
  `collect` of a node that existed before the scope
  (`arena.kill-in-speculation`; `collect` of a candidate collects only
  tentative arguments). A pre-existing node therefore leaves a speculation
  exactly as it entered, which is what makes a reject traceless. P4 has no
  known need to delete pre-existing nodes inside a speculation; a commit
  followed by `collect` does it.
- `commit(roots)` keeps the tentative nodes reachable from the roots (keys
  as above) and kills the others.
- `reject()`, or the destructor without a commit, kills every tentative
  node, users first.

A replace is a commit followed by `replace(a, candidate, why)`.
Speculative steps are logged: a rejected candidate shows as `d` steps
followed by `x` steps. Trimming them is P5's backward pass.

### Import and export

`ExprBridge` is the only arena code that sees Expr. Export is the only code
that makes Expr nodes.

Import memoizes per `ENode`, so Expr sharing becomes arena sharing. The
memo is keyed by the `ENode` id (factory-local, never reused) in pages of
4096 entries allocated on first use, so no entry names another Expr and no
hash table is probed. It walks with an explicit stack of small frames; the
ids of imported children go to one shared stack. `ExprBridge::reserve(nodes,
edges)` takes a size hint from a caller that knows the query's size. Dispatch is on `Operator::getFamilyId()` and
the family's kind field (`BoolOp`, `CompareOp`, `BindOp`, `BvOp`):

- the operators above map to their arena node. Extract bounds and extension
  widths become parameters, and the `UINT` / `BVSORT` children are not
  imported;
- `BIND(MPZ, BVSORT)` becomes `Num`;
- leaves become `Atom`, keyed by the `ENode` (pointer identity is
  structural identity under hash-consing): arity-0 nodes other than
  true / false, constants `FAPP(FDECL)`, `FDECL`s, nodes of mutable
  operators;
- everything else becomes `Opaque`, keyed by its `Operator` (by
  `Operator::operator==`, the unique table's equality), with its children
  imported. So do known operators of an unexpected shape (an arity outside
  the range, an extract without `UINT` bounds), counted in
  `BridgeStats::fallback`.

Sorts:

- a mapped operator's sort comes from its arguments;
- an `Atom`'s comes from the constant's declared sort;
- an `Opaque` node's sort is unknown until something needs it. The bridge
  then runs the type checker on the node's origin (`resolveSort`) and
  records the result (`setSort`).

`setSort` is not logged: the sort of an `Opaque` or `Atom` node is a
function of its operator or leaf and its arguments, and the `d` step says
`?`; the checker reads sorts from the dumps. It is checked instead: a node
equals every node on its forward chain, so `setSort` sets the unknown sorts
along the chain and stops the process (`arena.sort`) at a known one that
differs. With `replace` adopting a known sort, a node and its replacement
cannot end with two sorts, whichever side is resolved first.

Import asks only when a parent's sort depends on it, for example a concat
of selects. A known operator whose sort still cannot be inferred is
imported as `Opaque`. An ill-sorted Expr input stops the process (`arena.sort`)
only under `setParanoid(true)`; otherwise it is imported as it is. The VC's own type check
(`--vc-typecheck`) is where such input is diagnosed; the arena does not
repair it.

Export rebuilds bottom-up from the roots. Its memo (by node id) lives
across calls until an edge is patched (`Arena::epoch`, bumped by `replace`
and `hashcons` merges; `mk` and `kill` leave the cones of live nodes as
they are), so exporting nodes one at a time costs each cone once. A node
with an origin is its origin when its exported arguments are the origin's
arguments; no dirty bit is kept. Otherwise export builds it with the
factory. An untouched arena therefore exports the identical Expr without
making a node (`roundtrip` test: `rebuilt == 0`). `exportRoots()` logs
`q`.

An import after a mutation meets the memo of earlier imports. A memo hit
answers with what the node stands for now, `Arena::find` of it: followed
through the forwards of replaces and `hashcons` merges. Both are facts of
the log (an `e` step, congruence), so linking a new parent to the
replacement is sound, and the import does not undo a rewrite for that
parent. A chain that ends at a killed node (`kill`, `collect` without a
replace) is a miss: the Expr is imported again as a fresh node, equal to
the killed one by congruence (`memo` test). The memo then names the new
node.

### What leaked from Expr

- **Operator identity.** `Operator` has a family id and a per-family kind
  field, and no global operator enum. The dispatch is a two-level switch,
  and foreign operators are interned by virtual `operator==` / `hash()`.
  The arena itself has no Expr types; `Opaque` and `Atom` carry client
  keys.
- **Numeral spelling.** Values as written (`-1` vs `255`), so the arena
  stores the exact mpz and the checker reduces.
- **Parameters as children.** Extract bounds and extension widths are Expr
  children (`UINT`, `BVSORT`) and are mapped to parameters on import and
  back on export.
- **`Eq` vs `Iff`, `xor` arity.** Expr keeps them apart, so the arena does
  too. Log names follow SMT-LIB where there is one (`iff` is not one).
- **Sorts of foreign operators.** Only the type checker knows them, hence
  the lazy `resolveSort`.
- **The GMP wrapper.** `expr::mpz_class` (`ExprGmp.hh`) is used for wide
  numerals; it is a GMP wrapper, not Expr proper.

### Log format

JSON lines, written as the arena mutates (`ArenaLog.hh`; conventions of the
SeaM trail: a `"t"` tag, `llvm::json::OStream`). The trail format itself is
unchanged.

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

Node ids and fact ids are separate counters. The fields are:

- `sort` is `bool`, `bv<w>`, `other` or `?` (unknown when defined; the
  `Opaque` node's operator and arguments determine it);
- an atom's `text` is a constant's name, otherwise the printed leaf;
- `zero_extend` / `sign_extend` carry the target sort, not the number of
  added bits;
- `x` without `into` is a kill of an unused node; `x` with `into` is a
  merge (`hashcons`): the node is used, its uses move to the live node
  `into`, and the two are equal by congruence. Naming the survivor makes
  the check of a merge independent of the order of the `x` steps: the
  checker checks that both are live and congruent and moves the uses,
  with no search for a node of the same current structure;
- `q.in` lists the roots as imported and `q.out` the roots now.

Logging off costs one pointer test per primitive.

### Cost

Measured with `sea-arena-test bench N`: a synthetic DAG of byte reassembly,
sums, ite and selects. Release build, median of 5, on a shared machine, so
the times are rough. "walk" is `dagSize` (one Expr DAG traversal with mark
bits) for scale. "logged" is import plus export with the log on, written
to a null stream.

| Expr nodes | arena nodes | walk ms | import ms | export ms | logged ms |
|---|---|---|---|---|---|
| 804 | 749 | 0.08 | 0.60 | 0.07 | 1.9 |
| 30.8k | 30.7k | 5.4 | 29 | 5.1 | 85 |
| 319k | 318k | 72 | 220 | 48 | 482 |
| 1.28M | 1.27M | 297 | 977 | 195 | 1961 |

- Import is about 0.7 µs per node, 3-6 times a bare DAG walk. A profile
  shows the memo (DenseMap per `ENode`), the import frames, the hash table,
  and vector growth (page faults, memmove). It has no reserve hint yet.
- Export of an untouched arena is about one walk: every node is its origin.
- The log roughly doubles import plus export, all of it JSON formatting.
  It grows linearly.
- The unit-test terms (tens of nodes) take microseconds.
- Whether import plus export stays under the baseline's whole pass is P0's
  and P3's comparison.

### Open questions for P2 and P3

- **Binding to the dumps (P2).**
  - An atom's `text` is Expr's printing of the name. Whether it matches
    the `--smt2` dump's symbol after the printer's quoting is not checked.
  - `Opaque` names are Expr operator names (`select`, `store`), not
    SMT-LIB in every case.
  - The checker needs a mapping table for both.
- **Explicit congruence (P2 / P5).** Merges and patches emit nothing. If
  the forward checker should not run congruence closure, add a `cong`
  record per merge (see "Patch invariant").
- **`replace` leaves a live (P3).** A later `mkShared` of a's structure
  finds a. A rewriter should `collect(a)` right after the replace, or
  re-queue a's structure. P3 decides the worklist discipline.
- **When to run `hashcons` (P3).** After a batch of replaces, before rules
  that rely on one node per structure. Its cost is a walk of the live graph
  plus a temporary table; whether to run it once per round or keep a
  structural index between rounds is P3's measurement.
- **No compaction.** Killed rows and their edge slots stay. A long rewrite
  with many candidates grows the table. A compaction that renumbers would
  break the log's single-assignment ids unless it writes a renaming step.
- **AC order and P3's parity.** Keys follow the import post-order, so
  sorted AC arguments differ from BvRules' order. Registered object bases
  (BvRules sorts them first in a sum) have no arena counterpart yet.
  P3 needs a client-supplied "base" flag, or it compares modulo that order.
- **Sorts of foreign operators.** `resolveSort` builds one `TypeChecker`
  per bridge, and it is used only when needed. On SeaM queries with many
  selects under concats its cost is unmeasured.
- **Import cost.** A size hint (reserve) and a cheaper memo (a mark bit on
  `ENode`, as `ScopedMarks` does) are the obvious next steps if P3's
  end-to-end ratio needs them.
- **Heuristic view (P4).** Read-only accessors exist: `op`, `args`,
  `users`, `fanout`, `orderKey`, `sort`. MFFC and level are not computed
  yet.
