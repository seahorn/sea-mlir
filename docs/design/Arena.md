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
| flags | u8 | killed, tentative, wide numeral, pending (during a replace), root |
| sort | u32 | `Sort`: 0 = Bool, w = bv(w), other, unknown |
| param | u64 | operator parameter (below) |
| argBegin, arity | u32 | the arguments: a slice of the edge pool |
| fanout | u32 | uses: argument edges of live nodes plus root slots |
| orderKey | u32 | explicit order key (below) |
| hash | u32 | structural hash, cached |
| firstUse | u32 | head of the node's use list |

The edge pool has one row per argument slot: target, user, and the next and
previous edge in the target's use list. The use lists are intrusive and
doubly linked, so there is no allocation per node, removing an edge takes
constant time and iterating the users of a node takes time proportional to
its fanout. A patch rewrites the edge's target in place and moves the edge
to the new target's list.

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
| `mk(op, sort, param, args)` | `d` | the live node of that structure, else a new one; no step on a hit |
| `replace(a, b, Reason)` | `e` | the fact a = b; every use of a (edges and root slots) moves to b |
| `kill(n)` | `x` | n leaves the arena; requires fanout 0 |

`collect(n)` kills n and then every argument whose fanout drops to 0 (the
nodes only n used), one `x` each.

`mk` does not normalize. It checks the arity, that the arguments are live,
and that the argument sorts fit the operator (an argument of unknown sort
passes). A smart constructor is a rule with its own `e`.

`replace` takes a `Reason`: a `Rule` (an explicit wrapper of a rule name,
an untrusted label) and the facts it rests on (hints: ids of earlier `e`
steps). `Reason` has no default constructor, and `Rule` is not implicitly
constructible from a string. `replace(a, b)`, `replace(a, b, {})` and
`replace(a, b, "name")` do not compile; static assertions in
`unittests/Arena/ArenaTest.cpp` check this.

`replace` requires a != b, both live, equal sorts where both are known,
and no open speculation. It also requires that b does not contain a. The
check of that walks b's cone, so it runs only under `setParanoid(true)`.
The other preconditions are always checked. A violation stops the process
with `error: [arena.<kind>]`.

After `replace`, a stays live with fanout 0. It is still in the hash table,
so a later `mk` of its structure returns it. The caller decides when to
`collect` it.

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

Patching can make a user u structurally equal to a live node v. The
structural hashing invariant (no two live nodes are equal) then requires
the arena to merge them:

1. `replace` takes every user of a out of the hash table and queues it
   (FIFO, in use-list order), then moves the edges.
2. For each queued node u in order: rehash it. If no live node has u's new
   structure, put u back in the table. Otherwise, with v that node, move
   u's uses to v, which queues u's users the same way, and kill u.
3. A queued node is out of the table, so nothing merges into it until it
   is processed. A node is queued at most once per round, and a killed
   node has no uses left, so it is never visited again.

The survivor is the node that was already in the table (v). It keeps its
id and its order key.

Logging decision for cascading merges: a merge emits one `x` for the
absorbed node and no `e`. The equality u = v follows by congruence: u's
`d` arguments are equal to its current ones by the invariant, and those are
v's. A cascade of k merges is k `x` steps. With hints, the checker never
needs these equalities as explicit facts. It needs them only to bind the
output query at `q`, and closure gives them there. If P2 wants explicit
steps (a `cong` record per merge) for a simpler checker or for P5's
elaborated log, the place to emit them is the merge branch of
`Arena::replace`.

`x` means "this node is not used as an argument from now on". It does not
retract facts: a killed node stays a member of its union-find class, so
`q` may name a node that was killed later (the root at import of a replaced
root).

The merge makes no cycle. A merge of u into v needs v's arguments to be
u's arguments; if v depended on u, an argument of u would depend on u. A
`replace` keeps the graph acyclic when b does not contain a (the
precondition).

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
only the candidate (`notrace` test). This avoids the problem z3's size
guard had with recycled ids.

A merge keeps the survivor's key. P3 must pick its AC order on these keys.
They follow the import order, not Expr creation order, so P3's output
differs from BvRules' by AC order. The head-to-head compares outputs
modulo AC order, as planned.

### Hashing policy

Structural hashing is always on for live nodes. The key is (op, sort,
param, wide-numeral flag, argument ids in order). The sort is left out for
`Atom` and `Opaque`: their leaf or operator key fixes it, and the bridge
may resolve it later (`setSort`) without moving the node in the table.
The table uses open addressing with linear probing and tombstones, and
grows at half load.

Killed and tentative nodes follow these rules:

- A killed node leaves the table, so a later `mk` of its structure makes a
  new node.
- A tentative node is in the table, so candidates of one speculation share
  structure. A rejected candidate is killed, so it is never found again.
- A pre-existing node that a candidate hits keeps its key and is not
  touched by the reject.

### Speculation

`Arena::Speculation` is an RAII scope. One is open at a time.

- Inside it, `mk` makes tentative nodes. A tentative node cannot be a root
  and cannot be used outside the scope, and `replace` is refused.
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

Import memoizes per `ENode`, so Expr sharing becomes arena sharing. It
walks with an explicit stack. Dispatch is on `Operator::getFamilyId()` and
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
  records the result.

Import asks only when a parent's sort depends on it, for example a concat
of selects. A known operator whose sort still cannot be inferred is
imported as `Opaque`. An ill-sorted Expr input that the sort check of `mk`
rejects stops the process (`arena.sort`). The VC's own type check
(`--vc-typecheck`) is where such input is diagnosed; the arena does not
repair it.

Export rebuilds bottom-up from the roots with one memo per call. A node
with an origin is its origin when its exported arguments are the origin's
arguments; no dirty bit is kept. Otherwise export builds it with the
factory. An untouched arena therefore exports the identical Expr without
making a node (`roundtrip` test: `rebuilt == 0`). `exportRoots()` logs
`q`.

An import after a replace can meet a patched node. The memo still answers
with the node an Expr was imported to: equal by the log, but possibly no
longer of that structure. A new Expr of the patched structure becomes the
node's origin.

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
{"t":"q","in":[4,8],"out":[13,8]}
```

Node ids and fact ids are separate counters. The fields are:

- `sort` is `bool`, `bv<w>`, `other` or `?` (unknown when defined; the
  `Opaque` node's operator and arguments determine it);
- an atom's `text` is a constant's name, otherwise the printed leaf;
- `zero_extend` / `sign_extend` carry the target sort, not the number of
  added bits;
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
- **`replace` leaves a live (P3).** A later `mk` of a's structure finds a.
  A rewriter should `collect(a)` right after the replace, or re-queue a's
  structure. P3 decides the worklist discipline.
- **A merge can resurrect a dead node.** A user may merge into a node of
  fanout 0, for example a after its own replace. The result is correct
  (equal by the log), and the rewriter must revisit that node.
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
