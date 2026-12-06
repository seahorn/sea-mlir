# Arena rewriter: notes

Status: experiment. This page records the questions of each stage of an
arena-based bit-vector rewriter and their answers, starting with the
baseline it is compared to.

## P0: baseline

The arena rewriter is to be compared with the current rewriter on the same
input. The first slice to port is the pure bit-vector part of `--simplify`:
the rules of `include/sea/Expr/BvRules.hh` (extract / concat / extensions,
AC order, linear equalities, Boolean ite / and / or / impl) and the
flatten / fold / sort half of SeaM's `add`, run at the place of
`--vc-canonical-sums`, the last encoding step of the query.

### The driver

`include/sea/Expr/RewriteBench.hh` runs a fresh `SeaMRewriter` with the
options SeaOpSem uses for `--simplify` without `--seam` (no memory rules,
no premise, no `cmp.congruence`), `reps` times, each with a new rewriter
and cache, and reports:

- wall time of `simplify()` per run (median, min, max, first);
- the counters of the first run: rule calls, firings, cache hits and
  inserts, cache entries, nodes the factory made, the per-rule counts;
- distinct nodes per operator before and after, and the sum of arities
  (`edges`: flattening a shared sum grows it, not the node count);
- `fixpoint-fired`: the firings of another fresh rewriter on the output
  (0: the output is a normal form);
- `deterministic`: every run returned the same node (the factory keeps the
  first run's nodes and their ids, so later runs may differ);
- the process's peak RSS (whole process; not the rewriter's own).

Two front ends:

- `sea-vc --x-rewrite-bench=N` (hidden) runs it on the query right before
  `--vc-canonical-sums`, in the process that built it, and prints
  `rwbench.*` lines; the query is not changed (the SMT-LIB is the same,
  `test/VC/rewrite-bench.mlir`). Its time is part of `vc-time` (in no lap
  unless `--vc-canonical-sums` is on, then in that lap); its nodes count
  toward `--max-nodes` / `--max-rss` and the `nodes-made` of the solve log.
  `rwbench.bases` counts the registered objects and how many of their
  terms the query still holds.
- `sea-rewrite-bench` (not installed) runs it on scaled synthetic families
  built in the process, or on an SMT-LIB file.

The in-process hook is the measurement; the file path is not faithful.
BvRules orders AC operands by node id, which is creation order: a query
read back from `--smt2` has the ids of z3's conversion and its structure
(z3 prints n-ary `concat` as nested binary ones). On
`stellar/comm-full-K2`, whose boundary query is a normal form in the
process (0 firings), the same query read back from `--smt2` fires 124
rules (80 `bv.concat.flatten`, 43 `bool.and` / `bool.or` reorderings, one
`bv.eq.order`) and loses 77 nodes.

The synthetic families of `unittests/ExprRewriter` (fig. 7.1) are
read-over-write chains: with the memory rules off nothing fires on them,
so the driver has its own families (`sea-rewrite-bench --agent`).

The rules a run counts are those of the rewriter at this point, not only
BvRules: SeaM's `eq`, `ite`, `neg`, `add` and `sub` rules run first for
their operators also without memory rules (`SeaMRewriteConfig::doRewrite`),
so `cmp.*`, `ite.*`, `add.normalize` and the `decide.*` counters appear.
`decide.pairs` and `decide.memo-hits` count compare decisions, not
rewrites.

### Answers in short

- Input sizes: boundary queries of 850 (default) to 1.4k
  (`--seam-simplify=0`) nodes at the median, 13k-23k at p90, up to 4.8M;
  16 queries over 1M nodes (13 in the default mode).
- The largest measured query is firedancer `h2fc-rx-data-reach6` (default):
  4.82M nodes, 4.47M nodes made, 23.4 s per bench run.
- Criterion 4 is measurable on the large queries (79 over 100 ms, 31
  over 1 s with `--seam-simplify=0`; 5-20% run-to-run spread) and on the
  synthetic families at N >= 10^5; the median query (5 ms) is too small to
  compare except in aggregate. Not the stop case.
- `--seam-simplify=0` turns off the BvRules and, with them, fold-top-eqs;
  the query is partly normalized by SeaM, and larger.
- The steps after the final simplify add un-normalized terms: mostly the
  Ackermann constraints, then the model-trail substitution of fold-top-eqs.
- Observation markers never reach the slot; registered bases reach it only
  without fold-top-eqs.
- Repeated fresh runs agree on 1639 of 1640 query-mode pairs; on firedancer
  `txn-pf-v1-writes` (`--seam-simplify=0`) runs 2..5 return a different
  normal form from run 1, the same in every process: the result depends on
  the factory's node ids, so outputs are compared up to the rules, not node
  for node.
- Matching (dispatch plus `isOpX` tests) is 3-9% of the rewriter's time;
  the time is in SeaM's pointer decisions, hash-consing, the rewrite cache
  and `mpz_class` numerals.

### Inputs

- Corpus: every job of the five public bench suites (crafted, vcc,
  stellar, firedancer, nki), with the manifest's arguments, `--vcgen-only
  --x-rewrite-bench=5 --seam-stats`, in two modes: default, and
  `--seam-simplify=0`. Measured: 828 of the 843 jobs in both modes (831 in
  the default mode). Missing: 13 firedancer `h2fc-*` jobs (five
  `h2fc-blowup-*`, eight `h2fc-rx-data-*`; seven of the latter in the
  default mode), which stop on the sweep's `--mem-limit=8` (status 3) in
  the ackermann phase before the slot, and do not finish in 300 s without
  the limit (checked for the five `h2fc-blowup-*`); and two nki
  `gather-hw-N512D64K256` jobs that time out (300 s) with
  `--seam-simplify=0`.
- Scaled synthetic families: `sea-rewrite-bench --family=<f> --scale=N`.

Timings are wall time on a shared 48-core machine with other jobs running
(two sweep processes at a time); `rwbench.seconds` is the median of 5 runs.

### Input sizes

Distinct nodes of the boundary query (the rewriter's input):

| mode | < 1k | 1k-10k | 10k-100k | 100k-1M | >= 1M | p50 | p90 | max |
|---|---|---|---|---|---|---|---|---|
| `--seam-simplify=0` | 348 | 343 | 100 | 21 | 16 | 1.4k | 23.0k | 3.44M |
| default | 457 | 273 | 73 | 15 | 13 | 850 | 13.3k | 4.82M |

Half the queries have under 1.4k nodes (850 in the default mode). The few jobs over 100k nodes
(stellar `scope-*-K3/K4`, vcc `hash_table_eq`, firedancer `frag-*` and
`txn-*`, nki `sweep-*` and `gather-*` at the larger sizes) hold
92% (`--seam-simplify=0`) and 95% (default) of the summed rewrite time.

### Rewrite time

| mode | jobs | p50 | p90 | max | sum | sum of VC time | pass / VC p50 | p90 | >= 10 ms | >= 100 ms | >= 1 s |
|---|---|---|---|---|---|---|---|---|---|---|---|
| `--seam-simplify=0` | 828 | 4.8 ms | 95 ms | 20.1 s | 203 s | 561 s | 0.123 | 0.331 | 288 | 79 | 31 |
| default | 831 | 1.5 ms | 39 ms | 24.3 s | 187 s | 888 s | 0.039 | 0.127 | 181 | 50 | 15 |

VC time is the sum of sea-vc's VC laps, without the measurement. In the
default mode the query is a normal form at `simplify-query`; what fires at
the slot was added after it (section below).

Per family (sum of the medians):

| family | jobs | nodes p50 | nodes max | sum `--seam-simplify=0` | sum default | VC time sum (default) |
|---|---|---|---|---|---|---|
| crafted | 20 | 3.3k | 5.9k | 0.65 s | 0.00 s | 1 s |
| vcc | 228 | 886 | 210.7k | 2.79 s | 1.62 s | 19 s |
| stellar | 119 | 2.8k | 1.32M | 21.51 s | 3.12 s | 131 s |
| firedancer | 107 | 7.3k | 3.44M | 153.98 s | 177.42 s | 555 s |
| nki | 354 | 973 | 2.41M | 24.09 s | 4.50 s | 182 s |

Jobs, nodes and the `--seam-simplify=0` sum are of the jobs measured in
that mode; the default column also holds `h2fc-rx-data-reach6` and the two
nki `gather-hw-N512D64K256` jobs (108 and 356 jobs).

Synthetic families (median of 5; `edges` = sum of arities):

| family | N | nodes before | edges before -> after | rule calls | fired | seconds |
|---|---|---|---|---|---|---|
| sum-chain | 100 | 805 | 1.1k -> 6.1k | 201 | 100 | 0.007 |
| sum-chain | 400 | 3.2k | 4.4k -> 84.2k | 801 | 400 | 0.094 |
| sum-chain | 1600 | 12.8k | 17.6k -> 1.30M | 3.2k | 1.6k | 0.828 |
| sum-chain | 3200 | 25.6k | 35.2k -> 5.15M | 6.4k | 3.2k | 3.208 |
| sum-dag | 1000 | 5.5k | 9.1k -> 12.2k | 2.9k | 929 | 0.027 |
| sum-dag | 10000 | 52.6k | 87.4k -> 124.0k | 27.8k | 8.6k | 0.232 |
| sum-dag | 100000 | 514.6k | 854.0k -> 1.27M | 268.3k | 84.5k | 1.983 |
| bytes | 1000 | 20.8k | 50.0k -> 28.5k | 28.3k | 9.3k | 0.066 |
| bytes | 10000 | 200.8k | 491.0k -> 280.5k | 280.3k | 90.3k | 0.484 |
| bytes | 100000 | 2.00M | 4.90M -> 2.80M | 2.80M | 900.3k | 5.695 |
| bool | 1000 | 18.0k | 38.0k -> 24.0k | 21.0k | 11.0k | 0.053 |
| bool | 10000 | 180.0k | 380.0k -> 240.0k | 210.0k | 110.0k | 0.438 |
| bool | 100000 | 1.80M | 3.80M -> 2.40M | 2.10M | 1.10M | 4.593 |
| ac | 1000 | 12.0k | 24.0k -> 20.0k | 9.0k | 7.0k | 0.035 |
| ac | 10000 | 120.0k | 240.0k -> 200.0k | 90.0k | 70.0k | 0.303 |
| ac | 100000 | 1.20M | 2.40M -> 2.00M | 900.0k | 700.0k | 3.308 |
| mixed | 10000 | 13.9k | 28.7k -> 28.1k | 14.8k | 3.6k | 0.042 |
| mixed | 100000 | 141.3k | 293.9k -> 288.1k | 219.8k | 37.6k | 0.713 |
| mixed | 1000000 | 1.41M | 2.94M -> 2.88M | 2.52M | 376.9k | 8.811 |

All families but `sum-chain` grow about linearly (10x the size, 9-12x
the time). `sum-chain` is the flatten of
`add`: each shared partial sum becomes a flat sum of its own, so the edges
grow quadratically (35k -> 5.2M at N = 3200) while the node count stays.

The cost per input node on queries over 10k nodes is 0.6-8 us (p50 3.7-4.3
us by mode), about 3 us per rule call, whether rules fire or not.

### Is criterion 4 measurable?

Yes, on the large queries; not on the typical one.

- Noise: the spread (max - min) / median of the 5 runs is about 30% below
  1 ms, 5-10% from 1 ms to 1 s, 10-20% above 1 s (machine load). A 2x
  difference is visible on every query over 1 ms; a 20% difference needs
  the queries over 10 ms and repeated runs.
- With `--seam-simplify=0`, 288 queries take 10 ms or more, 79 take
  100 ms or more and 31 a second or more (max 20.1 s); the median query
  takes 4.8 ms. In the default mode the median is 1.5 ms, and the largest
  queries cost as much as with `--seam-simplify=0`.
- The large queries dominate: over 90% of the summed time is in the
  queries over 100k nodes. A head-to-head on the top 30-40 corpus queries
  plus the synthetic families at N >= 10^5 covers the criterion; the many
  small queries test only per-call overhead (import / export dominate
  there).
- Not a stop: the slice is measurable, but the per-query numbers are
  small next to the VC time (pass / VC p50 12% with `--seam-simplify=0`,
  4% in the default mode), so the end-to-end placement question (import +
  export vs. the pass) is the sharper one.

Two caveats for the comparison:

1. A fresh `SeaMRewriter` at the boundary is not what the pipeline pays.
   In the default mode the pipeline's own final simplify (`seam.simplify-
   time`, sides and query) summed to 43 s, against 187 s for the
   fresh pass at the boundary on the same queries, because the pipeline's rewriter keeps
   the cache of the whole construction (`seam.rewrite-time`, 341 s, is
   where the in-construction work is). The fresh rewriter is the fair
   baseline for a post-pass arena; it overstates what the pipeline would
   save.
2. The baseline runs more than BvRules. SeaM's `eq` and `ite` rules run
   first for their operators even without memory rules, and their pointer
   decisions (`sameAddr`: `Rules::canon` and the `PtrIndexExpander::has`
   walk of `cmpErase`; `decidePair`) take 25-37% of the time on every
   input, also on the synthetic families, which hold no pointer. An arena
   port of the pure bit-vector slice does not do this work, so part of any
   speedup is the omitted pointer decisions, not the data structure. The
   head-to-head should report it apart (an open choice: a baseline
   configuration with the SeaM `eq` / `ite` rules off does not exist
   today).

### Profile of the current rewriter

perf (`--call-graph fp`, 1-2 kHz) of a Release build with `-g
-fno-omit-frame-pointer`; each sample's inlined frames resolved from DWARF
(llvm-symbolizer) and the sample given to the first category met from the
leaf (library frames such as hash-table internals are skipped to their
caller; allocation is charged to its caller and its share given apart).
Categories: *pattern test* = an inlined `isOpX` / `classof` anywhere (in
the `doRewrite` chain or a rule body); *dispatch* = the rest of
`SeaMRewriteConfig::doRewrite`; *decide* = `sameAddr`, `canon`,
`PtrIndexExpander`, `decidePair*`, `decideEq/In`, ARM / AddrRange,
DiffDecider, `wideRelation`; *mk / hash-cons* = `ExprFactory` (unique
table, node allocation); *cache* = `RewriteCache` and the rewriter's
lookups. Inlined attribution is approximate (skid, line tables), good to a
few percent.

Shares (%) of the timed `simplify()` (BV slice, fresh rewriter; *other*
includes `Rules::view`, 3-7%):

| input | samples | decide | mk / hash-cons | cache | refcount | numerals (mpz) | pattern test | dispatch | width / type | traversal | rule bodies | stats map | other |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| stellar scope-mut4-assign-noreset-K4, `--seam-simplify=0` (1.32M nodes) | 22625 | 28 | 24 | 18 | 7 | 5 | 2 | 2 | 0 | 3 | 3 | 2 | 4 |
| same job, default (270k nodes) | 3654 | 32 | 19 | 18 | 7 | 7 | 3 | 2 | 0 | 4 | 3 | 2 | 3 |
| firedancer frag-spec-K2, default (3.2M nodes) | 63494 | 26 | 18 | 15 | 6 | 20 | 3 | 4 | 1 | 3 | 2 | 1 | 4 |
| vcc hash_table_eq, default (202k nodes) | 1906 | 28 | 16 | 18 | 7 | 12 | 3 | 3 | 0 | 4 | 3 | 2 | 5 |
| synthetic bytes, N = 10^5 | 28932 | 34 | 18 | 18 | 5 | 3 | 3 | 2 | 3 | 4 | 1 | 1 | 7 |
| synthetic bool, N = 10^5 | 20179 | 32 | 22 | 18 | 6 | 0 | 4 | 4 | 0 | 4 | 2 | 5 | 3 |
| synthetic ac, N = 10^5 | 16884 | 30 | 25 | 10 | 4 | 3 | 3 | 6 | 12 | 3 | 0 | 0 | 4 |
| synthetic sum-dag, N = 10^5 | 12197 | 37 | 14 | 7 | 6 | 14 | 3 | 4 | 1 | 2 | 4 | 0 | 7 |
| synthetic mixed, N = 2*10^5 | 11701 | 29 | 17 | 13 | 4 | 4 | 3 | 3 | 16 | 3 | 2 | 1 | 4 |

Shares (%) of SeaM's in-construction `rewrite()` (`memoryRules=true`,
default mode; few samples for `hash_table_eq`):

| job | samples | decide | mk / hash-cons | numerals (mpz) | rule bodies | cache | refcount | pattern test | dispatch | view | other |
|---|---|---|---|---|---|---|---|---|---|---|---|
| nki gather-hw-N256D64K128-all-good (rewrite 16.6 of 17.9 s VC) | 16321 | 9 | 38 | 18 | 9 | 6 | 6 | 3 | 0 | 6 | 6 |
| stellar scope-mut4-assign-noreset-K4 | 5351 | 24 | 24 | 19 | 18 | 5 | 4 | 2 | 1 | 1 | 3 |
| vcc hash_table_eq | 859 | 22 | 14 | 38 | 12 | 3 | 3 | 3 | 1 | 0 | 4 |
| firedancer frag-spec-K2 | 12743 | 26 | 21 | 26 | 11 | 4 | 3 | 2 | 1 | 1 | 4 |

Findings:

- Matching is never a significant share: pattern tests plus dispatch are
  3-9% in every profile, BV slice or SeaM on. Compiling the patterns (code
  trees, decision trees) would save at most that; it is not worth trying
  for speed. The time is in what the rules compute (the pointer decisions,
  numerals as `mpz_class`), in making nodes (hash-consing: the unique table
  lookup and node allocation, 14-38%), and in the rewriter's cache (7-18%
  on the BV slice).
- Width computation is small on the corpus (under 3%); it shows on the
  `ac` and `mixed` families (12-16%: `bvnorm::Rules::widthOf` and the
  TypeChecker's map).
- Numerals: `mpz_class` temporaries (allocation, `~mpz_class`) are 5-20%
  of the BV slice on the corpus and up to 38% of SeaM's in-construction time
  (`hash_table_eq`).
- Teardown is not in `rwbench.seconds`: destroying the rewriter (its cache
  and the nodes only it held) added about 23% to the timed time on the
  largest stellar query.
- `stats.count` (a `StringMap` lookup per counted rule) is 1-5%.

### What `--seam-simplify=0` changes in the boundary query

- The BvRules are off in the pipeline; SeaM's memory rules and its own
  `eq` / `ite` / `add` normal forms still run as the VC is built. So the
  query is partly normalized: on it the boundary pass fires (p50 471 rules
  per job, 982 for the 3.2k-node `comm-full-K2`) and removes about 14% of
  the nodes (p50; edges 17%).
- `--vc-fold-top-eqs` needs `--simplify`, so it is off
  (`vc.fold-top-eqs-status: off-no-simplify`): the top-level facts are not
  substituted and the model trail is not built. The object constants and
  the layout facts stay in the query.
- The query is larger: the default boundary query has 0.82x the nodes of
  the `--seam-simplify=0` one (p50; p10 0.18x, p90 0.97x), and 0.93x the
  nodes of the `--seam-simplify=0` query after the boundary pass (p50).
  The two are not the same query modulo normalization: fold-top-eqs and
  the Ackermann pairs it saves differ.
- The pipeline's own final simplify costs nothing then (`seam.simplify-
  time` sums to 3.5 s over the corpus); `seam.rewrite-time` is unchanged.

### Do the steps after the final simplify add un-normalized terms?

Yes. In the default mode the query is a normal form right after
`simplify-query`, but the boundary pass fires on 566 of 831 queries
(fired / calls p50 7%, p90 36%; `fixpoint-fired` is 0 everywhere, so the
pass output is a normal form). On 12 jobs with the most firings
(`--vc-fold-top-eqs=false` and `--ackermannize=off` toggled):

| job (default mode) | fired | no fold-top-eqs | no Ackermann | neither |
|---|---|---|---|---|
| vcc/hash_table_eq | 99577 | 140486 | 3105 | 395 |
| nki/sweep-scatter-N4-D5-K4-pmax2-fmax1-mut-store-d0 | 27017 | 19685 | 549 | 34 |
| nki/sweep-scatter-N4-D5-K4-pmax2-fmax1-mut-src-k0 | 26953 | 20114 | 549 | 34 |
| nki/sweep-scatter-N4-D5-K4-pmax2-fmax1-nopre-range | 26953 | 19958 | 549 | 30 |
| nki/sweep-scatter-N4-D5-K4-pmax2-fmax1-nopre-unique | 26953 | 19958 | 549 | 34 |
| firedancer/txn-pf-v1-mut-idx | 20663 | 44856 | 360 | 369 |
| firedancer/txn-pf-v1-reach-acct | 20430 | 44657 | 315 | 330 |
| firedancer/txn-pf-v1-mut-read | 14506 | 27947 | 340 | 356 |
| firedancer/txn-pf-v1-reads | 14506 | 27947 | 340 | 356 |
| nki/sweep-scatter-N4-D5-K4-pmax2-fmax1-mut-drop-existing | 14277 | 10632 | 413 | 48 |
| nki/sweep-scatter-N4-D5-K3-pmax2-fmax1-mut-store-d0 | 13633 | 8116 | 399 | 33 |
| nki/sweep-scatter-N4-D5-K3-pmax2-fmax1-mut-src-k0 | 13585 | 8280 | 399 | 33 |

- The Ackermann lowering adds most: its functional-consistency
  constraints over the read indices are built without the rules
  (`bool.or`, `bv.eq.linear`, `cmp.cancel`, `bv.eq.order` fire on them).
- The model-trail step of fold-top-eqs (`TopConstEliminator`) substitutes
  numerals for eliminated constants without simplifying: sums of numerals
  (`add.normalize`) and compares of numerals are left (the "no Ackermann"
  column). `--vc-fold-top-eqs=false` turns off both steps of the fold; the
  larger counts in that column come from the query the fold would have
  shrunk (more reads and pairs for the lowering).
- The boundary itself (`solverTerm`: pointer erasure, PTR_INDEX expansion,
  layout facts) leaves a few (the "neither" column: `view.offset-sum`,
  `add.normalize`, `bv.ac.and`).

So a pass at the canonical-sums slot has work on default-mode queries too,
and an arena pass there does not see a normal form.

### Do registered bases and observation markers survive to the boundary?

- Observation markers (ADDR, PTR_TO_INT, PTR_TO_BITS) do not: the boundary
  erases the pointer sort and `vc.ptr-sort-at-boundary` checks that no
  pointer term, node or marker is left. The `stripObservation` in
  `idLess` / `sortSum` has nothing to strip at the slot.
- Registered bases (the erased `obj.<name>` twins, `BaseRegistry::addAlias`)
  survive only when fold-top-eqs is off: with `--seam-simplify=0`, 785 of
  793 queries with objects hold some; in the default mode none do (0 of
  793), because the layout facts `obj.k = <address>` are top-level
  definitions that the model trail eliminates, substituting the numeral.
  An arena port must keep the bases-first order of `sortSum` for the
  `--seam-simplify=0` and `--vc-fold-top-eqs=false` queries; on default
  queries it never matters.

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

The edge pool has one row per argument slot: target, user, and the next and
previous edge in the target's use list. The use lists are intrusive and
doubly linked, so there is no allocation per node, removing an edge takes
constant time and iterating the users of a node takes time proportional to
its fanout. A patch rewrites the edge's target in place and moves the edge
to the new target's list.

Roots are slots of a vector. A side map from a node to the root slots that
hold it lets a redirect move exactly those slots (no scan of all roots).

Two lookup tables are built on their first search and maintained from
then on: the index of leaves and the structural index of nodes with
arguments ("Hash-consing", "Structural index"). An import that no search
follows builds neither.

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
   visits nodes by id, arguments left to right) gives each node a
   class: that of the first node with its operator, sort, parameter and
   argument classes, else a new one. Class ids grow along edges, so one
   pass is the fixpoint that a worklist of rehashed users would reach.
2. Per class the survivor is a member that no replace forwarded, else any
   member; among those, the smallest id. A replaced node is not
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

`mkShared` is the find-or-make mode for rules that want reuse. A node
with arguments is searched in the structural index ("Structural index"
below), whose answer is that of a scan of the users of the argument of
least fanout: the match with the smallest id. Leaves have no argument to
search from; they use an index of leaves that the first `mkShared` of a
leaf builds (one scan) and that `mk` keeps up to date from then on. Both
indexes are built on their first search; until then, `mk` hashes nothing.
`mkBool` is shared. Import uses `mk` only.

### Order keys

Rules need a deterministic total order of nodes, for example to sort AC
arguments. BvRules orders by Expr creation ids (`BvRules.hh`, "Term
order"). The arena orders nodes by their terms: `Arena::termKey` is a
64-bit hash of a node's term, computed bottom-up and cached, and
`termCompare` / `termLess` are the total order built on it. The design,
its cost and its effect on the rules are in "Structural order keys"
below. (Until then the arena kept an explicit creation key per node:
import post-order, then commit order. Normal forms then depended on
history; the section says what that cost.)

Ids follow creation, including the creation order of candidates inside a
speculation. Where the arena still needs a choice among nodes of one term
(the `hashcons` survivor, the `mkShared` hit, the tie of `termLess`
between congruent nodes) it takes the smallest id. Such nodes export to
one Expr, so the choice shows in the log only, never in a term.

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
  removed (its row given back), so it is never found again.
- A pre-existing node that a candidate reuses keeps its key and is not
  touched by the reject.

### Structural index

Code: `Arena::findShared`, `indexFind`, `indexInsert`, `indexErase`,
`buildStructIndex`, `lookupByWalk`, `verifyIndex`. Tests: `sea-arena-test`
(`index-fuzz`, the `index-mutant` runs of `test/Expr/arena.test`), check
mode in `sea-arena-dag-test`.

The search of a node with arguments (`mkShared`, `lookupShared`, and so
the dry-run estimators) was a walk of the users of the argument of least
fanout. On queries whose arguments have thousands of users (a constant, a
shared sum), the estimator of `bv.eq.order` and the idle equation tries
spent most of their time there. The index answers the same question by
hashing the structure.

It is an open-addressing table with linear probing. A slot holds a node
id and the 32-bit hash of the node's current structure (operator, key
sort, parameter, key flags, argument ids: the structure key above). Its
invariant: every live node with arguments has exactly one slot, under the
hash of its current arguments, reachable from the hash's home slot without
an empty slot between; nothing else has one. A lookup hashes the structure
it is asked for, scans the cluster from the home slot to the first empty
slot, and keeps the smallest id among the entries of that hash whose node
has the structure and no forward. That is the walk's answer: the walk
returns the smallest id among the live users of the pivot argument with
the structure and no forward, and a live node with the structure is a
user of the pivot, so both range over the live nodes with the structure.
Tentative nodes are live, so a lookup in a speculation finds them, as the
walk does; outside one there are none. The key sort leaves out the sort of
`Atom` and `Opaque` nodes, so `setSort` and the sort adoption of
`replace` and `hashcons`, which set only those (a node of another operator
has a known sort from `mk` on), change no entry.

The hash is the hash of the shallow part plus one term per argument slot,
`argHash(i, a)`, summed mod 2^32. A column keeps each node's current hash
once the index is built (4 bytes per row), so a patch of slot i from a to
b updates it by `argHash(i, b) - argHash(i, a)` in constant time, and a
kill or a patch finds the node's slot without hashing its arguments. The
first version hashed the user's arguments again at every patch: users of
a replaced node with thousands of users are often wide sums, and on a
firedancer query that cost more than the index saved.

What changes a structure, and where the index follows:

- `mk` of a node with arguments: its hash, and an entry;
- a kill (`kill`, `collect`, the end of a speculation, `hashcons`
  absorbing a node) or a row given back: its entry goes, under the hash
  it has then;
- a patch (`redirect`, from `replace` and `hashcons`): before the edges
  move, every user of the replaced node leaves the index under its old
  hash (once, if it uses the node twice); each patched slot updates the
  user's hash; after the patches the user comes back under its new one.

The forward map is not part of the key: a forwarded node keeps its entry, and the
lookup tests the forward, as the walk does. So a replace, the forward
`hashcons` adds, and a forward that a later replace drops (the node is a
representative again) need nothing. A speculation's commit changes no
structure. Deletion shifts the later entries of the cluster back (no
tombstones), so a scan stops at the first empty slot. The table grows by
doubling at a load of three quarters (untuned) and starts at twice the
live nodes with arguments when it is built, at least 16 slots.

Leaves keep their own index (`m_leaves`): their lookups did not walk, and
numerals made and dropped in speculations are already handled there.

Checks: `verify()` checks the invariant entry by entry. Check mode
(`Arena::setCheckIndex`, set by `Machine::setCheck`, so by
`--arena-check-gain`) also walks on every lookup of a node with arguments
and stops with `arena.index` on a different answer; a missing entry at a
kill or a patch stops with `arena.index` in every mode. The fuzz of
`sea-arena-test` compares the index with `lookupByWalk` after every step
of random `mk`, `mkShared`, `replace`, `collect`, `hashcons`, `setSort`
and speculations, on the structures of live, killed and forwarded nodes,
permuted ones and random ones; each of the five maintenance sites dropped
(`dropIndexSites`: the entry of `mk`, the removal at a kill, the removal
and the insertion around a patch, the hash update of a patch) makes it
stop with `arena.index`.
`Arena::setStructIndex(false)` searches by the walk again (an A/B
switch).

Results on the four largest corpus queries (two firedancer, one stellar,
one vcc; median of three runs, both policies; the decisions and logs are
those of the walk, byte for byte). Rewrite time with the index over the
time with the walk: stellar about 0.6 under the DAG-aware policy and 0.55
under the port policy; firedancer 0.87 to 0.96 and 0.77 to 0.82; vcc
about 0.95 under both. The instruction counts of the whole process agree
(stellar 0.77 and 0.87, the others 0.89 to 0.98). The import does not
change: the index is built at the first search, one pass over the rows.
Memory: 8 bytes per slot, at most twice the nodes with arguments when it
is built (a load of at most a half then, three quarters before a growth;
untuned), and the hash column; the peak RSS rose by 1 to 6 MB (up to 3%).
The first version, which hashed a patched user's arguments again, was
within noise of this one on the largest queries but took 70% more
instructions (whole process) on a smaller firedancer query whose
replaced nodes have thousands of wide users. On a sample of smaller
queries the instruction counts are within half a percent of the walk's
or below them: a query with few searches pays the build and the upkeep
for little.

Only nodes with arguments are indexed. Leaves have their index of leaves,
which a numeral-heavy speculation keeps without walking; folding them
into this table would save one hash map and change no answer, a cleanup
left open.

The memo of self-lookups that was measured and not kept ("Idle tries at
equations") is redundant with the index: its validity test read a tick
per argument of the side, which is about what a lookup in the index costs
(a hash of the arguments and a short scan), and its gain was near the
noise already with the walk.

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
- `commit(roots)` keeps the tentative nodes reachable from the roots and
  kills the others; the dropped ones after the last kept one give their
  rows back (below).
- `reject()`, or the destructor without a commit, removes every tentative
  node, users first, and gives the rows back (below).

A replace is a commit followed by `replace(a, candidate, why)`.
The log shows only what a commit keeps (changed in P3): a tentative node
gets its `d` step at the commit that keeps it, in creation order, and a
dropped one gets neither `d` nor `x`. A rejected candidate leaves no step;
a committed speculation's dropped nodes before its last kept one leave a
gap in the node ids; the checker needs fresh ids, not dense ones.

#### Rows given back

Code: `Arena::truncate`, `Speculation` (marks of the rows, edge slots and
wide numerals at its start), `Arena::setTruncate` (default on; off: the
tombstones of before, an A/B switch), `Arena::state`. Tests:
`sea-arena-test` (`trunc-fuzz`, the `trunc-mutant` runs of
`test/Expr/arena.test`), check mode in `sea-arena-dag-test`.

Without truncation (`setTruncate(false)`), a rejected speculation kills
its nodes and leaves them as tombstones. The rejected trials of the
DAG-aware policy (every costed candidate that is built, the joint
costings of "Lookahead", the shadow builds of groups) then leave most of
the table's rows, and because the queue breaks rank ties by id and
`hashcons` and `mkShared` take the smallest id, the ids a rejected trial
used can shift later choices even when nothing was admitted. Every node
at or above the mark is a speculation's, so the rows from the mark up
are a suffix of the table and of the edge pool. A rejected speculation
removes its live nodes from the end, users first (their edges leave the
use lists of the nodes that stay, their fanouts drop, their entries
leave the structural index and the index of leaves), then truncates the
node columns, the cached columns (term key, cone flag, structure hash,
leaf identity), the edge pool and the wide numerals it interned. After a
reject the table, the edge pool, the use lists (in their order), the
fanouts, the live count, both indexes (as sets of entries) and the wide
numerals are what they were at the speculation's start, and the next
node made gets the mark's id.

What a rejected speculation may still leave, by design (none is read as
anything but a cache of a function of the terms): term keys and cone
flags of nodes that existed before it, computed while it was open; `find`'s
path compression of forwards (the same answers); a lookup table built
inside it (the index or the index of leaves stays built, with the entries
of the nodes that stay); the structural index's capacity, if it grew; the
leaf identities of client keys first seen in it; the `made` counter (a
row given back is not counted as a kill).

A committed speculation keeps its kept nodes and kills the dropped ones
as before; the dropped ones after the last kept one are a suffix too, and
give their rows back (not the wide numerals: a kept node may use one).
The dropped nodes between kept ones stay tombstones (a renumbering would
change the log's ids).

Who may hold the id of a node a speculation dropped: nobody. The log
never names one (it defines a tentative node at the commit that keeps
it). The arena checks at every truncation that no use list of a node
that stays starts in the edges given back (O(edges given back), always
on), and `verify()` that every column is one entry per row, the edge pool
in row order, and no use link, root, forward, leaf or index entry, wide
numeral or leaf identity names a row or an edge beyond the table. The
engine records ids only outside a speculation, of nodes that are not
tentative: the queue refuses a tentative node (`arena.scheduler`), a
fanout wait on a row given back stops the run (`arena.stale-id`; the
candidates' fanout ranges are registered after their speculations end),
and the check mode (`--arena-check-gain`) checks after every round that
the waits, fanout waits, probes, try counts and the scheduler's per-node
state (tried flags, queue, batches, walk positions) name rows of the table.
The bridge's export memo and origins name only nodes that were exported
or imported, never tentative ones.

The fuzz compares `Arena::state()` (every column as text, the indexes as
sets) before a speculation with the state after its reject, over random
small and wide numerals, leaves, nodes over existing and new nodes, term
keys of new leaves and kills inside the speculation, and checks
`verify()` after commits that give rows back. Each restore skipped
(`dropTruncSites`: node columns, edge pool, use lists, index, leaf index,
cached keys, wide numerals, leaf identities, live count, fanouts) makes it
stop with `arena.truncate`; without truncation the first reject fails.

Results (DAG-aware policy, lookahead on, against the engine before the
change):

- Corpus (the 1612 runs of "The experiment"): every run's decisions are
  the same (firings per rule, the cone's counters; the cost of every run
  and the counts below / equal / above the port's, 726 / 807 / 79, are
  unchanged), and so are the lookahead counters (560 committed joint
  steps). The table has about a fifth fewer rows (killed rows down by
  45%, edge slots by 19%); the live nodes are the same. Most runs make no
  rejected node that a build kept (the estimators cost without building)
  and do not change; the largest drop is to an eighth of the rows.
- Lookahead on against off, on the 1452 runs where lookahead admits
  nothing: the decisions were already the same before the change, but
  the tables differed in 586 runs (the rejected joint costings' rows);
  now the tables are the same in every run, row for row. In the corpus a
  rejected trial's ids did not shift a decision by this measure; with
  the rows given back they cannot.
- The four largest dumps: rows down by 28% (firedancer `txn-reach-v1`,
  default mode; killed rows to a third), 9% (`txn-reach-v0-alt`), 2%
  (stellar `scope-spec-K3`) and 1% (vcc `hash_table_eq`); peak RSS of the
  whole process down by 5% and 8% on the two firedancer queries, within
  1% on the others; the rewrite time within noise. With lookahead off
  the tables are the same as with it on.
- The port policy also builds its candidates in speculations and rejects
  the idle ones (a build that changes nothing). On a sample of 41 logged
  dumps its tables, outputs and logs are byte-identical (its idle builds
  made no node there); the DAG-aware policy's outputs and rule files are
  identical and its logs the same up to a dense renaming of the node ids,
  and the checker's verdicts on the new logs are those of before.

### Import and export

`ExprBridge` is the only arena code that sees Expr. Export is the only code
that makes Expr nodes.

Import memoizes per `ENode`, so Expr sharing becomes arena sharing. The
memo is keyed by the `ENode` id (factory-local, never reused) in pages of
4096 entries allocated on first use, so no entry names another Expr and no
hash table is probed. Scoped Expr marks (`ScopedMarks.hh`) were the
other candidate; they hold membership bits, not a value, and the memo needs
the node id. It walks with an explicit stack of small frames; the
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
`?`; the checker reads sorts from the term files. It is checked instead: a node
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

The input and output queries the log is checked against are written next
to it in the term format (docs/design/ArenaFormat.md), which also lets the
log refer to the input file by hash instead of defining it again. SMT-LIB
dumps of both can be written too (`--arena-dumps=terms,smt2`), for
solvers; the checker does not read them.

### Cost

Measured with `sea-arena-test bench N`: a synthetic DAG of byte reassembly,
sums, ite and selects, about N / 3 Expr nodes. Release build, median of 5,
on a shared machine, so the times are rough (the 30.8k row moved by up to
1.7x between runs; its import is the median of three runs). "walk" is
`dagSize` (one Expr DAG traversal with mark bits), the inherent cost of
visiting the input. "before" is the first arena core (structural table in
`mk`, a `DenseMap` memo, per-frame vectors, sort checks on), "after" is
this design; "hinted" passes the query's size to `ExprBridge::reserve`;
"hashcons" is the check after the import (it absorbs nothing). Times in ms.

| Expr nodes | arena nodes / edges | walk | import before | import after | hinted | export before | export after | hashcons |
|---|---|---|---|---|---|---|---|---|
| 804 | 749 / 1.4k | 0.08 | 0.60 | 0.37 | 0.32 | 0.07 | 0.07 | 0.08 |
| 30.8k | 30.7k / 52k | 4.3 | 27 | 17 | 16 | 3.7 | 3.2 | 3.1 |
| 319k | 318k / 542k | 72 | 214 | 147 | 126 | 48 | 48 | 28 |
| 1.28M | 1.27M / 2.17M | 297 | 944 | 579 | 494 | 188 | 198 | 175 |

- Import went from 3-4.5 walks to 2-4 walks (1.7-2 walks at 300k nodes and
  more; 1.6-1.7 hinted). What was removed: the structural probe in `mk`
  (hash, table, growth), the `DenseMap` memo (now pages keyed by the
  `ENode` id), the per-frame vectors and their copies, and the sort checks
  (paranoid only, about 3%).
- What is left, by a profile of the import alone (319k nodes, hinted): the
  walk itself with the memo pages (about 25%), the column `push_back`s of
  `mk` (about 11%), page faults of new memory (about 10%; geometric
  growth without a hint touches about twice the final size), `classify`
  (5%), the liveness checks (2.5%), use-list links (2%), and the origin
  map: storing an `Expr` per node and releasing them all when the bridge
  goes (about 4%).
- Export of an untouched arena is less than one walk: every node is its
  origin.
- The log about doubles import plus export, all of it JSON formatting. It
  is a prototype format (a binary proof format replaces it later); its
  cost is not optimized.

### Table sizes

`arena.rows: total=<rows> live=<nodes> killed=<tombstones> edges=<slots>`
(sea-rewrite-bench `--arena`, `sea-vc --x-arena-compare`) is the arena's
table at the end of a run: every row made and not given back by a
speculation ("Rows given back"), the live nodes, the killed ones, and the
edge slots of all rows, killed ones included.

The client that imports a query of known size reserves the tables first
(`ExprBridge::reserve`, from `runArena` with the Expr DAG's distinct nodes
and the sum of their arities, `SizeHint`): rows for 1.5 times the nodes
and edge slots for twice the arguments (`kRowHeadroom`, `kEdgeHeadroom`
in `ArenaCompare.hh`). The factors come from the four largest corpus
queries (two firedancer, one stellar, one vcc), both policies: at the end
of a normal run the rows were 0.9 to 1.5 times the Expr DAG's nodes, and
the edge slots 0.9 to 1.9 times its arguments under the port policy and
1.8 to 3.5 times under the DAG-aware one. Edge slots grow more than rows
because the DAG-aware policy flattens shared sums: a candidate sum of 30
terms takes 30 slots, kept or not. So the port policy's tables fit the
reserve, and the DAG-aware policy's edge pool grows once more.

What the reserve buys is the import: no regrowth of the columns, up to
about a tenth of the import time. The rewrite time did not change
measurably with any factor tried (1 to 4). Reserved memory that is never
touched is not resident, but glibc may place a large block in heap memory
that is: with both factors at 4, the peak RSS of one of the eight runs
(vcc, port) rose by about a seventh, by 6% at 2, and by under 2% with a
fixed `MALLOC_MMAP_THRESHOLD_`; the others did not change. Hence factors
that just cover the measured tables rather than more. A run that outgrows
the reserve grows the tables geometrically, as without a hint.

### Lock-in review

Each design decision that drives import, export or memory cost: what it
costs, what depends on it, how hard it is to change later, and what to do.
Bytes per node: 38 in node columns plus 16 per edge (1.7 edges per node in
the bench: 65 bytes), 8 for the origin `Expr`, 4 per Expr id in the memo
pages a query touches.

**Struct of arrays, ten node columns** (op, flags, sort, param, argBegin,
arity, fanout, termKey, rank, firstUse) and four edge columns.

- Cost: a `push_back` per column per node (about 11% of an import);
  `reserve` removes the reallocation copies.
- Depends on it: every accessor; nothing outside `Arena` sees the columns.
- Change later: easy. The columns are private; moving one to a side table
  or merging hot ones into a row struct is local to `Arena.cpp`.
- Recommendation: keep. Candidates for a side table: `param` (8 bytes,
  zero for most operators: only `Num`, `Extract`, `Atom`, `Opaque` use it)
  and `rank` (only `replace` and heuristics read it). Decide with P3's
  profile.

**Intrusive doubly-linked use lists, maintained eagerly** (user, next,
prev: 12 of the 16 bytes per edge).

- Cost: measured by building without them: import 13-14% faster (145 ->
  124 ms at 319k nodes, 570 -> 494 ms at 1.28M); 12 bytes per edge.
- Depends on it: `replace` (moves a's uses), `hashcons` (moves an absorbed
  node's uses), `mkShared` (searches the users of an argument), rank
  raising, MFFC and P4's view (`users`).
- Change later: medium. All uses go through `users()`, `redirect` and
  `linkEdge`; a lazy variant builds the lists on the first need (one pass
  over the edges, a counting sort by target) and maintains them from then
  on. An arena that is imported, rewritten by a few rules and exported
  would then pay only if a rule needs users.
- Recommendation: keep eager for P3, whose rules replace from the first
  step; make it lazy if P3 or the post-pass placement shows imports that
  never need users. Not done now: the gain is 13% of an import, and a lazy
  mode adds a state to every mutator.

**The origin map** (an `Expr` per imported node, by node id).

- Cost: 4-7% of an import (about 4% in the profile above: store plus
  release; 7% measured by building without it) and 8 bytes per node.
  It keeps every input Expr alive for the bridge's life, including terms
  the rewrite removed. Without it, export rebuilds every node through the
  factory: 3.3-3.6x slower (48 -> 171 ms at 319k nodes, 198 -> 726 ms at
  1.28M), and the round trip still gives the identical Expr (Expr is
  hash-consed).
- Depends on it: export reuse (an untouched arena exports without making a
  node), `resolveSort` (the type checker runs on the origin), the
  `import-collision` check. The memo does not: it is keyed by Expr id,
  never reused, so it needs no reference to stay valid.
- Change later: easy. One option flag of the bridge; `resolveSort` would
  then need the Expr at import time, when the parent asks for the sort.
- Recommendation: keep by default (export cost dominates the 4-7%); offer an
  option without origins if memory of large queries becomes the issue.

**Memo keyed by ENode id** (pages of 4096 `u32` entries, allocated on
first touch).

- Cost: 16 KiB per touched page. A query that is dense in its factory
  touches few pages; a sparse query in a large factory can touch one page
  per imported node, so the worst case is up to 16 KiB per imported node.
- Depends on it: one factory per bridge. An `ENode` id is local to its
  factory, so an Expr of another factory would hit a wrong entry; import
  checks this (`arena.import-factory`).
- Change later: easy. The memo is private to the bridge; a hash table or
  a per-query dense renumbering replaces it without a change to the arena.
- Recommendation: keep; revisit if a sparse query in a large factory shows
  up in the memory of a run.

**Sort resolution through the type checker** (lazy, for `Opaque` nodes
under a parent whose sort depends on them).

- Cost: zero on the bench (no query: an extract's sort comes from its
  bounds); on SeaM queries with selects under concat, one `TypeChecker`
  call per such select, unmeasured.
- Depends on it: import of mapped operators over foreign ones;
  `setSort` (unlogged, checked along forwards).
- Change later: easy; it is confined to `ExprBridge::resolveSort`.
- Recommendation: keep; measure on P0's queries. If it shows, compute the
  sorts of `select` / `store` in the bridge from the array sort (a table
  for the few foreign operators SeaM uses).

**Term keys** (one u64 per node; this replaced creation keys in import
post-order, "Structural order keys").

- Cost: a hash per node, computed when a rule first reads the order, and
  again after a patch below the node.
- Depends on it: AC order of the rules, equation orientation, so their
  outputs; the potential's order component. Not the `hashcons` survivor or
  the queue order (ids).
- Change later: any change of the hash or of the leaf identities changes
  every rule output that sorts (not their soundness), as a change of key
  assignment did before.
- Recommendation: keep the hash fixed once outputs are compared across
  versions.

**u32 ids and tombstones without compaction**.

- Cost: killed rows and their edge slots stay (65 bytes per node in the
  bench), except the rows of a rejected speculation and the dropped tail
  of a commit, which are given back and reused; a run that tries many candidates grows the table; 2^32 - 2
  nodes and edges at most (`arena.ids-exhausted`).
- Depends on it: the log (ids are single-assignment names), `find`
  (forwards by id), the bridge's origin and export memo (by id; reused
  ids are safe because export refuses a tentative node,
  `arena.export-tentative`), the P2 checker.
- Change later: hard. A compaction that renumbers needs a renaming step in
  the log and a remap of every client table.
- Recommendation: keep; if P4's candidate churn grows tables by more than
  about 2x, recycle the edge pool and the columns of nodes killed inside a
  rejected speculation (they were never visible outside it), not general
  compaction. Done: a rejected speculation gives its rows back ("Rows
  given back").

**Rank column** (new in this rework, the cycle guard).

- Cost: one u32 per node; within noise of an import (a max per edge).
- Depends on it: `replace`'s cycle guard; a level for P4.
- Change later: easy (private).
- Recommendation: keep.

Done in this rework because they were cheap and clearly good: no
structural table in `mk` and import, the id-keyed memo, flat import
frames, `reserve`, sort checks in paranoid mode only, an export memo that
lives across calls, root slots per node. Left as options: lazy use lists,
no origin map, side tables for `param` and `rank`.

### Open questions for P2 and P3

- **Binding to the dumps (P2).** Resolved by the term format: the checker
  reads the arena's own term files, which name atoms and foreign operators
  as the log does, and no SMT-LIB.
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
- **No compaction.** See "Lock-in review".
- **AC order and P3's parity.** Keys follow the import post-order, so
  sorted AC arguments differ from BvRules' order. Registered object bases
  (BvRules sorts them first in a sum) have no arena counterpart yet.
  P3 needs a client-supplied "base" flag, or it compares modulo that order.
- **Sorts of foreign operators.** `resolveSort` builds one `TypeChecker`
  per bridge, and it is used only when needed. On SeaM queries with many
  selects under concats its cost is unmeasured.
- **Import cost.** See "Lock-in review": lazy use lists (13%) and no
  origin map (4-7%, at 3.3x export cost) are the options left.
- **Heuristic view (P4).** Read-only accessors exist: `op`, `args`,
  `users`, `fanout`, `termKey`, `sort`, `rank` (a level upper bound).
  MFFC is not computed yet.

## Forward checker

Code: `utils/arena-check.py` (Python 3, standard library only; `--agent`
prints its guide). Tests: `test/Expr/arena-check.test` (logs and term files
of `sea-arena-test emit <scenario>`, and hand mutations of them by
`test/Expr/Inputs/arena-mutate.py`), `test/Expr/arena-check-eval.test` (the
`eval` arithmetic against z3), `test/Expr/arena-check-scale.test` (the
binding's size on shared and chained sums, under memory and time limits),
`test/Expr/arena-check-const-array.test` and
`test/Expr/arena-check-ite-push.test` (hand-written logs of
`test/Expr/Inputs/arena-check-gaps.py`), `test/Expr/arena-terms.test` (the
binding) and `test/Expr/arena-check-legacy-sort.test` (logs that the
removed SMT-LIB binding accepted).

The checker replays a log in order and then checks its claim against the
input and output term files of the arena (docs/design/ArenaFormat.md),
which it reads itself. It does not read SMT-LIB: an `--input` or
`--output` that is not a term file is a usage error. Verdict `ok` means:
the output file is equivalent to the input file, that is, the same
interpretations of the atoms and foreign functions satisfy both. How the
files relate to a solver's SMT-LIB query is outside the claim: the
converters between SMT-LIB and the term format are not trusted.

### Trust base

Trusted: `arena-check.py` only. That is the log reader, the union-find with
congruence closure, the derivation of patches, the rule classes, and the
binding: the term reader, the trees of the two files and their comparison
with the log's roots (ArenaFormat.md, "Trust base": about 370 lines, about
300 of them code; the whole checker is about 2800 lines).

Not trusted: the arena, import and export, the term writer, the rewriter's
rules and heuristics, rule labels, the sorts written in `d` steps (checked;
the files fix the sort of foreign nodes and atoms), the root lists of `q`
(checked against the term files), and every converter between SMT-LIB and
the term format (`sea-rewrite-bench --to-terms`, the SMT-LIB dumps). The
term files are the queries the claim is about.

### Checkers

Two checkers read the same log and term files:

- `utils/arena-check.py`, the Python reference checker described in this
  section. It also replays rule programs (`--rules`) and reports their
  obligation status.
- The Lean checker (the sea-arena-lean repository, not a build
  dependency): `sea-arena-elab` turns the log into an elaborated log (no
  union-find needed to check it), and `sea-arena-vcheck` checks that log
  and binds it to the term files. Its code is the subject of a soundness
  theorem (`V.check_sound`), and its rule classes (ac, slice, lin, bool, subst, cmp)
  are proved procedures, so `verdict: checked` holds with no hypothesis.
  It does not replay rule programs; it does not need the rule file.

`utils/arena-certify.py` is the entry point that tools and tests use. It
takes the arguments of `arena-check.py` (a log, `--input` / `--output`
or `--unbound`, `--allow-unchecked`, `--rules`; the Lean elaborator
refuses a step with no class (`elab.unsupported`, exit 2 from the
wrapper), so `--allow-unchecked` is in practice a Python-only option) and runs the Lean checker
when the environment variable `SEA_ARENA_LEAN` names the directory of
its two binaries, else the Python checker; `--checker=lean|python|both`
picks one (`both`: the two, and the run fails with `verdict: differ`
when their verdicts differ). It prints `checker: <c>`, the checker's own
lines, `python.verdict` / `lean.verdict` and a common `verdict: ok |
partial | rejected | differ` (Lean `checked` is `ok`, `unbound` is
`partial`). `--checker=lean` without the variable is a usage error, not
a fall-back. `--require-proved` is a Python option (a usage error with
the Lean checker); `--rules` is passed to the Python checker only.

Users: `sea-terms --certify` (ArenaFormat.md, "Tools"), and lit. The
tests that check certificates of the arena (`arena-bv.test`,
`arena-dag.test`, `arena-compare.test`, `arena-dag-compare.test`,
`sea-terms.test`, `arena-certify.test`) call `%arena_certify`: the Python
checker, or both checkers when the feature `arena-lean` is present
(`SEA_ARENA_LEAN` set when lit runs, or when CMake configured the build
directory). The tests of the Python checker itself (rejection kinds,
rule programs, obligations) call `arena-check.py` directly.

### State and steps

The checker keeps:

- the nodes: each `d` step's operator, sort, parameter and arguments,
  immutable;
- the killed nodes;
- a union-find over node ids, closed under congruence: a signature table
  keyed on (operator, parameter, find(arguments)) and a use list per class.
  Derived equalities are not logged, as a DRUP checker derives units;
- the current structure: each live node's current arguments and each
  node's live users. The checker derives the arena's patches instead of
  reading them (below);
- the stated facts (`e` ids).

| step | check | effect |
|---|---|---|
| `d n` | n not defined before; known operator and arity; arguments defined and not killed; sorts fit the operator (an argument of unknown sort `?` passes; only atoms and foreign operators may have the sort `?`) | node n; congruence may merge its class with an equal node's |
| `e f a b` | a, b defined and not killed; f new; hints are earlier facts; equal sorts where known; the rule class holds | union(a, b); every current use of a becomes a use of b |
| `x n into v` | n and v defined and not killed, n != v; n and v in one class (`x.merge` otherwise) | n's current uses move to v (a merge); n is killed |
| `x n` | n defined and not killed; n has no users (`x.used` otherwise) | n is killed |
| `q in out` | the last step; equal lengths; every output root live; in_i and out_i in one class; both root lists bind to the term files | the claim |

The parameter in a signature is the value mod 2^w for a numeral, so `-1`
and `255` of sort bv8 are one class. It is the (name, sort) pair for an
atom and the (name, sort) pair for a foreign operator: the result sort is
part of the function symbol, so `f(x)` of sort bv8 and `f(x)` of sort bv16
are not congruent. `iff` has the signature of `=`.
Structurally equal `d` nodes therefore fall into one class by congruence.
The checker does not assume that `d` nodes are distinct or that hashing
merged them, so it accepts logs with or without a hash-consing pass.

`x` retracts nothing: a killed node stays in its class, so `q` may name a
killed input root. After `x n`, a `d`, `e` or `q.out` reference to n is
rejected.

### Patches and merges

The arena moves every use of a to b after `replace(a, b)` and logs nothing
for it. A merge (the hash-consing pass) logs one `x` for the absorbed node,
naming its survivor (`into`). The checker derives both:

- after `e a b`, it moves every current use of a to b. This is sound because
  the fact a = b is now proved, so each current argument stays in the
  class of the argument its `d` step named;
- at `x n into v`, it checks that n and v are live and in one class of the
  union-find (congruence closure over the `d` structure and the facts so
  far), then moves n's current uses to v. The same argument applies: n = v
  is proved. If they are not in one class, the step fails `x.merge`: the
  merge is not a consequence of the log.

The merge check reads only the union-find, not the current structure, so
the order of the `x` steps of one pass does not matter: a survivor's
arguments need not have been merged yet (a top-down order is accepted, and
tested). An earlier version searched for a live node of n's current
structure; that made acceptance depend on the order. An `x` without
`into` of a node that still has users fails `x.used`.

Current arguments are equal to the `d` arguments by the proved facts, so the
current structure of an output root is a concrete term equal to that root.
The checker never needs the arena's own hash table or merge order. Root
slots are not tracked: `q.out` names the roots at the end, and each must be
live and in the class of its input root.

### Binding the log to the queries

What binds the log to the query is the checker's own reading of the two
term files (docs/design/ArenaFormat.md, "The certificate"):

- the input file's roots are, in order and as trees, the `d` structure of
  the roots of `q.in`;
- the output file's roots are, in order and as trees, the current
  structure of the roots of `q.out`;
- each input root is in the class of its output root.

Trees are compared as written: operator, sort, parameters and arguments,
numerals by value mod 2^w; ids and sharing do not matter. There is no
canonical form and no model of a printer, since the arena writes both
files from its own structure. Interning the trees visits each node of a
file once, so the binding is linear in the files and the root cones.

The files also fix the sort of every foreign node and atom of the log
before a rule class reads it (a `?` becomes the files' sort; another sort,
or a `?` the files do not fix, is `d.sort`). A foreign function symbol is
(name, argument sorts, result sort), in congruence and in the tree
comparison.

Constant arrays. Expr's `CONST_ARRAY` has two arguments, the domain sort
(an Expr term, which the import makes an atom of sort `other` named by its
printing, `bv(64)`) and the value. In the term files it is the `app`
`const-array` of those two arguments, uninterpreted like `select` and
`store`: the rule classes never evaluate it, so no step can rely on what a
read of it returns, and the domain atom is an argument, so an array of one
domain never binds to one of another (`arena-check-const-array.test`).

Naming. An atom's `text` in the log and its name in the files are the
same printing of Expr's name term (ExprToZ names a constant's z3 symbol
the same way, `ExprToZ.def`, `FDECL`). Foreign operators are bound by
symbol, as uninterpreted functions. The only rule that looks at them is
congruence, which holds in every interpretation, so a foreign name that
means something else in SMT-LIB than in Expr cannot make a wrong claim
pass.

#### The SMT-LIB binding (removed)

The checker first bound the log to SMT-LIB dumps as z3 prints them. It
compared conjunctions of canonical terms and modelled z3's printer (the
splicing of `pp.flat_assoc` by sharing, ExprToZ's binary chains, the sum
mode of `--solver-nary-sums`), with its own SMT-LIB reader: about 470
lines of trusted code. It was removed because it was complex and because
it could not fix the sort of a foreign node: a dump's `select` of an array
of bv16 elements was read as sort `?`, so a log could call it bv8 and
slice it as if `extract 7 0` were the identity, or leave it `?` in an
`ite` of sort bv8, and claim two non-equivalent queries equivalent
(`arena-check-legacy-sort.test` keeps those logs; against term files they
fail `d.sort`). SMT-LIB dumps can still be written for solvers
(`--arena-dumps=smt2`); they are outside the certificate.

### Rule classes

An `e` step's rule label is untrusted. Its class is what the checker checks:
the step's `class` field if it has one, else the label's first
dot-separated component when that is a class name (`eval.fold` is `eval`,
`ac(bvadd).sort` is `ac` with parameter `bvadd`), else `RULE_TABLE`, a map
from labels to classes that P3 fills for the rewriter's rule names. A label
with no class fails `e.rule-unknown`, unless the label is given to
`--allow-unchecked`.
Then the step is trusted, counted in `unchecked:`, and the verdict is
`partial`.

A class is a function `(checker, step, parameter)` in `RULE_CLASSES`. It
returns nothing when the fact holds, or what differed plus detail lines. It
reads the checker's state (find, values, the `d` structure) and never
changes it. Implemented:

- `cong`: a and b are already in one class (congruence and transitivity).
  On failure it names the first argument pair that is not equal;
- `eval`: both sides have one constant value. A node's value is its class's
  constant (a numeral or `true` / `false` in the class), or the operator
  applied to its arguments' values, in SMT-LIB semantics, with numerals mod
  2^w: `bvudiv x 0` is all ones, `bvurem x 0` is x, shifts by w or more give
  0 or the sign fill, `bvsdiv` / `bvsrem` / `bvsmod` as SMT-LIB defines them
  through the unsigned operations. An `ite` takes the branch its constant
  condition picks. Values are memoized per node. The arithmetic is checked
  against z3 at widths 1-9 by `arena-check-eval.test`.

P3 added `ac(op)`, `lin`, `slice` and `bool` and the replay of rule
programs (see "P3: BV slice", "Checker"). Hints are checked to be earlier
facts. No class needs them, because each reads the closed union-find.

`subst` decides the elimination of a defined symbol inside
a conjunction: a = and(a_1..a_n) and b = and(b_1..b_n) of one arity, and
the step's witness `adv` is `[k]`, the index of the defining conjunct
(explicit, so the check is one pass). a_k and b_k must be in one class.
a_k gives the hypothesis pair: (p, q) for `= p q` or `iff p q`, (l,
false) for `not l`, else (a_k, true). Every other pair a_i, b_i must be
equal under the hypothesis (eqh): one class or one constant, the
hypothesis pair in either order, or one head (operator, parameters) and
sort with pairwise eqh arguments of the current structure. eqh is
memoized per node pair, so a shared DAG costs the pairs met, not its
paths. Soundness: if a_k is false, a and b are false (b_k is a_k's
class); if it is true, the pair is equal and eqh's pairs are equal by
congruence. So a = b holds without assumption, and the claim is the
plain q claim. The one-head comparison counts `iff` and `=` as one
operator; the Lean class does not, and such steps go to its fallback.
The class is the base for contextual simplification
(or, =>, ite) later; `arena-check-subst.test` pins it.

`cmp` decides comparisons with numerals ("Comparisons with numerals",
"The class cmp"): a and b are not / and / or of comparisons (an order, =
or distinct) of a numeral with a view of one base term, decided over
every value of the base by a bit-serial automaton per comparison.
`arena-check-cmp.test` pins it, with a differential against truth tables
at widths 3 to 6.

### Failure report

A rejected log prints one line, then optional detail lines and the verdict:

```
error: [e.eval] line 16 e 0: rule eval.fold [eval]: a = node 2 (bvadd bv8) evaluates to 1, b = node 112 (num bv8) to 7
verdict: rejected
```

The line names the kind (a stable tag), the log line, the step and its id,
the rule label and class for an `e`, and what differed. Binding failures
name the first node pair of the log and the file that differs (operator,
sort, parameter, number of arguments). The kinds are listed by `--agent`.

Exit status: 0 ok or partial (also `-h`, `--agent`); 1 rejected; 2 usage
error (bad arguments, a missing file, a file that is not a term file).
Any other exception, such as a `MemoryError` or a checker bug, prints `error: [internal] <exception>` and
`verdict: rejected`, exit 1: it never passes as ok.

### Complexity

n is the number of nodes, E the number of argument edges.

- Union-find with path compression and union by size, plus a signature
  table with per-class use lists. A use moves to the larger class, so it
  moves O(log n) times per argument, and each move recomputes the user's
  signature, O(arity). Total: O(E log n) for bounded arity; a node of
  arity k whose argument classes all merge costs O(k^2 log n), so wide
  n-ary sums are the expensive case.
- Derived patches: one move per current use slot of the replaced or merged
  node, the same work the arena does. An `x` costs O(arity) to drop the
  node from its arguments' user lists.
- `eval` is memoized per node.
- The binding is linear in the term files and the root cones (above).

Measured (Python 3, a shared machine, wall time and peak RSS of the whole
run):

| input | steps | total | of which binding |
|---|---|---|---|
| logs of one `eval` fold and one `x` per sum, unbound | 40k / 160k / 640k | 1.75 / 5.9 / 23 s | none |

Steps cost about 36-60 µs each, linear. Memory is about 4 KB per node,
mostly Python dictionaries, also linear. The measurements of the removed
SMT-LIB binding were dropped with it; the terms binding of the `share`
scenario (a sum doubled 40 times, a chain of 20000 sums) runs within the
limits of `arena-check-scale.test`. The checker's speed is not a goal of
P2.

The log reader (`read_json_log`) is the only format-aware code. It yields
`Step` records, so a compact log format replaces one function.

### Answers (P2)

- **What binds the log to the query?** The checker reads both term files
  itself. The input roots' `d` cone and the output roots' derived current
  cone must be, as trees, the files' roots. `q`'s pairs must be in one
  class. (P2 answered this with SMT-LIB dumps and a model of z3's printer;
  that binding is removed, "Binding the log to the queries".)
- **What does a failure report?** One line: kind, log line, step and id,
  rule, and what differed (values, the first unequal argument, the first
  differing node pair of a binding), then optional `detail:` lines.
- **Do merges need an explicit `cong` record?** No, not for this checker.
  Congruence closure derives the equality of a merge, and the `x` rule
  checks that the node and its survivor (`into`) are in one class. A `cong` record is for a checker without closure, such as the
  small Lean-verified checker of the elaborated log. P5's backward pass
  should emit it there, not the arena. An explicit `e` by `cong` is accepted
  today and costs one find.

### Open items

- The arena must move every use of a on `replace(a, b)`. A replace that
  moved only some uses would make the derived current structure differ
  from the arena's, and the output binding would fail. That is a
  completeness limit, not a soundness one.
- Foreign operators with parameter children (`rotate_left`'s amount, a
  `UINT`) bind as `app`s whose parameter is an atom of sort `other`
  (`sea-arena-test emit foreign`).
- Expr's type checker gives `bvredor` its argument's sort (z3: bv1;
  `ExprOpBv.hh`, `typeCheck::bvType::Unary`), so a query that compares it
  with a bv1 term is ill-sorted in the term files (`d.sort`): the writer
  asks that type checker. The `foreign` scenario puts it under an extract.
- Outside the certificate: the SMT-LIB dump of an n-ary Boolean `xor`
  keeps its first two arguments only (`ExprToZ.def`, `BoolOpKind::XOR`
  takes `zargs[0]` and `zargs[1]`; read, not run).

## P3: BV slice

Code: `include/sea/Expr/Arena/Machine.hh` (instruction set, rule table,
interpreter, scheduler, engine), `lib/Expr/ArenaMachine.cpp`,
`lib/Expr/ArenaBvRules.cpp` (the rules), `include/sea/Expr/Arena/
ArenaCompare.hh` and `lib/Expr/ArenaCompare.cpp` (the comparison with the
current rewriter), `utils/arena-check.py` (check mode and the four new
classes). Front ends: `sea-rewrite-bench --arena [--arena-log=P]` on the
synthetic families, `sea-vc --x-arena-compare [--x-arena-log=P]` (hidden)
on the query at the place of `--x-rewrite-bench`. Tests:
`test/Expr/arena-bv.test`, `test/VC/arena-compare.test`, `sea-arena-test`
(`test: rules`).

The slice is what `SeaMRewriteConfig::doRewrite` runs on plain
bit-vectors under `--simplify` without memory rules: BvRules' extract /
concat / extension, AC, equality, ite and implication rules, and the SeaM
rules that come first for their operators (ite, not, distinct, bvsub, the
flatten / fold / sort of bvadd). Not ported: SeaM's compare decisions
(`decideEq`: `cmp.refl`, `cmp.bvnum`, `cmp.ite-push`, `cmp.cancel`,
`cmp.same-base`), its views of pointers into registered objects
(`view.offset-sum`, `sub.same-base`, `sub.ite-same-base`,
`add.pull-ite`), and the bases-first order of sums (the arena has no base
flag). Each shows in the comparison below. (`cmp.ite-push` was ported
later, with identity and numeral decisions: "cmp.ite-push" below.)

### Rules as programs

A rule is data: a root operator, a checker class, schedule facts, and
either a program or a builtin. A program has four strata, in this order:

- structure (checked): `op`, `arity`, `arg`, `argi`, `args` (a list
  register), `width`, `hi` / `lo`, `num`, `same`, `len`, `sub`, `elem`, and
  `pick` (an argument index: the search tries each and writes the chosen
  one to the advice tape);
- Int guards (checked): `iconst`, `iadd`, `isub`, `imul`, `ishl`, `ishr`,
  `ineg`, `imod`, `isext`, `ieq`, `ine`, `ilt`, `ile`, on unbounded
  integers;
- search-only tests, skipped by the checker because soundness never rests
  on a failed match: `nsame`, `notop`, `opin2`, `keylt`;
- the right-hand side: `mk` (an operator over node and list registers,
  find-or-make; `collapse`: an n-ary result of one argument is that
  argument), `mknum`, `mkbool`, `result`.

Registers: 16 node, 16 Int, 4 list; n0 is the matched node. `RuleSet::
finish` checks register ranges, the stratum order, that the right-hand
side does not overwrite a register of the match, and derives the wake
entries and the hashcons need (below). The rule file is the table as JSON
(`RuleSet::json`); the log header carries its FNV-1a hash.

The table has 63 entries for 36 labels: 54 programs (27 labels) and 9
builtins (the other 9 labels, plus `bv.eq.low-zero` and
`bv.eq.low-zero2`, which the linear builtin logs).

| label | root | kind | class | gate | pre | measure | hashcons | search-only |
|---|---|---|---|---|---|---|---|---|
| `ite.true`, `ite.false` | ite | program | bool | never-raises | any | size | | |
| `ite.same` | ite | program | bool | never-raises | any | size | yes | |
| `ite.bool` | ite | program x2 | bool | never-raises | any | size | | |
| `ite.neg-cond` | ite | program x2 | bool | never-raises | any | size | yes | |
| `bool.ite-neg-cond` | ite | program | bool | enabler-only | any | neg | | |
| `bool.ite-and-or` | ite | program x6 | bool | never-raises | any | size | yes (2) | |
| `bv.ite-merge` | ite | program x2 | bool | cost-gated | any | size | yes | `nsame` |
| `bool.ite-same-cond` | ite | program x2 | bool | never-raises | any | size | yes | |
| `bv.eq.refl` | = | program | bool | never-raises | any | size | yes | |
| `bv.eq.bool` | = | program x6 | bool | never-raises | any | size | | |
| `bv.eq.ite-const` | = | program x8 | bool | never-raises | any | size | | |
| `bv.eq.linear` (+ low-zero, low-zero2) | = | builtin | lin | cost-gated | kids-normal | size | yes | |
| `bv.eq.order` | = | program | bool | enabler-only | any | order | | `notop`, `keylt` |
| `cmp.neq` | distinct | program | bool | enabler-only | any | size | | |
| `bool.neg` | not | program x3 | bool | never-raises | any | size | | |
| `bool.neg-ite` | not | program | bool | cost-gated | any | neg | | `opin2` |
| `bool.and`, `bool.or` | and, or | builtin | ac(and), ac(or) | cost-gated | kids-normal | nest | yes | |
| `bool.impl` | => | program x5 | bool | never-raises | any | size | yes (1) | |
| `add.normalize` | bvadd | builtin | ac(bvadd) | cost-gated | kids-normal | nest | | |
| `sub.self` | bvsub | program | lin | never-raises | any | size | yes | |
| `sub.const` | bvsub | program | lin | enabler-only | any | size | | |
| `bv.extract.num` | extract | program | eval | never-raises | any | size | | |
| `bv.extract.full`, `bv.extract.extract` | extract | program | slice | never-raises | any | size | | |
| `bv.extract.concat` | extract | builtin | slice | never-raises | any | size | | |
| `bv.concat.flatten` | concat | program | slice | cost-gated | any | nest | | |
| `bv.concat.num` | concat | program | slice | never-raises | any | size | | |
| `bv.concat.merge` | concat | program | slice | never-raises | any | size | yes | |
| `bv.zext.num`, `bv.sext.num` | zext, sext | program | eval | never-raises | any | size | | |
| `bv.ac.mul` | bvmul | builtin | ac(bvmul) | cost-gated | kids-normal | nest | | |
| `bv.ac.and`, `.or`, `.xor` | bvand, bvor, bvxor | builtin | ac(op) | cost-gated | kids-normal | nest | yes | |
| `cmp.ite-push` (appended later) | = | builtin | bool | cost-gated | any | size | yes | |

Which rules fit the instruction set:

- Every fixed-shape rule is a program: the numeral folds, the identities of
  ite, `=`, `not`, `=>`, `distinct`, `bvsub`, extract of extract, the full
  extract, and the three concat rules. The concat rules fit because of
  `pick` and list registers: one nested concat, one adjacent numeral pair,
  one adjacent extract pair per firing, at the position `pick` chose. BvRules
  does all of them in one pass; the result is the same normal form after
  more, smaller steps.
- Builtins, each a loop over a variable number of arguments: AC flatten /
  fold / sort / dedup / cancel (`bv.ac.*`, `add.normalize`, `bool.and`,
  `bool.or`); the extract-of-concat loop over the parts and their widths;
  the linear equality (multiset difference by node identity, the
  orientation by sorted keys, the low-zero analysis).
- On the corpus sample below, builtins made 75% of the firings (23.5k of
  31.4k), nearly all `bv.ac.and`, `bool.and`, `bv.eq.linear`,
  `add.normalize`, `bool.or`. Each is decided by a class (`ac(op)`, `lin`,
  `slice`), a procedure whose result a checker class decides without the
  procedure, so this is not the "machine is a wrapper" case.

Guards that resisted the vocabulary, and why:

- SeaM's `ite.same` asks `sameAddr(t, e)` (equal values through canonical
  pointer views); on plain bit-vectors the program asks node identity
  (`same`). A decision procedure, not a guard.
- `bv.eq.ite-const` needs eight programs and `bool.ite-and-or` six: there
  is no disjunction of guards and no symmetry (either side of `=`). Each
  program is one case of the C++ if-chain.
- `bool.neg-ite` pushes `not` into an ite only if an arm is a literal or a
  negation: a disjunction over two registers, `opin2`. It is a
  profitability test, so search-only.
- `bv.ite-merge` asks `d != c`, and `bv.eq.order` asks "neither side is a
  sum or a numeral" (else the linear builtin owns the equation): negative
  tests, priorities. Search-only.
- `bv.eq.order` orients by the term order (`keylt`). Keys are not in the log, so
  the checker cannot replay that test; it does not need to, since a swap
  of `=` is sound either way.
- The linear builtin's choices (orientation by `linearSwap`, low zero bits
  three levels down) are procedure, and so is every AC sort. The `lin` and
  `ac` classes decide those steps without the procedure.

### Candidates, engine, scheduler

Rules propose; only the engine commits. `Machine::match` runs a program up
to its right-hand side and returns a `Candidate` (rule id, root, bind, adv,
class); nothing is built. The engine opens a speculation, runs the builder
(`Machine::build`: the match replayed from the advice, then the right-hand
side; or the builtin), and asks the scheduler to accept. A candidate that
changes nothing (an identical rebuild, a builtin that finds nothing) or
that the scheduler rejects is dropped with its speculation: no node, no
key, no log step. An accepted one is committed (`commit`, `replace`,
`collect`); the engine queues the committed nodes itself (no `RW_n`), wakes
the users the wake table names, and reports fanout events.

`Scheduler` (`Machine.hh`) has `start`, `next`, `candidates`, `accept`,
`normal`, `added`, `woken`, `fanoutDropped`. `PortScheduler` is the
current rewriter's behaviour as one policy: bottom-up by rank, ties by
id (the import's post-order, then creation order); a node's rules in
table order (the doRewrite if-chain, then the
textual order inside each BvRules function); every candidate accepted; the
first match fires. A test scheduler that rejects everything leaves the
input Expr, the term keys and the log (no `e`, no `x`) as they were
(`test: rules`).

Wake table: for each rule, the operators of the nodes its program tests at
depth 1 (`wake1`) and of the depth-1 nodes whose own arguments it tests
(`wake2`), derived from `op` and `num` instructions on registers read
through `arg` / `argi` / `elem`; `same`, the negative tests and `keylt`
set `wakeAny`. Builtins declare theirs. When `replace(a, b)` patches a user
u, u is woken if its operator's rules test b's operator at depth 1 (or
wake on any change), and u's users if they test u's operator at depth 2.
A hashcons merge wakes every user of each survivor.

Fanout events: `Arena::setFanoutWatch(1, sink)` reports nodes whose fanout
drops to 1 through a kill, not counting the kills that end a speculation.
No rule of the slice reads fanout, so the port policy ignores them; the
engine counts them (`fanout-events`).

Rounds: the scheduler's nodes until it has none, then a hashcons pass;
merges wake their survivors' users and start another round. On the
families one round suffices except where patches make users equal (mixed:
two rounds, one merge).

Counters of the roots' cones (`coneCounters`): nodes, edges,
adder-equivalents (w * (arity - 1) per bvadd, w per bvsub), sums with
fanout above 1. On `sum-chain` N = 300 the flatten takes adders from 19.2k
to 2.89M and shared sums from 299 to 0, in both rewriters.

### Rules and schedules

The rule table records what a scheduler may assume (declared, not
checked yet): gate (never-raises / cost-gated / enabler-only), argument
precondition (any / kids-normal), the component of the set's measure the
rule decreases (lexicographic: size, nest, neg, order), required
precedences, and the hashcons need. The classification is a first one and
untuned; the table above lists it.

The entanglements of schedule and rules, as met in the port:

1. Normal kids. The AC builtins, `add.normalize` and `bv.eq.linear` read
   one level of nesting; that is complete only bottom-up. Declared
   `kids-normal`; the port policy's rank order provides it.
2. `RW_n`. Gone: the engine queues the nodes a commit made, and the rank
   order puts their arguments first. No rule states a depth.
3. Enablers. `bv.eq.linear` cancels common terms by node identity, so it
   finds them only after flattening; flatten is classed cost-gated, and a
   policy that gates it must still give the equality its enabler.
4. Orientation. `bv.eq.order` and the orientation inside `bv.eq.linear`
   terminate because the term order is a strict total order of nodes (and
   `linearSwap` a function of the equation). The one required
   precedence in the table is `bv.eq.order` after `bv.eq.linear`; the
   order rule's search-only guards repeat it, because the two orientations
   could otherwise undo each other.
5. Order keys were history (fixed: "Structural order keys"). AC order
   followed creation keys: import post-order, then
   creation order of committed nodes. A fresh arena on the output assigns
   new keys and re-sorts: on the corpus sample 18 of 80 outputs are not a
   fixpoint under re-import (99 firings in all); on `mixed` (N = 5000) a
   fresh arena needs 6 runs to settle (415, 114, 24, 4, 4, 1 firings).
   In one arena the output is a fixpoint (`test: rules`). The current
   rewriter has the same property with Expr ids (P0: a query read back from
   its dump fires 124 rules).
6. Priority as position. The table order is the port policy, and it
   copies the if-chain, including SeaM-before-BvRules for ite. Only (4)
   is declared as required; whether any other order changes a normal form
   is not tested (a lint that runs two policies with permuted free
   priorities and compares normal forms modulo AC is not built).

### Log and checker

An `e` step of a rule firing carries `rule` (the label), `rid` (index in
the rule file), `class`, `bind` (the node registers of the match), `adv`
(the advice tape: pick indices; the AC builtins' witness, the position of
each kept term in the one-level flattened arguments of a) and `hints`
(empty in the slice). The header carries `"rules":"fnv1a64:<hex>"`.

`arena-check.py --rules <file>` checks the hash and replays each step with
a rule id: the program runs in check mode on a's current structure (the
checker derives the same patches as the arena, so `arg` reads the same
arguments); `pick` reads the advice; search-only instructions are skipped;
`mk` does not build, it looks up the signature (operator, parameters,
argument classes) among defined nodes, which is matching the right-hand
side against b by congruence; `result` must be in b's class; the node
registers must equal `bind` by class. The step's class runs as well: it is
the soundness check of the rule. With `--no-programs` only classes run.
A program step needs `bind`, and its length must be one more than the
largest node register the left-hand side writes. Under `--rules` a step
without `rid` is not replayed and is counted in `programs: ... unchecked=`.
The rule file's `search` flag is not trusted: only `nsame`, `notop`,
`opin2` and `keylt` are skipped; the flag on another instruction fails
`e.program`. An `e` step whose patch would make a cycle (b reaches a through
the current structure, as in `x = x + 0`) fails `e.cycle`; the class checks
refuse a cycle they meet as well.

A rejected candidate leaves no steps, and node ids in a log may have gaps
(a committed speculation's dropped nodes before its last kept one; the
`speculation` scenario of `arena-check.test` has them); the checker needs
fresh ids only.

The classes (each a decision procedure over the closed union-find and the
current structure; none trusts the rule). Each reads a constant with its
sort (3 of bv8 is not 3 of bv16, true is not 1 of bv1). A class constant
of another sort, a compare of values of two sorts and a numeral as a
truth value are refused as `e.sort`; sides of two sorts are refused by
the class itself (`e.<class>`); an evaluated node whose arguments have
sorts its operator does not take is refused as `d.sort`. A log's d and e
sort checks refuse these first
(every node of a bound run has a known sort); the classes check them
again because they also run on other structures (the views of an
elaborated log):

- `ac(op)`: both sides flattened through op, numerals folded, then op's
  laws: unit, zero, idempotence (and, or, bvand, bvor), pair cancellation
  (xor, bvxor), x with not x (and, or); compared as multisets or sets of
  classes. The witness, when present, must name b's terms at those
  positions of a.
- `lin`: linear forms mod 2^w through bvadd, bvsub, bvneg, bvnot (read as
  -x - 1, two's complement) and bvmul by a numeral. For an equation, b
  true, false (a nonzero constant, or refuted by low zero bits: every term
  of l - r has z low zero bits by a structural lower bound, and its
  constant does not), or an equation with the form of l - r up to sign.
- `slice`: segment lists (constant bits and slices of terms by class)
  through concat, extract and the extensions. Boolean sides are
  equations against a constant, read as sets of bit literals ("Equations
  of extensions").
- `bool`: first the push check below; else a decision tree over the
  Boolean atoms met while evaluating both
  sides; ite of any sort evaluates to a leaf's class or constant; `=` is
  true on one class, false on two distinct constants (of one sort), else an atom keyed
  by the unordered pair of values. Nodes deeper than D from a or b are
  atoms (one treatment per node), D = 1..6. At each depth the class tries
  twice: first the nodes within depth D + 1 of both a and b are atoms too
  (a subterm both sides share, such as a wide condition, is not
  expanded), then they are opened; the first try runs only when some
  shared node would be opened, and the second runs when the first fails or
  did not run. At most 4096
  assignments per try, at most 12 tries. Treating a subterm as a free
  atom loses completeness, never soundness: if a = b holds for every
  value of the atom, it holds for the subterm's value. A step true only
  by the structure of a shared node is accepted by the second try when
  that fits the bound, rejected otherwise (`arena-check-bool-shared.test`).
- `subst`: and(a_1..a_n) = and(b_1..b_n) by substitution of the
  defining conjunct a_k (`adv` [k]), kept in both: see "Rule classes".
- `cmp`: Boolean combinations of comparisons of one base term's views
  with numerals: see "The class cmp".

Mutations (`arena-bv.test`): a step of each class whose b is a fresh atom
is rejected by the class alone (`--no-programs`) and by the program; a
corrupted `bind`, `adv` or `rid` is rejected by the program check; a
tampered rule file fails the hash; a forged `ite(c, t, e) = e` by
`ite.false` is rejected by the program; with `ite.false`'s test of c
dropped from the rule file (hash made to match) the program replays it and
the `bool` class rejects it. A log in which `not f(x) = false` for a
foreign Boolean of unknown sort is rejected; an earlier version of the
`bool` class accepted it (it took a value of unknown sort as a truth
value), found on the corpus sample.

Are six classes enough? For this slice, yes: every step of the slice is
decided by one class (`cong` is not used by any rule; hashcons merges are
`x` steps with `into`). Three things were needed beyond the first sketch:
`bool` needs abstraction depth to stay small on large Boolean sides
(`bv.eq.order` over big conjunctions), `ac` needs the complement law for
and / or, and `lin` contains a small analysis (low zero bits) that could be
a class of its own if more rules refute equations by divisibility.

### Comparison with the current rewriter

Verdicts (`ArenaCompare.hh`): `identical` (the same Expr), `ac-order`
(equal by hash, `acHash`, modulo the order of AC arguments, of the sides of
`=`, and linear equations up to sign), `order-cascade` (not so, but both
outputs become so by hash after the arena re-runs on each with fresh keys),
`differ`. For `differ`
each rewriter runs on the other's output and the firings are listed.

Synthetic families (`sea-rewrite-bench --arena`):

| family | verdict | why |
|---|---|---|
| sum-chain, sum-dag, bytes, ac | ac-order | term order only |
| bool | differ | `cmp.ite-push` / `cmp.refl` (not ported) turn `ite(c, x, y) = x` into `c or (y = x)`; BvRules' ite rules then fire on that |
| mixed | differ | the same, plus order cascades |

Corpus sample: 8 smoke-tier jobs per suite (every k-th job by name), each
in the default mode and with `--seam-simplify=0`, 80 runs:

| | identical | ac-order | differ |
|---|---|---|---|
| default (40) | 8 | 31 | 1 |
| `--seam-simplify=0` (40) | 4 | 16 | 20 |

Every `differ` run has firings of unported rules on the arena's output:
the compare decisions (`cmp.refl`, `cmp.bvnum`, `cmp.ite-push` in 20 of
21, `cmp.same-base`, `cmp.cancel`) and, with `--seam-simplify=0`, the views
of registered objects (`view.offset-sum`, `sub.same-base`,
`sub.ite-same-base`, `add.pull-ite`), which need the base registry. The
arena, run on the current rewriter's output, fires only order rules
(`bool.and`, `bool.or`, `bv.eq.order`, `add.normalize`, `bv.ac.*`) and two
`bv.eq.linear` orientations. None of the 21 is an order cascade. So the
differences are: rules not ported (the compare decisions, the base views),
and term order (by design, `ac-order`). None is a rule that behaves
differently.

The logs of all 80 runs check except two: their input dump has `(as const
(Array ...))`, which the checker's SMT-LIB reader did not take then (the
term files now carry it as an `app`, "Binding the log to the queries").

`cmp.ite-push` with decisions limited to node identity and numerals is a
pure bit-vector rule (`bv.eq.ite-const` is its two-numeral case); porting
it would remove most of the `differ` runs (done: "cmp.ite-push" below).

### Cost (coarse)

One run each, wall time of the whole compare's two parts (arena: import +
rewrite + export), Release build, shared machine:

| family | N | input nodes | current | arena |
|---|---|---|---|---|
| sum-chain | 100 / 400 / 1600 | 402 / 1.6k / 6.4k | 0.008 / 0.10 / 1.33 s | 0.004 / 0.043 / 0.31 s |
| sum-dag | 1k / 10k / 100k | 3.4k / 32k / 314k | 0.029 / 0.29 / 1.97 s | 0.017 / 0.18 / 2.51 s |
| bytes | 1k / 10k / 100k | 18.5k / 180k / 1.8M | 0.061 / 0.58 / 4.4 s | 0.073 / 0.41 / 4.2 s |
| bool | 1k / 10k / 100k | 14k / 140k / 1.4M | 0.056 / 0.59 / 4.0 s | 0.049 / 0.32 / 3.1 s |
| ac | 1k / 10k / 100k | 10k / 100k / 1.0M | 0.039 / 0.44 / 3.1 s | 0.038 / 0.24 / 2.3 s |
| mixed | 10k / 100k / 1M | 12k / 127k / 1.27M | 0.086 / 0.96 / 7.3 s | 0.064 / 0.38 / 4.0 s |

Same order of cost everywhere. The first `mixed` 1M run took 9.8 s in the
arena (rewrite 7.4 s, 33x the 100k run): a killed leaf stayed in
`mkShared`'s leaf index, and the next lookup of its key rebuilt the whole
index. Per-candidate speculations make and drop numerals all the time, so
this was quadratic. The index now keeps every live leaf of a key and a
kill removes it (the find-or-make contract, "another live leaf of the key
is found", is unchanged and tested). Growth is now linear except two
cases: `sum-chain` is quadratic in both (the flatten's output is quadratic
in edges), and the arena's rewrite on `sum-dag` grows 16x from 10k to 100k.
The cause of the second is `mkShared`: without an index it scans the users
of the argument of least fanout, and in `sum-dag` every argument is one of
64 leaves with fanout in the thousands (`Arena::sameKey` and
`mkSharedRaw` take 30% of that process). An open choice for P4: a
structural index kept for the length of a rewrite (opt-in, outside `mk`),
or `mk` in builders with hashcons rounds doing the sharing.

### Design cost of the rule table and wake table

- Writing a rule as a program costs a register allocation by hand and one
  program per case of a disjunction (14 programs for two BvRules
  branches). A small surface syntax that compiles to the instruction
  arrays would remove both; the instruction arrays stay the trusted form.
- Variable arity is the line between programs and builtins. `pick` plus
  list registers covers "one element of an n-ary node and its context";
  anything that looks at all elements together (sort, dedup, fold, cancel)
  is a builtin with a class.
- The stratum rule (no structural test after the right-hand side begins)
  is what lets the engine split match from build and makes a candidate
  replayable from bind and adv.
- The wake table derives cleanly from programs, but AC rules wake on every
  argument change because sorting by key depends on the argument's
  identity; so do rules with `same`. For the slice the table mostly
  filters extract / concat / ite users.
- Declaring the schedule facts was easy to write and impossible to check
  here; the measure and the gate classes are claims until P4 checks them.

### Lock-in

No rule needs Expr: the machine, the rules and the builtins see only the
arena. One client service is needed: the sort of an `Opaque` node
(`Machine::setSortResolver`, the bridge's `resolveSort`), used by `width`
and by `mk` when an argument's sort is unknown.

### Open

- Port `cmp.ite-push` (and refl / numeral decisions) as pure bit-vector
  rules (done for `cmp.ite-push`, "cmp.ite-push" below); the base views
  need a client-supplied base flag.
- `mkShared`'s scan on high-fanout arguments (above).
- AC order is not stable under re-import (above): done, "Structural order
  keys".
- The schedule facts are declared, not checked; a lint that runs two policies
  with permuted free priorities and compares normal forms modulo AC is not
  built.
- `(as const ...)` in the checker's reader: done (an opaque operator
  indexed by its domain).

## P4a: DAG-aware scheduler

Code: `include/sea/Expr/Arena/DagScheduler.hh` and `lib/Expr/ArenaDag.cpp`
(the policies), the costed engine in `Machine.hh` / `ArenaMachine.cpp`
(`CandidateView`, `Potential`, `Rewriter::shadow`, groups), the rules in
`ArenaBvRules.cpp` (`bvSliceDag`), the families in
`include/sea/Expr/DagFamilies.hh`. Front ends: `sea-rewrite-bench --arena
--arena-policy=port|dag|reject [--arena-check-gain]` and `sea-vc
--x-arena-compare --x-arena-policy=...` (hidden). Tests: `sea-arena-dag-test`
and `test/Expr/arena-dag.test`, `test/VC/arena-dag-compare.test`.

Rules propose, the engine builds and costs, the policy chooses an index.
The port policy and its logs are unchanged (byte-identical logs and outputs
on the P3 families).

### Gain by shadow build

A candidate is built in a speculation. Its gain is

    gain = cost(MFFC(a) less the nodes the new cone or the replacement
           still uses) - cost(the tentative nodes reachable from the
           replacement)

computed by a trial dereference over fanout: the tentative nodes already
hold their edges, so the fanout a commit would leave is the current fanout
less the uses of the tentative nodes the commit drops; a node is freed when
that reaches 0 and it is not the replacement. `mkShared` finds live nodes,
so a reused node costs nothing. The speculation is then rejected; the
chosen candidate is built again (deterministic) and committed, and the
engine checks that the second build has the same gain. Most candidates are
now costed without a build ("Dry-run estimators"); the shadow build is the
fallback and the check. A group (several
roots) is costed the same way with every root dereferenced at once.

The cost is pluggable (`Rewriter::setCost`, additive per node; a rule may
carry its own, "Per-rule costs"). The
initial one, `adderCost`, is untuned: w * (arity - 1) for an n-ary AC
operator (bvadd, bvmul, bvand, bvor, bvxor, and, or, xor), w for every
other operator, 0 for a leaf; w is the width of a bit-vector node and 1
otherwise. Under it a concat costs w whatever its arity, so flattening a
shared concat is free.

Per-cone gain against a whole recount: `Rewriter::setCheckGain` recounts
the cost of the roots' cones before and after every commit and stops with
`arena.gain` if the change is not the gain. `sea-arena-dag-test` runs it on
14 families (the eight below and the six of P3) under the DAG-aware and the
port policy, and checks that the gains add up to the cost change. They
agree exactly on every firing. A planted off-by-one in the dereference
(free at fanout 1) is caught at the first firing, and so is a cost that is
not additive (one that reads fanout; the test plants it). So the stop
criterion "per-cone gain disagrees with the recount" is not hit, for this
additive cost. The same mode recounts the potential below and checks the
shadow build's change of it.

### Per-rule costs

A rule may carry its own cost (`RuleDef::cost`, a `NodeCost`; null: the
run's, `Rewriter::setCost`). Its steps are judged by that cost and every
other rule's by the run's: `cmp.slice` and `cmp.range` carry `cmpCost`
("Comparisons with numerals"), and the other rules keep `adderCost`
whether the option `cmp` is on or not. Like `RuleDef::option`, the cost is
search side only: it is not in the rule file, and the certificate does
not change.

Where it is honoured (`Rewriter::costOf`): the shadow build and the
dry-run estimate of a candidate (with the cost's shape cost,
`shapeCostOf`; a cost without one is shadow-built), the bound of
`rejectsByGain`, the rebuild of the chosen candidate, and the check mode
(`setCheckGain`), which recounts the gain and the potential around the
step under the rule's cost. `RewriteStats::gainTotal` sums each step's
gain in its own rule's cost.

Joint views have one cost, the run's. So `RuleSet::finish` rejects
(`arena.rule`) a table in which:

- two rules of one root operator differ in cost: the policy compares the
  gains of a node's candidates;
- a rule with a cost of its own enables follow-ups or is enabled by one
  (lookahead's joint step), or is a group rule.

And `mffc.users` takes no candidate of such a rule into a group (a
group's members are compared by gain, and the group is costed with the
run's cost). The root elimination's estimates (folds, trial) count
`adderCost` throughout. The trial applies the size rules ungated, so it
takes no step of a rule with a cost of its own (`RootElim::normalize`):
with `cmp` on it does not narrow comparisons, whose extracts it would
count at their width (`arena-root-elim-trial.test`, the lin.sum case).

Termination with two costs: each step lowers the potential under its own
rule's cost, so no single Phi covers a run. The argument for the present
table adds a component in front of Phi: N, the multiset of the
comparator widths of the order comparisons (bvult ... bvsge) in the
roots' cones, under the multiset order (well-founded: Dershowitz and
Manna). Two premises:

1. No step judged by the run's cost makes an order comparison: in the
   table only `cmp.slice` and `cmp.range` build one. Such a step lowers
   Phi under the run's cost and leaves N or lowers it (a freed or merged
   comparison; a patch keeps a comparison's width).
2. Every order comparison a `cmp` step makes is narrower than its root's
   comparator, and the root dies (it is replaced at every use). So the
   step replaces one element w of N by elements below w: N drops,
   whatever the step does to Phi under the run's cost.

A hashcons round leaves N or lowers it and lowers Phi, as before. Hence
(N, Phi under the run's cost) drops lexicographically at every step and
merging round. The check mode checks both premises at every commit
(`arena.potential`: "made an order comparison ... under the run's cost" /
"... not narrower than its root's"). A new rule with a cost of its own
needs its own premise of this kind; the fire limit
(`Rewriter::setFireLimit`, `arena.rw-limit`) stays the backstop.

### Termination

Every step the DAG-aware engine commits lowers a potential Phi of the
roots' cones, compared lexicographically (`Potential` in `Machine.hh`;
the cost component is that of the step's rule, "Per-rule costs"):

1. elim: nodes of distinct, bvsub and =>. No rule makes one, so
   `cmp.neq`, `sub.const` and `bool.impl` lower it, whatever they cost.
2. cost: the cost summed over the cones.
3. ops: nodes with arguments.
4. sharedRefs: uses of shared sums, the fanout summed over the bvadd nodes
   of fanout > 1.
5. ranks: the ranks summed. A replacement of lower rank than its root is a
   step toward a smaller term, also when the root's arguments are shared
   (`bv.extract.concat` below a shared concat, `bv.concat.merge` of shared
   extracts).
6. nest: arguments of an AC node (or concat) with the node's operator.
7. negRefs: uses of negations, the fanout summed over the not nodes.
8. leaves: nodes without arguments.
9. order: a vector by rank, each entry the AC arguments out of the term
   order (a numeral last: `orderLess`) and the equations whose sides are
   out of the orientation of `bv.eq.linear` (`linearSwap`, the constant on
   the left) / `bv.eq.order` at that rank; compared from rank 0 up.

The shadow build computes the change of components 1-8 exactly, as global
counts (by construction; the check mode below confirms it where it was
run): the freed and the kept nodes, the fanout of every node whose uses
change (a root's uses move to its replacement), and the nest of the
root's users when the replacement has another operator. Ranks are known
only when no replacement ranks above its root: then `replace` raises no
rank (a root's users rank above it). Otherwise components 5-9 do not
decide, and the step must lower 1-4. The order component is computed only
for a single-root step whose ranks are known. The freed and kept nodes
rank at most the root, and the users whose order may change (the root's
users, and an equation above such a user) rank above it. So the lowest
changed rank among the freed and kept nodes decides. The term order is a
function of the terms: a node's place in it changes only if its cone
holds the root, and such a node ranks above the root, so every other node
up to the root's rank keeps its place and its count, and the kept nodes
are counted by their own terms ("Structural order keys"). For a group,
the order is not argued: a group must lower 1-8.

Admitted means: Phi drops, and a cost-gated rule's gain is >= 0. The
engine stops with `arena.scheduler` if a policy picks a step that does not
lower Phi, so the argument does not rest on the policy. A hashcons round
that merges lowers ops, or (merging leaves only) lowers leaves and changes
none of 1-7, since the users of a leaf keep their ranks. This assumes the
cost of a node depends only on the node (operator, sort, arity, and for cmpCost its first argument's sort, which a patch keeps), not on
its uses, and is nonnegative; `adderCost` is.

Why this terminates: components 1-8 are natural numbers and each admitted
step or merging round lowers Phi. While 1-8 stay equal, only order steps
fire. They change no rank and make no node above the root's rank, so the
order vector keeps a fixed length R + 1 (R the largest rank at the start of
the run of such steps), and the lexicographic order on the naturals to the
power R + 1 is well-founded. A run of the engine has finitely many
firings, merging rounds and group phases that fire. Every other loop
iteration consumes a queued node, and nodes are queued only at the start,
by a firing or by a merge. Assumption: the arena's ranks bound every
argument's rank from above (the rank invariant of `replace`). The check
mode (`--arena-check-gain`, `setCheckGain`) recounts Phi around every
firing and merging round, and stops with `arena.potential` if 1-8 changed
otherwise than predicted or Phi did not drop. `sea-arena-dag-test` runs it
on the 14 families, and also plants a policy that takes any candidate and
one that takes any `mffc.users` group (the engine stops both). On the
corpus it was run, before `mffc.users`, on 392 of 401 sampled input dumps
with no error; the other 9 (the largest stellar `scope-*-K3` and vcc
`hash_table_eq` queries) exceed 600 s because the check recounts the whole
query after every firing, so they were not checked. Without the check mode
the same queries take under a second.

`arena.rw-limit` stays for the port and reject policies (the port fires
every candidate; its termination rests on the per-rule measure claims of
P3, unchecked) and as a backstop against a defect of the shadow build when
the check mode is off. `sea-arena-dag-test` sets a fire limit, so a
regression fails instead of hanging.

What the potential changed against the first version. Before, a step of
gain 0 was compared on a local measure (nodes, references to shared sums,
nest, negations, order) between the nodes it freed and made, and
never-raises and enabler-only steps were admitted at any gain. Fixes found
on the corpus (`--x-arena-compare --x-arena-policy=dag`, all public
suites, both `--seam-simplify` modes):

- A numeral made by a step counted as a node. `bv.eq.linear` on
  `eq(c, m + k)` with `m + k` used by several equations makes `eq(m, c -
  k)`: gain 0, one node more (the numeral), one use less of a shared sum.
  The first measure rejected every such step, so the shared sum stayed (nki
  `sweep-gather-*`: 4946 against the port's 1896). Leaves are now counted
  after the use components: the steps fire, and the result equals the
  port's there.
- A numeral was not counted in the order: a re-sort that moves a folded
  numeral last did not lower the order.
- `bool.ite-and-or` and `bv.concat.merge` (never-raises) had negative gains
  on 53 corpus runs (a not they make that did not exist; a merged extract
  whose parts stay shared). They raise the cost there, so the potential
  does not admit them.

What it does not fix (a limit of per-candidate gain): `bv.eq.linear` on
`eq(m1 + k1, m2 + k2)` with both sums shared makes the new sum `m2 + (k2 -
k1)`: gain -w. When every user of the two sums is such an equation, all of
them together free both sums, which the port finds by firing every step.
No single step lowers the cost, and the per-candidate gain rejects each.
That is the stop criterion "only whole-query costing gets the sign
right", hit on the corpus (below). MFFC groups (below) cost all users of
one shared sum together and find part of it.

The ranks component came from the same corpus: `bv.extract.concat` below a
shared concat replaces an extract by an extract (gain 0, no node and no
use of a shared sum less), and `bv.concat.merge` of shared extracts is
similar. Without a component for the smaller term these never-raises
steps were not admitted.

### The policy

`DagScheduler` keeps the port's node order by rank, ties by the term order
("Term-order ties in the queue"; by id before), and its
rule priorities (table order). At a node, the first candidate that changes
something fires as in the port unless its rule is cost-gated. Otherwise
every candidate at the node is costed (at most `candidatesPerNode`), and
the policy takes the admissible one of highest gain, ties by rule priority.
Rank and term key are equal at one node, so they only break ties among
groups. Admissible means that the step lowers the potential (above), and,
for a cost-gated rule, gain >= 0. A never-raises rule admitted at a
negative gain (only when it removes a distinct, bvsub or =>) is counted
(`rule-negative`); a costed candidate that does not lower the potential is
counted per rule (`rule-no-drop`).

Groups are proposed after the nodes of a round, costed one speculation each
(at most `groupCandidates`), and taken by gain, then (rank, term key, rule
priority) of the first root. The engine skips a group whose roots an
earlier group touched (or whose roots' arguments changed since the
proposal), re-costs each at its commit, and normalizes what a group made
before proposing again. Fanout events wake the users of a node whose
fanout dropped to 1 (a sum that became private is opened by its last user).

What the policy needed to see: the rule (for its gate), the gain, whether
the potential dropped, and the rank and term key of a group's first root.
It did not need fanout, MFFC, node ids, `bind` or `adv`. The rules read
fanout (the private guard below) and the engine computes MFFCs. Nothing
outside the read-only view was needed (not a stop criterion).

### Rules of the DAG-aware set

`bvSliceDag()` is `bvSlice()` with these rules appended (the P3 rule ids
are unchanged):

| label | root | kind | class | gate |
|---|---|---|---|---|
| `add.private`, `bv.ac.private`, `bool.private` | bvadd; bvmul, bvand, bvor, bvxor; and, or | builtin | ac(op) | never-raises |
| `bv.eq.linear-deep` (+ low-zero, low-zero2) | = | builtin | lin | cost-gated |
| `add.extract` | bvadd (group) | group | ac(bvadd) | cost-gated |
| `mffc.users` | the users of a shared bvadd (group) | engine | the members' | cost-gated |
| `lin.sum` (option `lin.sum`) | bvadd, bvsub | builtin | lin | cost-gated |
| `ite.chain` (option `ite.chain`) | ite | program x4 | bool | cost-gated |
| `cmp.slice`, `cmp.range` (option `cmp`) | the eight orders | builtin | cmp | cost-gated, own cost cmpCost |
| `bv.extract.ext` (option `extract.ext`) | extract | builtin | slice | cost-gated |
| `bv.eq.ext` (option `eq.ext`) | = | builtin | slice | cost-gated |

- The `private` variants are the P3 AC builtins opening only arguments of
  fanout 1: they die with their user, so the step never raises the cost.
  This is CanonicalSums' `SharedLeaf` made per node, and fanout events keep
  it current. When an argument of the node's operator stays closed, no
  witness is written: the class checks the step on its own, and the checker
  skips the witness when `adv` is empty.
- `bv.eq.linear-deep` reads through nested sums ("virtual flattening").
  After the one-level cancellation by identity, a sum term of either side
  is opened, recursively, only if its leaves meet the other side's. The
  equation is then built directly (the tail of `bv.eq.linear`), as one `lin`
  step. Nothing is materialized and nothing is nested. Budget: 64 leaves
  per side; over it, the rule does nothing.
- `lin.sum`: canonical linear sums, off unless the machine option is on
  (`sea-terms --rewrite-lin-sums`); see "Linear sums".
- `ite.chain`: ite chains with a repeated arm, on in `sea-terms
  --rewrite=dag` (`--rewrite-ite-chains=false` turns it off; the machine
  option `ite.chain`); see "ite chains".
- `cmp.slice`, `cmp.range`: comparisons with numerals, on in `sea-terms
  --rewrite=dag` (`--rewrite-cmp=false` turns them off; the machine
  option `cmp`), judged by their own cost, cmpCost ("Per-rule costs");
  see "Comparisons with numerals".
- `bv.extract.ext`, `bv.eq.ext`: an extract of an extension read through
  it, and an equation of an extension (or a slice of one) with a numeral
  narrowed to the source; on in `sea-terms --rewrite=dag`
  (`--rewrite-extract-ext=false`, `--rewrite-eq-ext=false`; the machine
  options `extract.ext`, `eq.ext`), judged by adderCost; see "Extracts of
  extensions" and "Equations of extensions".
- `add.extract`: a pair of terms (x, y) that occurs in two or more sums of
  arity >= 3 (or in one, when a live x + y exists) becomes t = x + y, and
  each sum is rebuilt over t. The gain is (k - 1) * w for k sums. It is
  negative for any single sum, so no per-root choice finds it. Iterated,
  pairs grow into larger common parts (t + z). Budget: sums of at most
  `groupArity` (16) arguments propose pairs. The commit is one
  speculation, `commit` with all the new roots, then one `replace` and
  `collect` per root, each logged as an `e` step of class ac(bvadd).

`add.normalize`, `bool.and`, `bool.or`, `bv.ac.*`, `bv.concat.flatten`,
`bv.eq.linear`, `bv.ite-merge` and `bool.neg-ite` are gated by the policy as
declared in P3 (cost-gated).

### The experiment

Families (`DagFamilies.hh`, scale N; the users of the sums are opaque to
the rules, `bvult` against a leaf):

- F1 `fan`: s = x1 + .. + xN, p_i = s + y_i (i < N); `fan-use` also uses s
  directly.
- F2 `prefix`: s_(i+1) = s_i + x_(i+1), every s_i used. P3's `sum-chain`
  (with equalities as users) is the same shape.
- F3 `overlap`: N copies of a+b+c, a+b+d, b+c+e.
- F4 `enabler`: s = x1+x2+x3+x4 shared, `eq(s + y, s + w)` and
  `(s + 3) + 5`; `enabler-partial`: `eq(s + y, x1 + w)` (cancellation only
  through s; s has 4 leaves in even copies, 2 in odd ones).
- F5 `neutral`: `(a + b) + (c + 7) = d` and nested ors, no shared sum.
- F6 `users`: s = m + n + 6 used by `eq(s, a + n + 5)` and `eq(s, b + n +
  5)` (both right-hand sums shared), and s' = x + y + 7 used by s' + 5 and
  s' + 9. Each sum dies only if all its users are rewritten ("MFFC groups"
  below).

Counters of the roots' cones at the end: nodes / edges / adder-equivalents
/ shared sums / largest sum. "in" is the input; "base" is the current
rewriter; "port" and "dag" are the arena policies. All-reject leaves the
input (column "in").

| family | N | in | base | port | dag |
|---|---|---|---|---|---|
| fan | 100 | 403/600/6368/1/100 | 402/10400/320000/0/101 | = base | 403/600/6368/1/100 |
| fan | 1000 | 4003/6000/63968/1/1000 | 4002/1004000/32000000/0/1001 | = base | 4003/6000/63968/1/1000 |
| fan-use | 1000 | 4004/6003/63968/1/1000 | 4004/1005003/32031968/0/1001 | = base | 4004/6003/63968/1/1000 |
| prefix | 100 | 303/500/3200/99/2 | 303/5450/161600/0/101 | = base | 303/500/3200/99/2 |
| prefix | 1000 | 3003/5000/32000/999/2 | 3003/504500/16016000/0/1001 | = base | 3003/5000/32000/999/2 |
| sum-chain | 1000 | 4002/5000/64000/999/2 | 4002/504500/32032000/0/1001 | = base | 4002/5000/64000/999/2 |
| overlap | 100 | 1102/1800/19200/0/3 | = in | = in | 1202/1800/16000/100/3 |
| overlap | 1000 | 11002/18000/192000/0/3 | = in | = in | 12002/18000/160000/1000/3 |
| enabler | 100 | 1404/2100/22400/100/4 | 1103/1800/22400/0/5 | = base | 1103/1500/12800/100/4 |
| enabler | 1000 | 14004/21000/224000/1000/4 | 11003/18000/224000/0/5 | = base | 11003/15000/128000/1000/4 |
| enabler-partial | 1000 | 10002/13000/128000/1000/4 | 9002/12000/128000/0/4 | = base | 9502/12000/112000/500/4 |
| neutral | 1000 | 13002/16000/96000/0/2 | 10002/13000/96000/0/4 | = base | = port |
| users | 1000 | 18006/34000/320000/4000/3 | 17006/32000/288000/1000/3 | = base | 18006/32000/256000/2000/3 |

"= base" for port means the same counters; its verdict against the current
rewriter is `identical` or `ac-order` on every family.

Firings at N = 100 (accepted; rejected = costed, not chosen, counting
revisits), the log's lines, the checker:

| family | port | dag | log lines port / dag / reject | checker |
|---|---|---|---|---|
| fan | add.normalize 100 | none; add.normalize rejected 100 | 706 / 405 / 405 | ok x3 |
| prefix | add.normalize 99 | none; add.normalize rejected 99 | 602 / 305 / 305 | ok x3 |
| overlap | none | add.extract 200 (100 groups of 2); rejected: add.extract 100 (overlapping pairs), add.normalize 200 | 1104 / 1804 / 1104 | ok x3 |
| enabler | add.normalize 400, bv.eq.linear 100, bool.and 1 | add.normalize 100, bv.eq.linear 100, bool.and 1; rejected: add.normalize 401, add.private 100 | 3212 / 2312 / 1406 | ok x3 |
| enabler-partial | add.normalize 100, bv.eq.linear 100, bool.and 1 | bv.eq.linear 50, bv.eq.linear-deep 50, bool.and 1; rejected: bv.eq.linear-deep 100, bv.eq.linear 50 | 1907 / 1457 / 1004 | ok x3 |
| neutral | add.normalize 100, bool.or 100, bool.and 1 | the same (at gain 0, potential drop) | 2207 / 2207 / 1304 | ok x3 |

Corpus sample (`--x-arena-compare --x-arena-policy=dag`, 3 smoke-tier jobs
per public suite, every k-th by name, 15 jobs). Cost (adderCost) of input /
port / dag:

- Identical to port on 13 of 15 jobs.
- `h2fc-wu-stream-reach1`: 21416 / 18724 / 18530.
- `hpack-rd-reach-tsu-loop`: 36303 / 33205 / 30677.
- Never above port. Before the shared-sum component (sharedRefs; component
  2 of the first measure): once above (19380).
- Both DAG logs check (`unchecked: 0`).

Full corpus (every smoke, quick and full job of the five public suites,
default mode and `--seam-simplify=0`, 1612 runs; dag cost against port
cost, runs below / equal / above port):

| version | below | equal | above |
|---|---|---|---|
| first (local step measure) | 687 | 642 | 283 |
| potential, leaves after the use components | 707 | 710 | 195 |
| potential with the ranks component | 749 | 735 | 128 |
| MFFC groups (`mffc.users`) | 759 | 754 | 99 |

The two sample jobs above keep their results (default mode). The success
signal "never above port" is not met on the full corpus. The runs above
port are mostly `--seam-simplify=0` (vcc 48, nki 31, stellar 14,
firedancer 10) and nki `sweep-gather` in the default mode (21). In the
ones examined, the port's advantage comes from cost-gated steps of
negative gain whose effect together frees a shared sum (the limit under
"Termination"): `bv.eq.linear` making a new sum, `add.normalize`
flattening a shared sum into its users.

Success signals (the experiment's criteria, stated here):

- Port equals the baseline modulo AC order on every family: met.
- F1 and F2: DAG-aware adder-equivalents are equal to the input's (linear
  in N), against m * k (F1) and quadratic (F2) for the baseline and the
  port: met.
- F3: strictly below input and baseline (5/6 of them): met.
- F4: the same simplified results as the baseline: `y = w` and `s + 8`,
  with s still shared: met. `eq(s + y, s + w)` needs no virtual flattening
  once flatten is gated: the one-level `bv.eq.linear` cancels s by
  identity. Reading through s matters only for `enabler-partial`. There it
  pays for s of 2 leaves (gain w; fires) and not for 4 (gain -w;
  rejected). The baseline's result there has more adders than the
  DAG-aware one.
- F5: identical to port: met. P3's `bool` family differs from port by one
  shared `and` the policy keeps unflattened (cost 4199 against 4200).
- Corpus: never above port on the sample: met after the shared-sum component.
  On the full corpus: not met (128 of 1612 runs above port; see above;
  99 with MFFC groups).
- One checker, unchanged, accepts the port, DAG-aware and all-reject logs;
  all-reject leaves no `e` step and the exported query equals the input:
  met (`arena-dag.test`).

Stop criteria: one hit on the full corpus.

- Per-cone gain agrees with the whole recount.
- F4 needs no materialized flattening and no nested speculation.
- The policy needs nothing outside the view.
- The checker is unchanged.
- Per-cone costing gets F4's sign right.
- "Only whole-query costing gets the sign right": hit. Steps of negative
  gain that together free a shared sum (under "Termination") put the
  DAG-aware result above the port's on 128 of 1612 corpus runs.

The sample's `h2fc` job was a gain-0 case of the same shape: each step had
gain 0, and the collective win (a shared sum dying) showed only after all
of them. The sharedRefs component settles the gain-0 case; the
negative-gain case needs whole-query costing or a group rule over all
users of a sum.

DAG-aware on the baseline's output: on `fan` the policy, run on the
baseline's flattened sums, extracts the common pairs until it rebuilds the
shared s, and the private intermediate sums are opened again by fanout
events. The compare's settle step reports `order-cascade` for that reason.

Re-import. Within one run the output is a fixpoint of the policy (the
potential guarantees it). Across runs it was not: an exported query read
into a fresh arena got new order keys, and re-sorts of gain 0 (`add.private`)
lowered the order component again. On `prefix`, the DAG-aware policy run on
the port's output and then re-run on each export fired 1-7 such re-sorts
per run and did not settle within 8 re-imports (the settle step's bound).
Fixed by structural order keys (that section).

Cost of the exploration (one run each, only to flag pathologies; arena
rewrite only):

- Linear on overlap, enabler, prefix and sum-dag, at 1.5-6x the port.
- `fan` is the exception: the rejected `add.normalize` candidate is built
  at full arity (N + 1) at each of the N users. So exploration is quadratic
  on fan, like the port's output.
- A budget on the size of a speculative build would bound it (open).

### MFFC groups

`mffc.users` (`Rewriter::proposeUsers` in `ArenaMachine.cpp`) is a group
rule over all users of one shared sum. It exists because the gain of a
single candidate cannot see a shared sum die: a step on one user leaves
the sum alive, so it is credited only with what that user frees, and a
rewrite that makes a new sum (`bv.eq.linear` on `eq(m1 + k1, m2 + k2)`,
`add.normalize` opening a shared sum into its user) has a negative gain
alone even when all users rewritten together free the sum ("Termination",
what the per-candidate gain does not fix).

In each group phase, for every bvadd s of fanout > 1 in the roots' cones
(in the term order), every distinct user u of s gets the candidate, among the
candidates of the existing rules at u, of highest gain alone (ties by rule
priority) whose commit leaves s fewer uses. The candidates of a user are
built and costed once per phase; the shadow build reports the fanout the
step leaves to each shared-sum argument of u. The users that have such a
candidate form the group: one speculation builds every member's
replacement, the shadow build costs all roots at once (s is freed only if
all its uses go, so a group over a subset of the users gets no credit for
s), and a commit replaces each root and logs each root's step as the step
of its own rule (rule id, class, bind, witness). The checker therefore
checks the members as ordinary steps; the group rule's entry in the rule
file is never cited by a step.

Constraints: at least two roots (one user alone is the per-node choice); a
root in the cone of another root stays out, and a group is not built if
a replacement is another root or a new node of the build has another
root as an argument (the replace of one root would patch the other's
logged replacement). Existing nodes over a root are allowed in a
replacement: the commit patches them in place. At the
commit each member is matched again before its build (an earlier group of
the phase may have changed what the match read below the root), then the
group is costed again and must still be admitted: gain >= 0 (cost-gated)
and Phi lowered in components 1-8, as for any group. The check mode
recounts the cost and Phi around every group commit; `sea-arena-dag-test`
plants a non-additive cost that is caught at an `mffc.users` group and a
policy that commits any `mffc.users` group (stopped with
`arena.scheduler`).

Budgets (counters): `groupUsers` (64), a shared sum with more users
proposes no group; `groupNodes` (4096), a group whose build makes more
nodes is dropped; the members' candidates fall under `candidatesPerNode`.
Untuned.

A first version also grew each group to the users of every other shared
sum its members release, transitively (all equations between two families
of shared sums). On the 128 runs above port it changed no below / equal /
above count and lowered the summed cost by 0.01%, with groups of up to 64
roots costed in every phase; it was dropped.

Results. Families: `users` (F6) at N = 1000: the DAG-aware cost is 267999
against the port's 299999; with `groupUsers = 0` (no group) the policy
leaves the input (331999). The other families are unchanged (no
`mffc.users` group fires on them).

Corpus (the 1612 runs of "The experiment"; dag cost against port cost):
below / equal / above port 759 / 754 / 99, against 749 / 735 / 128
without the rule. No run's DAG-aware cost rose. 21 runs moved from above
to equal and 8 from above to below (among them nki
`sweep-gather-N2-D9-K2-pmax2-fmax1-mut-out-col` `--seam-simplify=0` 3005 ->
2349, port 2129; stellar
`part-inb-dead-unroll` `--seam-simplify=0` 69254 -> 59951, port 59645;
nki `gather-hw-N16D8K8-all-mut-src-shift` default 5661 -> 5085 = port).
Every default-mode run is now at or below port. `mffc.users` groups fired
in 121 runs (1246 groups). The summed DAG-aware cost is 45.26M (port
58.56M). On the logs of those two `--seam-simplify=0` runs (re-run with
`sea-rewrite-bench --arena-log` on their exported inputs) the checker,
unchanged, accepts every group step.

Remaining runs above port: 99, all `--seam-simplify=0` (vcc 48, nki 29,
stellar 14, firedancer 8); summed cost 1.222M against the port's 1.201M.
By the steps each run costed and rejected:

- 61 runs keep no more shared sums than the port, and a `bv.ite-merge` is
  rejected. In the one examined (vcc `array_list_init_static2`) it is
  `ite(c, x, ite(d, x, y))` whose inner ite is shared (gain -1, the `or`
  it makes), and the inner ite's other user has no step that drops it, so
  no group over its users frees it. A version of `mffc.users` over
  any shared node with arguments (not only sums) changed none of the 99
  runs' counts (summed cost -0.03%) and was not kept.
- 32 runs keep more shared sums than the port; in 30 of them
  `mffc.users` groups were costed and rejected: their gain is negative,
  because each member makes a sum of its own constant (`bv.eq.linear` on
  38 users of a shared sum in firedancer `step-vs-cancel`: gain -10 * w). Hypothesis (not traced): the
  port's lower cost there comes from the steps that follow on the members'
  results (a second `bv.eq.linear` or `add.normalize` on the new
  equations), which a group of single steps does not cost.
- 6 runs reject only `bv.eq.linear` (4) or `bv.ac.and` (2) steps: not
  examined.

### Open

- The potential: its components and their order are a first choice; the
  per-rule `measure` field of the rule table is not used by it.
- Steps whose collective effect frees a shared sum, each of negative gain
  (the `bv.eq.linear` case under "Termination"): `mffc.users` finds the
  ones where all users of one sum, one step each, pay; groups of steps
  with follow-up steps (the remaining runs above port) need lookahead
  ("Lookahead": rule-declared follow-ups close part of them) or
  whole-query costing.
- `mffc.users` costs every user's candidates once per group phase,
  candidates the node pass already costed; across phases a user's probes
  are reused while valid ("Dry-run estimators").
- Groups are pairs only, greedy by gain, one batch per phase; a group phase
  walks the whole cone.
- No budget on the size of a speculative build (the `fan` exploration
  above); no sidecar decision trace.
- `rejected` counts revisits of a node: a candidate costed twice is counted
  twice.
- The cost: concat at w, leaves at 0, Booleans at 1; not tuned against a
  solver.

## Structural order keys

Code: `Arena::termKey`, `termCompare`, `termLess` (`Arena.hh`,
`lib/Expr/Arena.cpp`, "term order"), the leaf identities of the bridge
(`ExprBridge::leafIdentity`), `rw::orderLess` and `rw::linearSwap`
(`Machine.hh`). Tests: `sea-arena-test` (`termorder`, `notrace`, the
re-import check of `rules`, the fuzz), `sea-arena-dag-test` (the re-import
check of `families`).

The arena used to order nodes by creation keys (import post-order, then
commit order). Normal forms then depended on history: a query exported and
read into a fresh arena got new keys and re-sorted. The rules now read an
order that is a function of the terms.

### The order

- The term key of a node is a 64-bit hash of its term: operator, sort (not
  of `Atom` / `Opaque`), parameter (a numeral's value as written, so `-1`
  and `255` of bv8 stay two terms), the identity of a leaf or foreign
  operator, arity, and the term keys of the arguments. Leaf identities
  come from the client (`LogNames::leafIdentity`): the bridge gives a
  constant's name and sort (two declarations of one name are two leaves),
  another leaf its printed form, a foreign operator its name. Without a
  client the identity is the client key. Two leaves whose identities are
  one text (two non-constant leaves that print alike) have one term key and
  are told apart by their client keys (`leafRank`): there the order is not
  a function of the terms but of the client's numbering. The bridge's
  constants never meet this (name and sort); other leaves that print alike
  would be a client bug or an Expr node kind without a distinct printed
  form.
- `termCompare` compares the node's own operator, sort, parameter, leaf
  identity (by text) and arity first, then the arguments lexicographically
  for `kLexDepth` levels (0 now), then the term keys, and on equal keys
  the structure all the way down (a collision, or two nodes of one term).
  It is a total order on terms; 0 means one term.
- `termLess` breaks the tie between two nodes of one term (congruent,
  not merged yet) by id. They export to one Expr, so the tie shows in no
  output; dedup by node identity in the AC builtins needs a strict order.
- The order the rules use (`orderLess`): the term order, a numeral last.

Cost: one hash per node, computed when a rule first reads the order. A
patch marks the patched user and every user above it stale (the walk stops
at a stale node: its users are stale already, the invariant being that a
cached key's arguments are cached), and the next read recomputes the stale
part of the cone. `tryRules` reads the key of the node it visits, so its
cone is cached and a later patch below it reports the change. Each stale
transition needs a computation before it, so the walks cost no more than
the computations. Leaf identity texts are ranked once (and again when an
import adds a leaf), so comparing two leaves is an integer comparison.

What still uses creation order: nothing that a term depends on. Ids decide
among nodes of one term (the `hashcons` survivor, the `mkShared` hit, the
`termLess` tie), and the port queue breaks rank ties by id (the import's
post-order, then creation order; the DAG-aware queue by the term order
now, "Term-order ties in the queue"). The commit-time keys (`assignKeys`) are
gone; a commit only clears the tentative flag of what it keeps.

### What changed in the engine and the rules

- Stale events. A term key can change while a node keeps its arguments
  (a rewrite deep below), so the order of its users' arguments can change
  without a patch of theirs. `Arena::setStaleWatch` reports each node whose
  cached key goes stale, and the engine wakes its users whose rules read
  the order (`wakeAny`). A node whose key was stale already is not reported
  again: nothing read its key since its users were woken.
- A binary AC node in a rule program's right-hand side is built in the
  order the AC builtins give (`Machine` `mk`). Before, `bool.ite-and-or`
  built `and(c, t)` in a fixed order that happened to be the import order;
  with the term order it is the sorted node half the time, and the DAG
  policy rejected the step when the sorted node existed and the unsorted
  one did not (`bool` family: DAG-aware cost 1272 against the port's
  1260). The checker's `mk` finds a binary AC node in either argument order
  (`lookup` in `utils/arena-check.py`); op(x, y) = op(y, x) holds for each
  of them, and the step's class still checks the step.
- Orientation of a linear equation (`linearSwap`). P + cp = N + cn with
  terms on both sides, d = cp - cn (mod 2^w); the normal form puts d on
  the left side. The first of these decides which side is left:
  1. d = 0: the side whose terms come first in the term order.
  2. one side has a constant: that side; the constant stays with its terms
     (x + 255 = y stays as written: the input's sum is kept, no new sum).
  3. both sides have one: the side with fewer terms takes d, so the larger
     sum stays constant-free (a family S + k_i = T + k'_i shares S).
  4. equal counts: the smaller of d and -d (mod 2^w) stays left; on
     d = -d (2^(w-1)), rule 1.

  A constant moves to the other side only under rule 3 or 4 (both sides
  carried one). The rule is a function of the equation, so the output is
  a fixpoint of it, but two equations that differ only by moving a
  constant (x + 1 = y, x = y + 255) keep two normal forms: the input's
  shape is kept over one canonical form. Before, with creation keys, the
  side whose terms came first by key went left and took the constant; that
  was the written side in most inputs. A first version with the term order
  used rule 4 alone, and moved constants off their side in about half the
  equations: each move makes a new sum, and a big sum with one constant per
  equation is not shared (firedancer `txn-*` under the port: 0.64M ->
  1.17M; sums of 31 terms, each with its own constant, where the old keys
  had put the constant on the 4-term side). Untuned: rule 2 keeps a private
  input sum with its constant where moving it would share the other side
  (vcc `byte_cursor_right_trim_pred`, `ss0`: port cost 3094 with rule 4
  alone, 3734 with rules 2-3, twelve equations x + y + k_i = z); rule 3
  makes a new sum where the larger side's sum with its constant already
  exists and the smaller side's does not. Cost-aware orientation (the
  side whose sum exists stays) would depend on the arena's contents, not
  the term. The potential's order component counts an equation against
  the same rule, and a constant on the right as out of order.
- The queue (`PortScheduler`) breaks rank ties by id, not by term key.
  Reading keys at push would compute them above the frontier, and every
  rewrite below would then walk the whole cone above. (The DAG-aware
  queue now reads them when a rank's batch starts: "Term-order ties in the
  queue".) A hash order also
  processed the `bool` family's siblings in an order in which a candidate
  was rejected before another step made its replacement exist (a gap of
  the policy then: a rejected candidate was not revisited when its
  replacement appeared elsewhere; now it is, "Revisiting rejected
  candidates").
- Group proposals (`add.extract`, `mffc.users`) order the sums by term key,
  then the term order: cheap, and a function of the terms.
- The AC builtins sort by merging the sorted runs of their argument list:
  a node woken because one argument changed costs about one comparison
  per argument.

### Termination

The potential's order component (component 9) counts the AC arguments out
of `orderLess` and the equations out of `linearSwap` / `bv.eq.order`, by
rank. The argument of "Termination" stands with one change in its premise:
a node's term key changes only if its cone holds a patched node, and such
a node ranks above that node. So a step at a root of rank r changes the
order counts only of the freed and kept nodes (rank at most r) and of
nodes above r; the lowest changed rank among the freed and kept nodes
decides, as before. The kept nodes are counted by their own terms (no key
replay). The check mode recounts Phi around every firing; it passes on the
14 families (`sea-arena-dag-test`). Corpus sweep in check mode
(`sea-rewrite-bench --arena --arena-policy=dag --arena-check-gain` on the
401 logged queries of "The experiment", 600 s bound each), at the commit
of the term order with cmp.ite-push: 388 ok, 0 errors, 13 over the bound
(firedancer `txn-*` 3, stellar `scope-*-K3` / `K4` 8, vcc
`hash_table_eq` 2).

### Certificates

AC sort steps carry their witness (the position of each kept term) and the
`ac` class checks it against the multiset; neither depends on the order.
Orientations are not replayed (`keylt` is search-only), and the `lin` class
accepts an equation up to sign. The one checker change is the binary AC
`mk` above.

### Results

Re-import: an output exported and read into a fresh arena, run again.

| | before | after |
|---|---|---|
| `mixed` N = 5000, port: firings on re-import / runs to settle | 425 / 6 | 0 / 1 |
| `mixed` N = 5000, dag | 314 / 4 | 0 / 1 |
| `prefix` N = 100, dag: runs to settle (bound 8) | 8 | 1 |
| families (`rules`, `families` tests): re-import fires | sum-dag 9 (port); overlap 60, sum-chain 14, sum-dag 7, bool 2 (dag) | 0 |

Corpus sample (every 4th of the 1612 runs of "The experiment", 403 runs;
the P3 sample of 80 runs had 18 outputs that were not a fixpoint):

| | port before | port after | dag before | dag after |
|---|---|---|---|---|
| outputs not a fixpoint under re-import | 47 (114 firings) | 0 | 65 (2746 firings) | 2 (25 firings) |
| vs the current rewriter: identical / ac-order / differ | 79 / 277 / 47 | 22 / 334 / 47 | 79 / 249 / 66 (+9 order-cascade) | 22 / 310 / 66 (+5) |
| dag cost vs port: below / equal / above | | | 94 / 309 / 0 | 88 / 310 / 5 |

- `differ` does not change; `identical` moves to `ac-order` because the
  current rewriter orders by Expr ids, which the import order matched for
  terms the rules did not touch.
- The two DAG outputs that still fire on re-import (vcc
  `string_new_from_c_str`, firedancer `txn-mut-datasz-nonstrict`, both
  default mode) fire `bv.eq.linear` / `add.normalize` steps; not examined.
- The 5 runs above port: the DAG-aware cost is unchanged (nki
  `sweep-scatter-N4-D2-K2-*` 9212, vcc `hash_iter_delete`,
  `hash_table_remove`); the port's dropped (nki 9532 -> 8700).
- Cost against the old keys: port lower on 90 runs, higher on 18 (summed
  11.34M -> 13.15M, all of it the firedancer `txn-*` default runs, e.g.
  0.64M -> 1.17M, where the current rewriter has 1.42M); dag lower on 45,
  higher on 17 (summed 7.92M -> 7.96M).
- Orientation rules 2-3 (after cmp.ite-push; the tables above have rule 4
  alone). Full corpus, DAG-aware runs (1612): the port's cost summed
  64.33M -> 55.57M (old keys 58.56M; firedancer `txn-*` 24.20M -> 15.75M,
  old keys 16.86M); the DAG-aware cost 45.25M -> 45.27M; outputs not a
  fixpoint under re-import 79 runs (507 firings) -> 75 (571;
  `bv.eq.linear` 64 -> 160 of them). In the one run examined (firedancer
  `txn-pf-legacy-mut-read`, default mode) the equation's sides are sums
  that a group rule (`add.extract`) rewrote into nested sums with a
  constant each, and the fresh arena takes the step the run did not: a
  hypothesis is the policy gap of rejected candidates above; the others
  are not examined (the gap is closed now: "Revisiting rejected
  candidates").
- DAG-aware cost against the port's, full corpus: below / equal / above
  759 / 754 / 99 with the old keys, 666 / 775 / 171 with the term order and
  cmp.ite-push, 656 / 791 / 165 with rules 2-3. Of the 105 runs above the
  port now and not with the old keys, 82 are runs where the port's cost
  fell (cmp.ite-push, the order; summed 82k) and the DAG-aware policy did
  not take the same steps (cost-gated); in 23 the DAG-aware cost rose with
  the port's unchanged or higher (summed over the 63 runs where it rose:
  12.9k against 45.27M). By family: nki 61, vcc 44, all `ss0` but 15.
- More work for the DAG-aware policy: the input is not in the term order,
  so the arena re-sorts it (on firedancer `txn-mut-programid-zero`'s
  exported input: 21k `bv.eq.order` and 978 `bool.or` firings, against 766
  and 6 with keys that were the import order; 37k firings against 8k), each
  re-sort wakes and re-costs its users, and a term comparison costs more
  than an integer one. Tried and not kept: a pure hash order (re-sorts
  cascade after every rewrite below: 115k firings), lexicographic levels
  1-3 (fewer firings, slower comparisons), checking the order before a
  stale wake (slower than waking).

## cmp.ite-push

Code: `itePushBuiltin` in `lib/Expr/ArenaBvRules.cpp`; the port order
field `RuleDef::before` (`Machine.hh`, `RuleSet::finish`). Tests:
`test/Expr/arena-bv.test` (the `bool` family, the `decide` mutation),
`sea-arena-test` (`rules`: the rule's id and place).

SeaM's `eq` (`SeaMRules.hh`, ITE-EQ) pushes `l = r` into the ites of its
sides when one leaf pair resolves. The arena's rule is its pure
bit-vector part:

- The leaf pairs are SeaM's `eqPairs`: an ite on both sides with one
  condition node pairs the arms, else the ite side is split; at most 4
  pairs (`maxEqLeaves`).
- A pair is decided by node identity (equal), two numerals (their values
  mod 2^w), or true / false; P3b adds `cmp.cancel` and `cmp.congruence` as
  lemma programs whose facts the step cites ("P3b: the matching machine"). SeaM's other decisions read pointer views
  (same base, different bases, size-0 objects, ARM) and are not ported,
  nor are its leaf reductions (`cmp.same-base`, `cmp.cancel` at a leaf) or
  the observation markers.
- The rule fires if a pair is decided. The result is the ite tree of the
  leaf compares, decided leaves true / false; if every pair is decided
  alike, that constant (SeaM's `decideEq` answers that case before the
  push).

It is a builtin, class `bool`, with no rule program, so the class is the
step's only check (a program step replays its program, whose obligation is
proved, and runs its class). The class first checks the step against the
rule's construction, top-down on the current structure: b is an ite on a
condition c (by class) of an ite of l or r, and its arms are the pushes of
the arms that c selects, by `(ite(c, x, y) = r) = ite(c, x = r, y = r)`,
`(ite(c, x, y) = ite(c, u, v)) = ite(c, x = u, y = v)` and `(l = r) =
ite(c, l = r, l = r)`; at a leaf, b is in the class of the node `l = r` (or
`r = l`), or it is the constant the compare is decided to (true on one
class, false on two distinct constants, a cited fact); when b is a constant
and the compare is open, an ite of l or r is split and both arms must
decide to it. Each identity holds in every interpretation of the atoms and
foreign operators, and the check is linear in the trees (memoized on
(l, r, b)). Only when it fails does the class evaluate both sides over the
conditions with its truth table. The truth table alone opened a path
condition that both sides share (an `or` of 16 to 19 conjunctions on
stellar `scope-*` and a vcc job) at depth 2 and gave up after 4096
assignments; the push check never opens a condition, it compares it by
class (`arena-check-ite-push.test`). A rejected step names the first leaf
at which the push failed (`detail: ite-push: ...`). A step with a leaf
decided wrong (an arm's true made false; mutation `decide`) is rejected by
the class, with and without the programs. A decision by a linear difference
(`x + 4 = x + 8`, SeaM's same-base offsets) would need a class that
combines `lin` and `bool`; not done.

Port order: SeaM's `eq` runs before BvRules' `eq` (`doRewrite`), so the
rule is tried first at `=`. It is appended to the table (the P3 rule ids
stay; the DAG set's own rules, appended after the slice, move up by one)
and placed by `before = "bv.eq.refl"`, which `RuleSet::finish` applies to
the per-operator lists. Schedule facts: cost-gated (a shared ite stays, so
the compare tree can cost more than the `=` and the ites it frees), measure
`size`, needs hashcons (identity tests), wakes on any change.

Results. `bool` family: the port's output was `differ` against the current
rewriter (`cmp.ite-push`, `cmp.refl` on the arena's output); now
`ac-order`, both outputs cost 360; the DAG-aware policy reaches 329.
Corpus sample (the 403 runs of "Structural order keys", both commits):

| | port before | port after | dag before | dag after |
|---|---|---|---|---|
| identical / ac-order / differ (/ order-cascade) | 22 / 334 / 47 | 22 / 342 / 38 / 1 | 22 / 310 / 66 / 5 | 22 / 312 / 63 / 6 |
| differ runs where the current rewriter fires `cmp.ite-push` on the arena's output | 43 | 34 | 44 | 41 |
| dag cost vs port: below / equal / above | | | 88 / 310 / 5 | 87 / 306 / 10 |

- The `differ` runs that remain fire, on the arena's output, `cmp.ite-push`
  with the decisions not ported (pointer views, linear differences),
  `cmp.cancel` (36 of 38), `cmp.refl` / `cmp.bvnum` through views, and the
  cascades after them (`ite.same`, `bool.ite-and-or`, AC re-sorts).
- Port cost fell on 23 runs and rose on 7 (summed: about the same); the
  DAG-aware cost fell on 6 runs and rose on none.
- The 5 new runs above port are vcc default-mode runs where the port
  gained 1-4 with the rule and the DAG-aware policy did not take the steps
  (cost-gated, not examined); the DAG-aware cost there is unchanged.

## Dry-run estimators

Code: `Machine::dryBuild`, `PlanNode`, `DryReads`, `estimateProgram`,
`estimateBuiltin` (`Machine.hh`, `ArenaMachine.cpp`), `Rewriter::dryShadow`,
`costCandidate`, `computeProbes`, `Arena::lookupShared`, `lookupNum`,
`coneClean` / `cleanCone`, `termKeyOfParts`. Tests: `sea-arena-dag-test`
(`estimates`), `sea-arena-test` (`lookup-cone`).

The DAG-aware policy costed every candidate by building it in a
speculation and walking the result (shadow build), and recomputed every
`mffc.users` probe in every group phase. A candidate is now costed without
a build, and only the winner is built.

### Estimators

Each rule-table entry has an `estimate` (`RuleDef::estimate`), the
rule's builder run in dry mode:

- A program: the interpreter in count mode (`estimateProgram`). The match
  is replayed from the advice; `mk`, `mknum` and `mkbool` look the node up
  (`Arena::lookupShared`, the search of `mkShared` without the make) and,
  if it does not exist, plan it: a `PlanNode` (operator, sort, parameter,
  arguments that are arena or planned nodes, rank as `mk` gives it), with
  a planned-node id above the arena's. A node planned twice in one run is
  one planned node, as `mkShared` finds the tentative node it made.
- A builtin: its own code in dry mode (`estimateBuiltin`). Every builtin of
  the slice reads a node it made only through the Machine (`opOf`,
  `argsOf`, `numVal`, `sortOf`, `mkBool`; `zeroLow` of a planned sum,
  `numVal` of a planned numeral), so the same code is its estimator: the
  rule-specific analysis (flatten, fold, sort, cancellation, orientation)
  runs once, and its result is planned instead of made. A builtin that
  does not keep to this leaves `estimate` null.
- The group rules (`add.extract`, the `mffc.users` group's commit) have
  none: they are built and shadow-costed as before.

A dry run gives up (and the candidate is built) when it needs what a
planned node does not have: a term comparison that the top level does not
decide (equal term keys: `termLess` would compare the structure, or tie by
id), or a sort that cannot be inferred (the build then stops with
`arena.sort`). The term order of a planned node is its shallow part
(operator, sort, parameter, arity) and its term key, computed from its
parts (`Arena::termKeyOfParts`), as `termCompare` does for a tentative
node.

`shadow` and `dryShadow` are one routine (`Rewriter::shadowOver`) over the
step's new nodes: the tentative nodes of a speculation, or the planned
nodes of a dry run. An arena node's fanout counts the uses by tentative
nodes and not by planned ones; the routine takes those out (`newUses`) and
adds the kept new nodes' uses either way, and the users of a root are its
arena users plus the kept new nodes over it. The cost of a planned node is the
cost function's shape form (`ShapeCost`: operator, sort, arity;
`adderShapeCost` for `adderCost`). A cost given without one disables the
estimators (the planted non-additive cost of the tests reads fanout).

What the policy relies on: the estimate is the shadow build's view, every
component (gain, freed and new cost, components 1-8, ranks known, order).
By construction: the dry run executes the builder's code with the same
inputs; a lookup returns what `mkShared` would return, so the plan is the
set of tentative nodes the build would make; one routine costs both.
Planned nodes skip `Arena::checkMk` (arity, live arguments, sorts under
paranoid mode): only the winner's build goes through it, and in check mode
every candidate's. Checked: the winner is built and shadow-costed before its commit,
always, and a different view stops with `arena.estimate`; under
`--arena-check-gain` every estimated candidate is also built and compared
(label, witness, view, probe fanouts).

### Bound

`Scheduler::rejectsByGain(rule, gain)`: the policy never takes a
single-root candidate of that rule at that gain. `DagScheduler` says so for
a cost-gated rule at a negative gain (its `admit`). The costing computes
the gain first (the new cone and the trial dereference); when the policy
rejects it there, the view is marked `bound` and the fanout and nest
components are skipped. The order part of the kept nodes is still
computed and dropped, so a bound view reads the term keys the full view
reads there; the freed nodes' part is skipped, since their keys lie in the
root's cone, which `tryRules` made current (the only caller that allows a
bound view), and reading a current key changes nothing. A bound view is never admitted,
and a policy that chooses one stops with `arena.scheduler`. The decision is
unchanged: such a candidate was inadmissible with the full view as well,
`enough()` and `choose()` read only admitted views, and the index order of
the others is kept (the view stays in the list). Check mode: the build's
gain is the bound view's, and the policy rejects it at that gain.
`rule-no-drop` no longer counts bound views (it did count them as
costed candidates whose potential did not drop, when it did not).

### Same decisions

Besides the views, a costing can influence later decisions only through
what it leaves in the arena. A dry run leaves none of:

- node ids: a rejected speculation used ids, a dry run uses none. Every
  order that reads ids reads the order of two live nodes (queue ties,
  `termLess` ties, the `mkShared` hit, the `hashcons` survivor), and ids
  of live nodes keep their creation order;
- fanout events: a speculation's kills raise none;
- term keys: the cache's state decides stale events (a key read since the
  last patch is reported once). The dry run executes the build's code, so
  it reads the same keys (a planned node's key reads its arguments' keys,
  as the tentative node's key does), and a bound view reads the same keys
  (above);
- sorts resolved on demand: the dry `mk` resolves the same ones;
- wide numerals: the build interns a value in `m_wide`, a lookup does not
  (an index into a table, compared only for equality).

`sea-arena-dag-test` runs the policy with and without the estimators
(`Rewriter::setEstimates`) on 14 families: the same Expr, the same log up
to the node ids, the same firings, fewer nodes made. On corpus query dumps
the logs are the same up to node ids (gate plan).

### Probe cache

An `mffc.users` probe (a user's candidates, each with its gain and the
fanout it leaves to the user's shared sums) is kept across group phases
and reused while valid:

- the user is cone-clean (`Arena::coneClean`): no argument edge in its cone
  was patched since the probe. A patch marks the patched user and every
  user above it, stopping at a marked node; `cleanCone` clears a node only
  after its arguments, which keeps "a clean node's arguments are clean".
  The probe of a user above clears the marks of its whole cone, so a user
  below whose mark it clears loses its probe then (the mark said a patch
  came after that probe; reusing it stopped the check mode on random
  inputs of the size phase before drop-def);
- what the probe read beyond its cone's structure is the same
  (`DryReads::valid`): every fanout read, every lookup (run again: a
  fanout does not tell, since a re-sort replaces a user of the arguments
  by another), and the users of a root whose users' operators were read;
- every candidate was estimated (a built one read what no record holds).

Term keys: a reused probe would have read the same keys again, all current
(the cone is unpatched, and a node found by a lookup has the same
arguments, since the lookup finds it again), so skipping it changes no
stale event. Check mode recomputes every reused probe and stops with
`arena.probe-cache` if it differs.

### Coverage and results

Counters: `arena.estimate: <rule> estimated= bound= fallback=`,
`arena.probes: computed= reused= estimate-checks=`, `arena.revisits:`
("Revisiting rejected candidates") and `arena.rows:` ("Table sizes")
(sea-rewrite-bench,
`sea-vc --x-arena-compare`). On the slow firedancer and stellar queries
every single-root candidate is estimated (no fallback); `bv.eq.linear` is
mostly bound (cost-gated, negative gain). Probes are reused about half the
time; most invalidations are patches in the user's cone.

The DAG-aware rewrite time drops by up to about a tenth on the largest
queries, not by the factor the shadow builds seemed to cost: the dry runs
alone are about as fast as the builds (lookups dominate both), the bound
and the probe cache earn the rest. A
profile of the DAG-aware run (firedancer `txn-reach-v1`) puts the
speculation, its nodes and the shadow walk at about a fifth of the rewrite
time; the rest is the rules' own analysis, which an estimator runs as
well, and the group phases. The policy runs that analysis about 3.5 times
as often as the port (rule attempts, wake-ups 5x): a candidate it rejects
leaves the node in place, and every change below wakes it again (stale
events). On that query about four in five re-costings of a node came
after its arguments' term keys had changed and gave the views of its
previous costing. An exact skip of those tries was built and measured; it
does not pay (next section).

### Skipping a try that changes nothing (tried, not kept)

A costed try that commits nothing is a function of what it reads from the
arena. The skip: while a try runs, the arena logs every read of state that
changes (alive, arguments, fanout, rank, term keys and comparisons, users,
unknown sorts, lookups, roots), in order; a try that commits nothing is
kept with its log, and the next try at the node is skipped when the log,
replayed, reads the same. An argument list and a term comparison are
checked in constant time by per-node epochs (of the last patch of the
node's edges; of the computation of its cached key, which a patch below
makes stale first). A comparison of a changed term and every lookup are
made again, as the try would make them, so a replay also leaves the
term-key cache as the try would have. The check mode made every skipped try
anyway and found the same views, and on sampled dumps the logs were the
same as without the skip.

It does not pay. Most of the time of the tries that change nothing goes to
tries where no candidate is costed at all (no match, or every builder
idle), and most of that to equations, where the `bv.eq.linear` builtins run
and find nothing to do. Those tries follow a patch of what they read (a
sum of a side rewritten below the equation wakes it two levels up), so
their reads differ even when their views do not, and few of them are
skipped. The skips land on cheap tries (`or`, `not` after stale wakes),
and logging every read of every try costs more than they save: the
DAG-aware rewrite was about a quarter slower on the largest dumps.
Re-costings of rejected candidates with the same views are a small part of
the time there.

The closest options were a memo per rule over what its answer is a
function of, and cheaper idle tries at equations; the next section takes
the second.

### Idle tries at equations

Code: `eqLinearBuiltin`, `eqLinearTail`, `eqLinearDeepBuiltin`
(`ArenaBvRules.cpp`), `Machine::numVal64`, `linearSwap` (`Machine.hh`,
`ArenaMachine.cpp`). Tests: `sea-arena-test` (`testWordArith`), check mode
in `sea-arena-dag-test`.

At an equation the DAG-aware slice tries `bv.eq.linear`,
`bv.eq.linear-deep` and `cmp.ite-push` besides the programs. On the
firedancer queries the idle ones are mostly `bv.eq.linear` and
`bv.eq.linear-deep` on an equation already in their normal form: a sum
equal to a term, or two sums. The dry run of `bv.eq.linear` reads:

- the sides' operators and arguments, and the numerals among them (the
  constants, mod 2^w);
- the term order of the terms (sorting each side, the cancellation by
  node identity, and `linearSwap`'s orientation when the constants do not
  decide);
- the lookups of the sums it would make (`sumOf`: the terms, then the
  constant), and of the numeral on a side;
- `zeroLow` of the sides' terms, up to three levels down (the low-zero
  refutations).

It does nothing when the lookups find the two sides themselves. Such a try
follows a patch below a term of a side: the term's key changes and wakes
the equation two levels up. The sides, their arguments and their
constants stay; the order of the terms seldom changes; the answer stays
"nothing to do". `bv.eq.linear-deep` collects the leaves of each side read
through nested sums and finds none in common.

The term comparisons are a small part of such a try. Most of it went to
GMP values (each numeral read, each constant summed, `linearSwap`'s
residues, `modPow2` through 2^w) and to the hash sets of the deep rule. The
same functions are now computed more cheaply, so the answers are the same
by construction:

- a numeral of width at most 64 written as a value below 2^64 is read in a
  word (`Machine::numVal64`), also by `numVal`, `zeroLow` and the
  constants' sums; `linearSwap` makes its tests in words for w <= 64;
  `modPow2` divides by 2^w with a shift;
- `bv.eq.linear-deep` stops at once when no term of either side is a sum
  and neither side has more terms than its leaf budget: the cancellation
  leaves no term on both sides, so the leaf sets (the terms) do not meet,
  and no budget is exceeded. Otherwise its sets are small inline sets.

Check mode (`Rewriter::setCheckGain`, which sets `Machine::setCheck`):
the deep rule's short cut runs the general path anyway and stops with
`arena.eq-deep` unless it is idle without a budget note.

The leaves of a sum are memoized (`Machine::sumLeaves`): per sum node,
its leaves or "over the budget", computed once from its arguments' entries
and kept until the arena's next edge patch (`Arena::epoch`: replace and
hashcons merges; new nodes do not change an existing node's leaves). A
tentative sum is walked each time (a rejected speculation gives its id
back, and a committed node never has a tentative argument). Before, each
try walked each side's sums again, and the test of which sums to open
walked each sum without a cap (18.6% of a full rewrite of a large
sea-vc query). Every sum opened lies in a side within the budget, so its entry
holds its leaves (`arena.eq-deep` otherwise). Check mode compares each
memo answer with the walk (`arena.sum-leaves`).
`sea-arena-test` compares the word arithmetic of `linearSwap` and
`numVal64` with GMP over widths 1 to 128.

The DAG-aware rewrite is about a tenth faster on the largest firedancer
queries; the equations of the stellar and vcc queries measured are mostly
not linear, and their time does not change. A memo per rule was not built:
it would still make the term comparisons and the lookups of the changed
terms, which, with the GMP values gone, are most of what is left. The
lookups (`Arena::findShared`, a walk of the users of the argument of least
fanout) are the largest part of an idle `bv.eq.linear` try now; on the
stellar queries the same walk dominates the estimator of `bv.eq.order`.

A memo of the self-lookups (reuse the answer while nothing under the sides
changed) measured a gain near the noise and was not kept. The remaining
hotspot was `Arena::findShared` from the `bv.eq.order` estimator on queries
whose arguments have large fanout; the structural index ("Structural
index") replaced its walk.

### Open

- Re-costing after changes below that leave the views the same: the main
  cost of the DAG-aware policy over the port (above); an exact skip by
  replaying a try's reads does not pay (above); idle tries at equations
  are cheaper (above).
- Lookups walked the users of an argument, the main cost of the idle
  equation tries and of the order rule's estimator on wide fanouts; the
  structural index answers them now ("Structural index").
- The probe cache invalidates on any patch in the user's cone; a narrower
  read set (the nodes a probe compares and walks) would keep more probes,
  but the term keys of the arguments change with any patch below them.
- Groups (`add.extract`, the `mffc.users` commit) are built and
  shadow-costed.
- A dry run gives up on a term comparison that equal keys leave open; not
  met on the queries measured.

## Revisiting rejected candidates

Code: `Rewriter::collectFrontier`, `Rewriter::exists` (`Machine.hh`,
`ArenaMachine.cpp`); `Rewriter::setRevisit` (off: as before; switched by
`sea-rewrite-bench --arena-no-revisit` and `sea-vc --x-arena-no-revisit`);
fanout waits: `Rewriter::flushFanoutWaits`, `Arena::setFanoutChangeWatch`,
`Rewriter::setFanoutRevisit` (off: `sea-rewrite-bench
--arena-no-fanout-revisit` and `sea-vc --x-arena-no-fanout-revisit`). Tests: `sea-arena-dag-test` (`revisit`,
`fanout revisit`).

A candidate's gain counts the cost of the nodes it would make. When a later
commit makes one of them, the candidate costs less (the node is found, now
shared), and a rejected candidate may be admitted. Nothing woke its node
before, so the output was not always a fixpoint under re-import: a fresh
arena, in which that node exists from the start, takes the step.

When every costed candidate at a node is rejected, the engine keeps, per
candidate, the new nodes whose arguments all exist (planned nodes of a dry
run, tentative nodes of a build): the frontier of what the candidate would
make. A deeper new node can exist only after the frontier node below it.
The node waits on a hash of each frontier node's structure (operator, sort,
parameter and argument ids; a numeral's value), the structure
`lookupShared` matches. A node gets such a structure when a commit makes
it, or when a patch (a commit's replace, a hashcons merge) moves an edge of
a node so that its arguments match. The engine looks up the nodes a commit
made, the users it patched and the users of hashcons survivors, and wakes
the nodes that wait on them. A wait counts until it wakes its node or the
node is tried again (that try registers its own); waits that no longer
count, and waits of dead nodes, are dropped when their hash next appears or
at the end of a round that merged nodes.

Wide nodes. A node of more than 64 arguments (`kWideArity`, untuned) is
looked up by a cheap key first: operator, sort, parameter, arity and the
first and last 8 argument ids (`wideKey`). The engine keeps the keys of
every wide frontier node it collected (and those carried in by
`giveWaits`), a superset of the keys of the wide nodes waited for; a new
wide node whose key is not among them matches no wait, and its full hash
is skipped. A root `and` of 10^5 conjuncts, made at every commit, then
costs a few argument reads instead of a hash over all conjuncts (29% of
the rewrite of a 58 MB SMT-LIB file before). The wakes are the same, except that
a hash collision between such a node and a wait no longer wakes anything.
Check mode (`setCheckGain`) hashes every node `exists()` sees and stops with
`arena.wide-key` if the filter skipped a waited-for structure. The same
check runs in `WaitCarry::triggered`, which an incremental phase calls on
the carried waits: in check mode it hashes the wide nodes the carried keys
filter out too, and stops with `arena.wide-key` if one matches a wait. A
normal run is unchanged.

Soundness and termination: a wake only queues a node for another try,
which decides as any other (the policy, the potential). A commit or a
hashcons round wakes finitely many nodes, so the termination argument
("Termination": every iteration that fires nothing consumes a queued node,
and nodes are queued only at the start, by a firing or by a merge) stands.
A hash collision wakes a node for nothing; the decisions stay a function of
the input.

Fanout waits. A candidate's view also reads fanouts: whether a node of
the root's cone is freed, and each sum's part of sharedRefs, which counts
the uses of a sum only while it has two or more. When every costed
candidate is rejected, the node also waits on the fanout of
(`Rewriter::setFanoutRevisit`; off: as before, with revisits on):

- every arena sum the step touches and keeps (an argument of a freed or a
  new node, a replacement): its part of sharedRefs is
  `sharedRefsOf(k + c) - sharedRefsOf(k)` for its fanout k before the step
  and the step's change c of it; the wait holds the range of k with the
  same part (from `max(2, 2 - c)` on the part is c, so the range is open
  above there);
- every arena node an edge from a freed node reaches that the step keeps:
  it is freed too once its fanout drops to the uses the step removes (the
  wait holds the fanouts above that);
- the root, when a replacement is a sum: the root's uses move to it (any
  change).

`Arena::setFanoutChangeWatch` reports the fanout changes of watched nodes
(a flag per node) outside a speculation: mk, kill, replace, and the uses
of the nodes a speculation's commit keeps. After a commit and after a
hashcons round the engine wakes the waiters whose node's fanout left the
range. A wait counts until it wakes or its node is tried again, as above;
a node whose fanout grows in the cone it frees (a worse step) wakes
nothing. Soundness and termination as above: the changes come only from
commits and merges, finitely many per firing or round.

Not covered: the nest component (the operators of the root's users) when
no replacement is a sum; a root that is a sum (sharedRefs) or a `not`
(negRefs) when its replacement is not of the same operator: the root's own
fanout is read but not watched; the order component; ranks, which are upper
bounds within a run and exact in a fresh arena (not met: below); rejected
groups.

Results. The test's case: e = eq(a + 1, b + 3) over shared sums
(`bv.eq.linear` would make b + 2: gain -w, rejected) and s = (b + 1) + 1 at
the same rank, later in the queue, whose normalization makes b + 2. Woken,
e takes its step; without revisits the output is not a fixpoint under
re-import. Corpus (the 1612 runs of "The experiment"):

- outputs not a fixpoint under re-import: 75 runs (571 firings) -> 18
  (172); every `bv.ite-merge`, `bv.ac.and`, `bv.eq.order`, `cmp.ite-push`
  and `bool.or` firing of the residue is gone. The 18 that remain fire as
  many steps as before (`bv.eq.linear` and one `bool.and` each; 17 are
  firedancer `txn-*`, one vcc `string_eq_ignore_case`): another cause,
  a fanout change (below; the hypothesis that the ranks were the cause did
  not hold).
- DAG-aware cost: lower on 65 runs (summed -5632), higher on none; against
  the port below / equal / above 656 / 791 / 165 -> 662 / 794 / 156.
- Rewrite time: about the same on the largest dumps (3541 nodes revisited
  on the largest firedancer query).

The 18 runs left: the cause. Every node that fires on re-import was tried
in the run, last when its candidate (`bv.eq.linear`, gain 0) raised
sharedRefs by 1, and was never tried again. Waking every live node once
after the run's last round fires the same steps as the re-import (the run's
own arena admits them, ranks there being upper bounds), so the cause is a
missing wake, not the ranks. Example (firedancer `txn-pf-legacy-reach`,
`--seam-simplify=0`): `eq(p + t, y + p + 2)` with both sides and t shared
cancels p into `eq(y + 2, t)`. At the try, `y + 2` existed with one use: the
step made it shared (+2) against -1 per side and +1 for t. A later step gave
`y + 2` a second use (+1 then: the step lowers the potential by its ranks);
the one `bool.and` firing per run re-sorts the root conjunction after the
equation changes. Fanout waits wake such nodes; the test's case
(`fanout revisit`) is that shape: the second use comes from an equation of
the same rank later in the queue.

Results with fanout waits (the 1612 runs):

- outputs not a fixpoint under re-import: 18 runs (172 firings) -> 0.
- DAG-aware cost: lower on 5 runs (summed -60), higher on 2 (vcc
  `array_list_comparator_string` 19060 -> 19956 and `string_eq_ignore_case`
  92122 -> 93018, both `--seam-simplify=0`, both still below the port).
  Against the port, below / equal / above 662 / 794 / 156 unchanged.
- The two higher runs: the greedy path. In `array_list_comparator_string`
  equations `eq(s + k, x + 16)` over shared sums (s a stack base, k = 1 ..
  15) are woken and take gain-0 steps to `eq(s + (k - 16), x)` (the
  potential drops: uses of shared sums). Each was admissible alone; the
  output keeps 14 sums `s + (k - 16)` of 64 bits (+896) that the run
  without the waits never made. The per-candidate gain does not see that the
  sums it makes stay ("Termination", what the gain does not fix).
- Rewrite time: summed over the runs +2.5% (one run
  each on a shared machine); the largest dumps within +12% (stellar
  `scope-*-K4`). 1.24M fanout wakes against 87k structure wakes.

## Term-order ties in the queue

Code: `PortScheduler::Ties`, `PortScheduler::nextByTerm`,
`PortScheduler::startWalk` (`Machine.hh`, `ArenaMachine.cpp`);
`DagScheduler` takes `kDefaultTies` (`DagScheduler.hh`; `Ties::Id`, the one
line that sets the default; `Ties::Term` and `Ties::Walk` are opt-in),
switched by `sea-rewrite-bench --arena-ties=id|term|walk` and `sea-vc
--x-arena-ties=id|term|walk`. Tests: `sea-arena-dag-test` (`term ties`).

The DAG-aware policy's steps depend on the order in which it visits the
nodes of one rank: a step at one node can make another's candidate cheaper
or take a shared node it needed. With ties by id, that order was the
import's post-order, so the output depended on the order of the input's
terms (the `bool` family with its conjuncts rotated gave other outputs).

With ties by the term order, the queue takes the queued nodes of its lowest rank at once, as a
batch, and sorts them by `termLess` when the batch starts. Their arguments
rank lower and were visited, so the keys read are at the frontier (the
reason keys are not read at push), and each node's key is read by its own
try anyway. A node of that rank queued during the batch (a replacement of
the same rank, a woken node) waits for the next batch; a node of a lower
rank comes first, in a batch of its own, and the interrupted batch goes on
after it. A node in a batch whose rank a patch raised is queued again at
its rank. The port keeps ties by id (its logs stay byte-identical).

What still depends on the input's order: the batches (which nodes of a rank
are queued together), the id tie of two nodes of one term, and group
proposals among equal keys.

Results. Families: with the conjuncts rotated, every family's DAG-aware
output is the same Expr; with ties by id, `bool`'s is not. Corpus (the 1612
runs; ties by id against ties by the term order, both with revisits and
fanout waits):

- 87 runs change their DAG-aware cost: 79 up (summed +223k, about 0.5% of
  the total), 8 down (-774). 73 of them are nki (`sweep-scatter-*` with
  `--seam-simplify=0`, up to 9% each), 3 firedancer, 11 vcc.
- Against the port, below / equal / above: 662 / 794 / 156 -> 662 / 798 /
  152.
- Outputs not a fixpoint under re-import: none with either order. (Before
  the fanout waits, the term order had 75 such runs against 18.)
- The rewrite is about 20% slower on the largest dumps (the batch sorts,
  more firings).

### Ties by a term-ordered walk

`Ties::Walk` orders the nodes of one rank by their position in a walk made
at start: a post-order of the roots' cones, the roots and each node's
arguments sorted by `termLess`, a node placed when it is first finished.
The walk is a function of the terms (up to the id tie of two nodes of one
term), and it keeps the nodes of one cone together, as the import's
post-order does. The queue is the heap of ties by id with the position in
place of the id: no batches, and no keys read after the walk.

- A node a commit makes takes the position of the root it replaces
  (`Scheduler::replacing`, called before each `replace` of a commit: the
  new nodes below the replacement that have no position yet). In a group,
  a new node shared by two roots takes the first root's. Nodes of one
  position are ordered by id, which among the nodes of one commit is the
  creation order. A made node that no `replacing` reached takes the
  position of the node the queue returned last. Alternatives not taken:
  the position of the first user (the users are made after their
  arguments, so it is not known when a node is queued), or a fresh
  position after every other (that visits new sums after all equations of
  their rank, away from the cone they came from). Every commit goes
  through `commitStep`, which calls `replacing` after the speculation's
  commit: a single step, a group, a revisit and each step of a joint step
  (lookahead). A follow-up's nodes take the position of its target: a
  node the joint step made takes the root's, a user step the user's.
  Positions are recorded only for nodes that are not tentative (the queue
  and `replacing` stop the run otherwise, `arena.scheduler`), so no
  position names a row a rejected speculation gives back; the check mode
  checks the scheduler's per-node state with the engine's
  (`Scheduler::staleId`, `arena.stale-id`).
- The walk reads the term key of every node, ahead of the frontier. A
  cached key above the frontier would make each patch below report its
  whole cone stale and wake its users (twice the wakes on the nki case
  below). The walk therefore drops the keys it computed when it ends
  (`Arena::forgetTermKeys`), so the cache is as with ties by id. Its cost
  is a sort of each node's arguments and the keys hashed twice. The walk
  runs in `start`, before any speculation, so the keys it drops are of
  rows that stay; truncation later cuts the key and cone-flag columns to
  the table as for any other run.
- What still depends on the input's order: the id tie of two nodes of one
  term, and group proposals among equal keys.

Examined: nki `sweep-scatter-N2-D5-K4-pmax2-fmax1-good`,
`--seam-simplify=0`, DAG-aware cost by tie order:

| order | cost | shared sums | `bv.eq.linear` |
|---|---|---|---|
| id | 98816 | 411 | 3235 |
| term (batches) | 105344 | 508 | 3598 |
| id scrambled (a hash of the id) | 105664 | 515 | 3620 |
| walk | 98816 | 411 | 3235 |
| walk, arguments by id | 98816 | 411 | 3235 |
| walk, arguments in reverse term order | 106624 | 533 | 3667 |
| walk, reversed at nodes of > 20 arguments only | 106624 | 533 | 3667 |
| walk, as above, then stably sorted by operator | 98816 | 411 | 3235 |

The query is one `and` of a `not` (the negated property) and 6076 `and`
conjuncts; one other node has more than 20 arguments (26). The walk
sorts the top conjuncts far from the import's order (3061 descents of
6077) and still gives the id output; reversing every
other node's arguments changes nothing. The output changes with one
thing: whether the cone of the `not` is walked before the conjuncts
(the term order puts `not` before `and`). A hash order of the ids
(no locality) costs as much as the term order. The hypothesis was that
the import's post-order visits the equations of one part of the query next
to the sums they share, while the term order interleaves similar equations
of every part, and the greedy steps make new sums that stay shared. It
holds in part: the term order's cost comes from interleaving the cones
(a hash order of a rank), and a post-order that is a function of the terms
avoids it; but the order of the cones matters too, here which part comes
first, and the walk gets it right on this query because of the operator
order, not by design. Not traced: why the property's cone first makes
fewer new sums.

The table was measured before lookahead; with lookahead and truncation,
the id and walk rows are unchanged (98816), the others not measured again.

Corpus, walk against id (the 1612 runs). Before lookahead:

- 6 runs change their DAG-aware cost: 3 down (-322, vcc `ss0`, up to
  -1.6%), 3 up (+14, firedancer `ss0`). Total -0.001%.
- Against the port, below / equal / above: 662 / 795 / 155.
- Outputs not a fixpoint under re-import: none.
- Rewrite time: about 18% slower on the 20 largest dumps (the term order
  21%), up to 50% on one (nki `gather-hw-N256D64K128-all-good`, `ss0`:
  2.4M nodes, the same firings and wakes as with ids). There the walk
  itself takes about a sixth of the extra time (the sorts by `termLess`).
  The rest is the visit order: the same walk with the arguments sorted by
  id visits in about the import's order and takes the time of ties by id.
  Hypothesis, not measured: the term order visits the nodes far from their
  memory order (ids), so the rewrite misses the cache more often.

With lookahead and truncation (one run each on a shared machine; two runs
of ties by id differed by 14% in rewrite time on the 20 largest dumps):

- 12 runs change their DAG-aware cost: 3 down (-322, vcc `ss0`, the same
  as before), 9 up (+402, firedancer `ss0`, up to +0.4%). Total
  +0.0002%.
- Against the port, below / equal / above: 726 / 807 / 79 with ids, 726
  / 808 / 78 with the walk.
- Outputs not a fixpoint under re-import: none.
- Rewrite time: 12% slower on the 20 largest dumps, 34% on nki
  `gather-hw-N256D64K128-all-good`, `ss0`.

Decision: ties by id stay the DAG-aware default; the term order and the
walk are opt-in. The term order raises the cost by 0.5% and is slower.
The walk matches ids in cost and is a function of the terms, at about the
term order's time. Open: whether to make the walk the default; an import that
makes the nodes in the walk's order (ids in a term-ordered post-order)
would give both the order and the memory order of ties by id.

## Lookahead

Code: `RuleDef::enables`, `Enable`, `EnableAt` (`Machine.hh`; resolved by
`RuleSet::finish`), `Rewriter::lookahead`, `followUp`, `replayChain`,
`commitChain`
(`ArenaMachine.cpp`), the declarations at the end of `makeBvSliceDag`
(`ArenaBvRules.cpp`); `Rewriter::setLookahead` (default
`kDefaultLookahead`, `Machine.hh`), switched by `sea-rewrite-bench
--arena-no-lookahead` and `sea-vc --x-arena-no-lookahead`. Tests:
`sea-arena-dag-test` (`lookahead`, `lookahead replay`, and the `chain`
family under `families`), `test/Expr/arena-dag.test`, `test/VC/arena-dag-compare.test`.

The DAG-aware policy costs each candidate one step at a time. A step that
raises the cost alone may pay with the steps it makes possible: the port
takes them (it fires everything), the policy rejects the first one and
never sees the rest. `bv.eq.linear-deep` ("virtual flattening") and the
MFFC groups are hand-made cases of costing more than one step; lookahead
lets a rule declare what its step enables, and the engine costs the step
together with those follow-ups.

### Declarations

Each rule-table entry may list follow-up rules by name and where they
apply (`Enable`, search side only: not in the rule file, so the log header
and the checker are unchanged):

- `Result`: at the step's replacement, a node the step made;
- `Users`: at each user of the step's root, rebuilt over the replacement
  (the user as the commit of the replacement patches it).

At a target the follow-ups are tried in the port order of the target's
operator; the first that changes it fires. A follow-up's own `Result`
declarations are followed from its result, so chains compose; `Users`
declarations are followed only from the first step (a user's users would
have to be rebuilt over several replacements). The declarations of the
DAG-aware set, chosen from the runs where its cost was above the port's
(untuned):

| rule | at | enables |
|---|---|---|
| `add.normalize` | users | `bv.eq.linear` |
| `cmp.ite-push` | result | `ite.true`, `ite.false`, `ite.same`, `ite.bool`, `bool.ite-and-or` |

Tried and not declared: `bv.ite-merge` enabling `cmp.ite-push` at its
users (`ite(c, x, ite(d, x, y))` under an equation with x, the shape of
the earlier triage) closed no run against the port and raised the
DAG-aware cost of 11 corpus runs; `bool.ite-and-or` enabling `bool.or` /
`bool.and` at its result (flattening `or(c, e)` into c's or) raised 6
runs by 1 (a later step makes the shared inner or again).

### The joint step

When the policy rejects a candidate alone (`Scheduler::admit`), and its
rule declares follow-ups, the engine builds the candidate and its
follow-ups in one speculation (`Rewriter::lookahead`): the step, then the
`Result` chain from its replacement, then each user u of the root rebuilt
as u's operator over u's arguments with the root replaced by the end of
its chain, the follow-up at that node, and the `Result` chain from there.
One shadow costing over the speculation gives the joint view: the roots
are the step's root and every user a follow-up rewrote, the replacements
are the ends of their chains. A root all of whose uses are by such users
is left out of the roots (its replacement takes those uses at the commit
and loses them to the users' steps, so it is not kept), and dies with them.
If the policy admits the joint view, it takes the candidate's place among
the node's views; `choose` decides as before, so a joint step also
competes with the node's other candidates by gain. A candidate the policy
admits alone is never costed jointly, and with lookahead off no joint
view is computed: the decisions are those of the policy without it.

A follow-up is costed over nodes that the commit will see differently
than the speculation does, so the engine leaves out what it cannot predict
exactly:

- a follow-up that reads a fanout (the private AC variants): a tentative
  node has no users yet (counted, `fanout=`);
- a result that existed before the step: its rules ran, and its other
  users would see its replacement too;
- a user in whose cone the root occurs other than as its argument: the
  commit patches the nodes between them in place, which the rebuilt user
  does not show (a walk of the nodes ranked above the root, at most
  `lookaheadWalk` per user);
- a user whose rebuilt form already exists (a later hashcons merge), or
  whose last result is the root, the user, or an existing node over the
  root.

Budgets (counters, untuned): `lookaheadSteps` (16) follow-up firings per
joint step, `lookaheadUsers` (64) users of the root (a root with more
follows no `Users` declaration), `lookaheadWalk` (4096) nodes per user.

### Commit, log and termination

A chosen joint step is committed one step at a time (`commitChain`): the
candidate's step, then each follow-up matched again at its target as the
arena is then (the replacement made by the commit before it, or the user,
patched), built and committed. Every step is logged as its own rule's step
(rule id, class, bind, witness), exactly as if the policy had fired the
steps one after the other, so the log format and the checker are
unchanged.

The joint view was costed in one speculation, in which every node that
existed before stays as it was. The commit's steps change what the next
step's build finds: a replaced target (the root, a rewritten user) is
forwarded, so a lookup of its structure makes a new node; `collect` kills
the nodes only a replaced target used, and a lookup of one makes a new
node of the same structure, whose rank may be below the killed one's
(ranks are upper bounds after patches); the surviving users of a replaced
target are patched to its replacement, so a lookup of their new structure
finds them; and a user's step is built at the user itself, not at its
rebuilt form (a result that holds the rebuilt form holds the user: a
cycle). Before committing, the engine therefore replays the chain
(`replayChain`) in a speculation, in the commit's order, and checks that
no build depends on one of these differences:

| reason | the replay's step |
|---|---|
| `no-match`, `no-build`, `fanout` | does not match or build again, or a follow-up reads a fanout |
| `user-exists` | a user's rebuilt form is a node that exists (the commit would see a hashcons duplicate) |
| `user-reused` | the user's result holds its rebuilt form |
| `forwarded` | the new cone reaches a target replaced earlier in the chain |
| `rank` | the new cone reaches an existing node in the MFFC of the targets replaced so far whose rank is not that of a new node over its arguments (only if the joint view's ranks are known) |
| `patched-user` | a new node over the end of a replaced target's chain has the structure of a surviving user of that target, patched |
| `view` | the replay's joint view is not the costed one |

Then the commit makes the nodes the replay made, or new copies of them of
the same structure, rank and fanout, and the steps' changes add up to the
replay's joint view. The MFFC of `rank` is taken over the nodes that exist
before the chain, without the uses the new nodes add, and `patched-user`
does not ask whether the patched user is still alive: both are upper
bounds, so a replay may disagree where the commit would have agreed, never
the other way round.

If the replay disagrees, the joint step is not committed: the
candidate's own view takes its place and the policy chooses again among
the node's views (counted, `fallback=` and `lookahead-fallback: <reason>
<n>`). The candidate alone was rejected by the policy, so it is not taken
then; another candidate may be. Rejecting instead of committing the
candidate's step alone is what keeps the termination argument: the step
alone need not lower the potential. The engine still stops with
`arena.lookahead` if a follow-up does not match or build at the commit,
if a user's arguments are not the predicted ones, or if the steps' changes
(each step's shadow costing, exact as for any commit) do not add up to the
joint view's gain and potential components; after an agreeing replay that
is a bug of the replay. The comparison costs nothing beyond the per-step
costings the commit makes anyway, so it stays on in every mode.
`sea-arena-dag-test` (`lookahead replay`) has two cases that stopped the
run before the replay: a follow-up whose result holds the rebuilt user
(`arena.cycle` at the commit) and one that makes the patched form of
another user of the root (`arena.lookahead`); both now fall back, and the
second agrees and commits without that other user.

The replay costs one more build of the chain per chosen joint step. On
the corpus (the 1612 runs of "The experiment", 560 committed joint steps)
every replay agreed (no fallback), the decisions are those without the
replay, and the summed run time did not change measurably; the check mode
(`--arena-check-gain`) found no error on the logged dumps of the runs
with joint steps.

Termination: the joint view is a change of the potential like a group's,
computed over the speculation's final nodes. It must lower components 1-8
when it has more than one root (the order component is computed for a
single root only), and the steps' sum must be that change, so every joint
step lowers the potential as one step does. A step inside a joint step
need not lower it alone; the check mode (`--arena-check-gain`) recounts the
cost and the potential around the whole joint step (and around each step
for its gain, as before). Ranks: if a step of the chain ranks its
replacement above its target, the ranks and order components of the joint
view do not decide (the commit raises ranks that a later step does not
lower).

Revisits: a joint view registers waits as a candidate's view does
("Revisiting rejected candidates"): the fanout ranges its shadow costing
reads and the frontier of the nodes it would make. Without them, six nki
runs were not a fixpoint under re-import (a joint step rejected in the
run was taken in a fresh arena).

### Results

Families: on `chain` (F7) the DAG-aware cost equals the port's with
lookahead and stays at the input's without it; `enabler-partial` takes a
flatten with the linear equality at its user where it took
`bv.eq.linear-deep` before, at the same cost. The other families are
unchanged.

Corpus (the 1612 runs of "The experiment"; DAG-aware cost against the
port's, below / equal / above): 662 / 794 / 156 without lookahead, 726 /
807 / 79 with it.

- 77 of the 156 runs above the port close (cost at or below the port's),
  all nki `sweep-gather-*` with `--seam-simplify=0`; their summed excess
  over the port drops by about four fifths. Every committed joint step in
  the corpus is `add.normalize` with `bv.eq.linear` at the users (560
  joint steps in 97 runs); the `cmp.ite-push` declaration is costed but
  never admitted.
- 81 runs cost less than without lookahead, 4 more: vcc
  `byte_buf_write_from_whole_buffer` (default mode, +64, now equal to the
  port) and three firedancer `txn-pf-legacy-reach*` with
  `--seam-simplify=0` (about +0.8%, still well below the port). Each is a
  flatten of a shared sum with the linear equality at its users, admitted
  at gain >= 0, after which other steps that used the unflattened sum do
  not pay: the greedy limit of "Termination", one step longer.
- Port costs unchanged; every output is a fixpoint under re-import.
- What is left above the port: vcc (64 runs, mostly the Boolean ite
  chains: `cmp.ite-push`, `ite.bool` and `bool.ite-and-or` steps through
  the users of the users of a shared ite, which a `Users` declaration
  from the first step does not reach), nki (11), firedancer (4). Among the
  nki ones, equations between two sums that each need a flatten
  (`eq(x + (m + 4), x + (m' + 4))`, both shared): the flatten of one is
  costed with its users, but not with the other sum's flatten.

Time: on the four largest dumps the rewrite time with lookahead is within
a few percent of the time without it (one to two thousand joint costings
each, none admitted). With lookahead off the logs, outputs and rule files
are byte-identical to the engine without it on a sample of dumps under
both policies; the check mode (`--arena-check-gain`) found no error on
the dumps of the runs above the port and of the runs that got costlier.

Default: on (`kDefaultLookahead`), for the closed runs; the four costlier
runs are the open point.

### What a declaration can say (not done)

Bitwuzla's variable substitution splits `concat(a, b) = c` into
equalities of slices only when every slice simplifies to a non-extract or
an extract of a constant, that is, only when the split enables solving
(`_rw_eq_bv_concat`, `src/preprocess/pass/variable_substitution.cpp`; the
same rule is disabled in its main rewriter). In these terms: a
concat-equality split whose declaration names the extract rules at the new
nodes of its result, and requires them to fire (a predicate on the joint
result, not a cost). The mechanism carries over: the follow-ups are built
over tentative nodes in the step's speculation; what is new is a target
"the step's new nodes" and a `required` flag that makes the joint step
admissible only if those follow-ups fired. Neither is implemented, and no
rule of the slice splits equalities.

## P3b: the matching machine

Code: `Machine.hh` / `lib/Expr/ArenaMachine.cpp` (the instructions below,
`Machine::prove`, `Machine::stateLemmas`, `Machine::linDiff`, the rule
file), `Arena::stateFact` and the `f` step (`Arena.hh`, `ArenaLog.hh`), the
lemma programs and `cmp.ite-push`'s leaf decisions in
`lib/Expr/ArenaBvRules.cpp`, `utils/arena-check.py` (lemma replay, facts,
premises), `utils/arena-obligations.py` (proof obligations) and
`lib/Expr/ArenaObligations.def` (their recorded status). Tests:
`test/Expr/arena-lemmas.test`, `test/Expr/arena-obligations.test`,
`sea-arena-test` (`facts`).

A side condition that a C++ procedure decides cannot be exported, checked
by a third party or proved. Here a side condition is a program of the same
instruction set as the rules: the rewriter runs it to search, the checker
runs it on the logged step, and a generator turns it into a proof
obligation. Its conclusion is a fact of the log, and the steps that rely on
it cite it.

### Programs and facts

A rule program is one of two kinds:

- a rewrite rule: its root operator, a match, and a right-hand side that
  ends in `result`; the step is `a = b`;
- a lemma: its input registers n0 (and n1) are the nodes of an atom, and
  it ends in a conclusion; the step states the atom.

The atoms, over bit-vector nodes of one width w:

| atom | meaning |
|---|---|
| `ne(a, b)` | a != b |
| `diff(a, b, c)` | a - b = c (mod 2^w) |
| `range(a, lo, hi)` | lo <= a <= hi, unsigned |

The instructions added to the P3 set (appended to it; machine version 2):

| instruction | stratum | meaning |
|---|---|---|
| `lindiff a b -> t, c` | builtin judgment | the linear difference: lin(a) - lin(b) = sum c_k x_k + c (mod 2^w), t = min(w, the least trailing-zero count of the c_k), so a - b = c (mod 2^t); fails unless a, b are bit-vectors of one width |
| `fact.ne a b`, `fact.diff a b -> c`, `fact.range a -> lo, hi` | guard | cite a fact over the registers |
| `assume P(n..)`, `oblige P(n..)` | guard | use a named premise of the rule file |
| `concl.ne a b`, `concl.diff a b c`, `concl.range a lo hi` | conclusion | the lemma's atom |

`lin` reads through `bvadd`, `bvsub`, `bvneg` and `bvmul` with at most one
non-numeral argument; any other node is a variable x_k (by node identity in
the arena, by class in the checker). It is a fixed unfolding; the checker
replays it as the arena computes it (`lin_diff(..., nots=False)`). The `lin`
class reads more operators than the builtin (`bvnot`, as -x - 1). A
difference that cancels two different nodes of one congruence class only
as leaves (such as `bvnot x` and a node proved equal to it) may not be
decided by the class once it opens the `bvnot`; such a step falls to the
SAT fallback in Lean and is rejected by the Python class. The only property the rules rely on is its contract,
a - b = c (mod 2^t); the obligations take that contract as the hypothesis.

A `fact` instruction is advice of another kind. In search it asks
`Machine::prove` for the atom: a fact stated earlier (a memo of stated
lemmas, keyed by atom and nodes), a lemma the same firing derived already,
or the first lemma program of that atom (table order, enabled by its
option) whose run succeeds. In check mode it reads the next fact id of the
step's `hints` and checks that fact's atom against the registers; Ints come
from the fact. A builtin can call `prove` too and cite the result in its
hints.

Lemmas a firing derives are pending until its commit. The commit states
them (`f` steps, dependencies first), then logs the firing's own step,
whose hints name them. A rejected candidate leaves no fact, as it leaves no
node. Lemma programs that cite each other are bounded by a depth of 4.

### Facts in the DAG-aware engine

The facts follow the engine's other per-step state:

- Dry runs ("Dry-run estimators"): `cmp.ite-push`'s estimator is its
  builtin in dry mode, so a dry run proves its leaf decisions with the
  lemma programs, as the build does, into a copy of the candidate's
  record. A lemma program reads its nodes in the arena; an atom over a
  planned node gives the dry run up (the candidate is built). A program's
  estimator starts with the build's fact state (no hint read yet). The
  negative memo of `prove` (atoms no lemma proved) is per build, per match
  and per dry run. Check mode (`--arena-check-gain`) compares the dry run's
  hints, premises and pending lemmas with the build's (`arena.estimate`,
  `facts`).
- Lookahead: a joint step's follow-ups are matched and built again at the
  commit (`commitChain`), each with a fresh record, and each step goes
  through `commitStep`, which states its lemmas before its own `e` step.
  The joint costing and the replay (`replayChain`) are speculations; the
  lemmas their builds derive stay in records that are dropped. No
  follow-up of the DAG-aware set cites a fact today; `cmp.ite-push` is a
  first step, and its leaves are arguments of existing ites.
- Truncation ("Rows given back"): facts are stated after the commit of the
  speculation, over live, committed nodes (`Arena::stateFact` refuses a
  dead, tentative or unknown node), so the memo of stated facts, keyed by
  node id, names only rows below every later speculation's mark and never
  a row given back. Check mode checks it after every round
  (`Rewriter::checkIds`, `arena.stale-id`).

Corpus (the 1612 runs of "The experiment", DAG-aware policy with
lookahead, against the engine before P3b): the port's costs change as
above (25 higher, 23 lower); the DAG-aware cost falls on 34 runs and
rises on none, and the DAG-aware cost against the port's, below / equal
/ above, goes from 726 / 807 / 79 to 726 / 817 / 69 (ten vcc runs reach
the port's cost). The committed joint steps are the same 560
(`add.normalize` with `bv.eq.linear` at its users): `cmp.ite-push`'s
declaration is still costed and never admitted. Every output is a
fixpoint under re-import. On a dump of that corpus the arena made a node
again with the structure of one that `cmp.ite-push` had decided by a
fact, and the `lin` class rejected the `bv.eq.linear` step to it: it
read the node's class (false) instead of its equation. It now compares
the equations first (`arena-lemmas.test`).

### Side conditions moved out of C++

SeaM's `decidePair` (`SeaMRules.hh`) decides a compare leaf by, among
others, `cmp.cancel` (the summands of the two sides cancel, the difference
is a numeral) and `cmp.congruence` (the difference is sum c_k x_k + d, 2^t
divides every c_k and not d). The arena's `cmp.ite-push` decided leaves by
node identity and numerals only, so it left `x + 4 = x + 8` under an ite
open where the current rewriter decided it: one of the reasons the arena's
output differed from the port's. These two decisions are now lemma
programs:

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

`cmp.ite-push` decides a leaf pair equal by `diff(l, r, 0)` and different
by `ne(l, r)`, after identity and numerals, in SeaM's order, and cites the
fact. A leaf decided by `x + 4 = x + 8` logs three steps:

```
{"t":"f","id":2,"atom":"diff","args":[3,7],"ints":["252"],"rule":"cmp.cancel",...}
{"t":"f","id":3,"atom":"ne","args":[3,7],"ints":[],"rule":"ne.diff",...,"hints":[2]}
{"t":"e","id":4,"a":8,"b":29,"rule":"cmp.ite-push",...,"hints":[3]}
```

`cmp.congruence` is off in the plain slice (`plainSimplifyOptions`), so it
is a machine option (`RuleDef::option`): the compare turns it on exactly
when the current rewriter's options do (`sea-rewrite-bench --congruence`).
The checker replays it either way.

Why these two: they are premise-free, pure bit-vector, decided by a
procedure that the existing `lin` class already decides, and the current
rewriter fires them on the arena's output. The others of the cascade read
pointer views (same base, different bases, size 0, layout, ARM) and wait for
the memory port. Not moved: `cmp.cancel`'s reduction of an undecided leaf
(`x + y = x + z` becomes `y = z` inside the ite tree, SeaM's `buildEq`),
and `LinearForms`' reading of an ite whose arms share a constant.

Effect on the comparison: the synthetic input of `arena-lemmas.test`
(`ite(c, x + 4, y) = x + 8` and the like) was `differ`, now `ac-order`. On
a corpus sample (30 smoke-tier jobs of the five suites, default and
`--seam-simplify=0`, 60 runs) the verdicts are unchanged (46 ac-order, 8
differ, 6 identical); 59 outputs are byte-identical to those before P3b;
one log holds facts (8 `cmp.cancel`, 8 `ne.diff`): firedancer
`hpack-rd-reach-indexed` with `--seam-simplify=0`, where the arena fires
`cmp.ite-push` 165 times instead of 129 and the current rewriter, run on
the arena's output, fires `cmp.ite-push` 10 times instead of 18 and
`cmp.same-base` 30 instead of 54. The remaining differences there are the
pointer views.

Full corpus (1612 runs per policy, against the code before P3b): under the
port policy 48 outputs change, 23 at a lower cost and 25 at a higher one
(+3 to +412, summed +2466 against -4797). In each of the 25 the arena
fires `cmp.ite-push` more often, the current rewriter run on the arena's
output fires it less often, and the arena's cost stays at or below the
current rewriter's: the port policy accepts every candidate, as the
current rewriter does, and pushing `=` into a shared ite builds one compare
per leaf while the ite stays (the reason the rule is classed cost-gated).
Under the DAG-aware policy, which gates it on gain, 59 outputs change and
none costs more (summed -4512).

### Premises

A rule file declares its premises: name, `assume` or `oblige`, the number
of node arguments, a statement in words and one in SMT-LIB over `$0, $1`.
An `assume` is an assumption of the run (A-SEP when the memory rules come);
an `oblige` is an instance that a separate check discharges (A-INB of an
access). A step lists the premise instances its program used (`"assume"`,
`"oblige"`: `[[name, node..]]`); the checker requires the list to be what
the replay derived, and `q` to list every instance a step used. The claim
is then "input <=> output under the premises". The BV slice declares none;
the test uses a rule file with a premise added.

### What the checker does

- An `f` step: its nodes are live bit-vectors of one width; its hints are
  earlier facts; under `--rules` its lemma program replays (n0, n1 are the
  atom's nodes, the conclusion must be the step's atom, `bind` must match);
  its class checks it on its own (`lin`: the linear difference decides
  `diff` and `ne`; `range` has no class yet). Fact ids share the counter of
  `e` steps.
- An `e` step of a program: `fact.*` reads the hints in order, all of them.
- The `bool` class decides a compare of two values by a cited fact (`ne`:
  false; `diff`: true on 0 mod 2^w, else false). A fact was checked when it
  was stated, so this is sound; a dropped or wrong citation leaves the
  compare an atom and the step fails.
- `obligations:` counts the steps by their rule's obligation status;
  `--require-proved` makes the verdict partial if one is not discharged.

### Obligations

`utils/arena-obligations.py` reads the rule file and, per program, runs it
symbolically on a pattern whose shape the program fixes:

- each structural instruction refines the pattern (`op` fixes an
  operator, `arg` names an argument, `pick` forks over the indices);
- free choices fork: an ite's sort or an equation's sides (Bool or bv(W)),
  the arity of an n-ary operator (1 to A, below), extract bounds, extension
  and concat widths, the modulus t of `lindiff` (every 0..w);
- numerals are symbolic (any value), guards on concrete values prune the
  path, guards on symbolic ones are hypotheses, `same` is an equality,
  cited facts and premises are their statements, `lindiff` is its
  contract; search-only instructions are not hypotheses;
- the obligation of an instance: hypotheses imply lhs = rhs (a rewrite) or
  the atom (a lemma).

Arities. A program sees an argument list only through indices and
lengths, so an arity bound A per program suffices when two conditions hold,
which the generator checks on the code (`arity_bound`):

1. every list index or length is an anchor (0, a `pick`, a `len`) plus a
   constant c with |c| <= C, C the largest constant of the program
   (`iconst`, the immediates of `arg` and `arity`); no index goes through
   `imul`, a shift, `imod`, or a sum of two indices, and none is compared
   with a value;
2. every list that `mk` splices is a segment of the argument list of an
   associative operator (`and or xor bvadd bvmul bvand bvor bvxor concat`)
   spliced into that same operator.

The anchors cut the list into P + 1 segments for P picks. A guard compares
anchor + c terms; once a segment is longer than 2C + 1, its length decides
no guard that a segment of 2C + 1 does not. By (2), on both sides a segment
appears only folded by its own operator, so one fresh argument stands for a
segment of any positive length (length 0 is enumerated too). Arity
A = (P + 1)(2C + 2) + P (at least 4) therefore realizes every path with
every segment length that matters. A program for which (1) or (2) fails
gets the status `smt-sampled`, not `smt-bounded`. Every program of the
slice satisfies both. A rule that keeps the first four summands of a sum,
wrong only for five or more, fails at arity 5 (`arena-obligations.test`); a
fixed bound of 4, the first version, reported it `smt-bounded`.

Widths: W in 1-8, 16, 32, 64, the largest width of an instance. Every
sub-width and extract bound for W <= 8; above, sampled: widths 1, 2, W/2,
W-1, W, extract offsets 0, 1, the middle and the last, and three concat
partitions per arity (equal, first part largest, last part largest). The
`lindiff` modulus t takes every value 0..w at every width. At most 20000
instances per rule and width; a rule that reaches the cap is
`smt-sampled` (none does; with a cap of 4000, `bv.concat.merge` did). Int registers are encoded as two's complement
bit-vectors of a width that interval bounds show is never exceeded, so the
queries are pure bit-vector: with `bv2nat` / `int2bv` and integer
arithmetic, z3 gave up within the rlimit on five numeral folds
(`sub.const`, `bv.extract.num`, `bv.concat.num`, `bv.sext.num`,
`cmp.congruence`). Each instance is also checked with its hypotheses alone:
a rule none of whose instances has satisfiable hypotheses is `vacuous`, not
proved. z3 runs under an rlimit, never a time limit.

Result: all 57 programs of the DAG-aware rule set (54 rewrite programs, the
3 lemmas) are `smt-bounded`, 25.0k instances; arity bounds 4 (27 programs),
6 (27), 9 (1), 13 (2). A guard dropped makes its
obligation fail (`ne.diff` without `ine`, `cmp.cancel` without `ieq`,
`ite.false` without its test of the condition, `bv.concat.merge` without
`same`: `arena-obligations.test`).

Status and hash: the obligation hash of a program is FNV-1a 64 over a
canonical text (sorted-key JSON of the machine version, its root, atom,
code and the premises it names: a change of what an instruction means bumps
the version and invalidates every status); `lib/Expr/ArenaObligations.def` records name, hash and status, and
`RuleSet::finish` applies a row only when the hash matches, so an edited
program reads `unproved` until `arena-obligations.py <rules.json>
--emit-table lib/Expr/ArenaObligations.def` is run again (the lit test
fails until then). The status is in the rule file, so the log's rule hash
covers it.

`smt-bounded` is bounded, not a proof: it covers the widths and shapes
above. A proof for every width is a Lean obligation (P6a, below). The
checker does not trust the recorded status: it recomputes each program's
hash and counts a status recorded for another hash as `stale`.
`--require-proved` means bounded-proved: a step not replayed, or of a rule
whose status is not `smt-bounded`, makes the verdict partial. The rule
classes stay the soundness check of every step, proved rule or not.

### Trust base

Trusted:

- the machine semantics, written twice: the checker's check-mode
  interpreter and the obligation generator's symbolic reading. Both are
  Python and read the same instruction names; a difference between them is
  the residual shared risk. One definition of the semantics (Lean) with a
  differential test of both is the fix;
- the rule file: each program's code, and each premise's statement;
- the builtins' contracts: `lindiff` (a - b = c mod 2^t), and the classes
  (`eval`, `ac`, `lin`, `slice`, `bool`), which decide the builtin steps;
- z3 for `smt-bounded`.

Not trusted: the rewriter, the search, `Machine::prove`, the C++
`linDiff`, the memo, the heuristics, the status table (rerun the
generator), and the order in which lemmas are tried.

### What stays procedural

Builtins whose step a class decides, with a witness where one helps: AC
flatten / fold / sort (`adv`: positions), `add.normalize`, the linear
equality (`lin`), extract of concat (`slice`), the group rules. `cmp.ite-push`
itself stays a builtin: the ite tree it builds is a procedure that the
`bool` class decides; its leaf decisions are now cited facts. Lemmas of the
memory port (`cmp.diff-base` with `assume A-SEP`, ARM as `range` lemmas)
use the same instructions.

### Export format

The rule file (`RuleSet::json`, `sea-arena-test rules-json <path> [dag]`):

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

A Lean export (P6a) would map each instruction to a definition of the
machine's step and state per rule `run P σ = ok -> [[lhs]] = [[rhs]]`; the
rule file has what it needs (code, premises with statements, the
canonical hash to pin a theorem to a program). Not built.

### Stop criteria

- Builtins beyond `eval`, `lin`, `perm`, `slice` for more than a third of
  the firings: not met; `lindiff` is `lin` as an instruction.
- A decision whose witness is as complex as the procedure: not met for
  `cmp.cancel` and `cmp.congruence` (the witness is the constant, recomputed
  by both sides). ARM is not attempted.
- Fewer than about 90% of the declarative rules discharge at fixed
  widths: 100% (57 of 57). The first encoding (integers) reached 91%; the
  margin came from the encoding, not from the rules.
- Log size: one `f` step per decided leaf pair (two for `ne` by
  `ne.diff`); on the corpus sample 16 `f` steps in one log.

### Open

- `range` has no lemma and no class: the atom, its instructions and its
  obligations exist, nothing proves one in the BV slice.
- The `bool` class's abstraction bound (4096 assignments at depth 6)
  rejected `cmp.ite-push` steps on stellar `scope-*` jobs and one vcc job
  (a shared path condition); the push check ("cmp.ite-push") decides them
  now, and the decision tree's first try keeps a shared node as an atom.
  The bound stays for a step that needs a wide node opened.
- Port fidelity left: the leaf reduction of `cmp.cancel`, the ite rule of
  `LinearForms`, and the pointer views.
- The obligations run in lit at widths 1-3 on six rules; the full set at
  all widths is a gate (docs/agents/gates.md, "arena obligations").

## Root elimination

Code: `include/sea/Expr/Arena/RootElim.hh`, `lib/Expr/ArenaRootElim.cpp`,
`runArena`'s `rootElim` (`ArenaCompare.hh`). Front end: `sea-terms
--rewrite=dag --rewrite-root-elim` (off by default) and the
`--root-elim-*` options. Tests: `test/Expr/arena-root-elim.test`,
`test/Expr/arena-root-elim-trial.test` (the trial estimate, T = t).

A costed, DAG-aware replacement for the root-level passes of a solver
preamble (z3's `propagate-values` and `solve-eqs`): a root conjunct that
defines a term lets the term's other occurrences become its value. Unlike
those passes it keeps the defining conjunct, so the output is equivalent
to the input, not only equisatisfiable (a definition `x = t` can itself be
unsat when neither side is free; FoldTopEqs.md keeps its facts for the
same reason). It is generic: it reads no sea-vc structure, so it applies to
queries of any producer.

SolveEqs.md designs its generalization, implemented as solve-eqs, the
default of `sea-terms --rewrite=dag` ("Implementation (v1)"; root
elimination alone: `--rewrite-root-elim --solve-eqs=false`): solve-eqs
and QEL as one costed
extraction over the classes of the root equalities, with solved forms,
batch substitution and the dropping of eliminated definitions.

### Candidates

The root is one conjunction `and(c_1..c_n)` (sea-terms rewrites the
conjunction of a file's roots as one root). A conjunct c_k defines x := t
when it is:

| conjunct | x := t | kind |
|---|---|---|
| `x = c`, `c = x`, `iff` alike; x an atom, c a numeral, `true` or `false` | x := c | const |
| `x` (a Boolean atom), `not x` | x := true, x := false | lit |
| `T = c`, `not T`, any other Boolean conjunct T (not `=`, `iff`, `not`, `distinct`) | T := c, T := false, T := true | const-term |
| `x = y`, both atoms | the one with fewer uses := the other | atom |
| `x = t`, `t = x`, x an atom, t not a constant | x := t | term |
| `T = t`, neither side an atom or a constant (`--root-elim-term-terms`) | T := t or t := T | term-term |

These are the pairs the `subst` class takes from a conjunct ((p, q) of `=`
/ `iff`, (l, false) of `not l`, (c, true) of another conjunct), so every
substitution is one checked step. const-term (non-atomic x) is
`--root-elim-const-terms` (on). `x = y` eliminates the atom with fewer
uses (fewer nodes to rebuild); a tie keeps the one first in the term
order. `T = t` with neither side an atom or a constant is a candidate
under `--root-elim-term-terms` (off), in both orientations (below); the
same switch also costs `x = t` the other way, t := x.

A candidate needs x to occur in another conjunct, and x must not occur in
t (`skip-occurs`). x occurs in t exactly when t is an ancestor of x, which
the step computes anyway (below). Whether x occurs in another conjunct is
read from the same walk: an edge from the root to a marked node (or to x)
at a slot other than k. The walk also gives the slots to rebuild, so a
candidate costs the ancestors of x, not the arity of the root `and` (a
scan of the root's arguments did, once per candidate). The rebuilt root
is still a node of n arguments, once per step that fires (the log's `d`
of the root is that size anyway), and once per candidate under the folds
estimate, which costs the root node in the speculation; the trial
estimate does not build it (the old and the new root cost the same).

### The step

For x := t at conjunct k: mark the ancestors of x (its users,
transitively, through the use lists), rebuild every marked node below the
root except through conjunct k, over the rebuilt arguments, with x
replaced by t (`mkShared`: a rebuilt node that exists is reused), and
make the new root `and` with c_k at position k. Then `replace(old root,
new root)` as one e step of class `subst`, `adv [k]`, labels
`root-elim.<kind>`, and `collect` of the old root. The step is a pure
substitution: no folding inside it. The size rules fold what it exposes,
in the size phase after the round.

The rebuild runs in a speculation. Its gain decides (below); a rejected
candidate leaves no trace (no node, no step).

Work per step: the ancestors of x. On the ss0 half of the corpus the
ancestors of the substituted constants sum to about the size of the DAG
(0.94x, at most 5.4x on one query), so one step per definition is
affordable; a class with several hypotheses per step would cut the log,
not needed here.

### Cost

The gain of a step is adderCost (the size rules' node cost) of the nodes
it frees minus that of the nodes it makes:

- freed: every rebuilt ancestor (all die: none is in c_k's cone except c_k,
  since t does not contain x), c_k excluded;
- made: the new nodes of the rebuild (a node `mkShared` found is free).
  A new node is free also when the size rules will fold it: every argument
  a constant (or such a node), `=` / `iff` of one node, `or` with `true`,
  `and` with `false`, `=>` from `false` or to `true`; an `ite` with a
  constant condition goes too. The same test on the old ancestors: a fold
  that was possible before the step is not its gain.

Why this cost and not a size bound: the rebuild makes at most one node
per ancestor and the old ancestors die, so a substitution at the root
grows it by at most one node per copy of c_k inside another conjunct, and
never reduces sharing (a shared ancestor is rebuilt once). The gain is 0 unless nodes merge or fold. The trade of
sharing for constants (a numeral that specializes a shared node) appears
only when a substitution applies to some of a node's users, as a
contextual rule under a guard would, not at the root.

Policy (the numbers untuned, each an option):

- const, lit, const-term fire whenever x occurs in another conjunct, also
  at gain 0: a constant shrinks the circuit a bit-blaster makes even when
  the DAG keeps its size (word-level gain 0, bit-level gain from constant
  propagation). That the bit-blaster gains is a hypothesis, not yet
  ablated. `--root-elim-const-costed` costs them like the others.
- atom and term fire at gain >= `--root-elim-min-gain` (1): only when
  something merges or folds. A substitution of gain 0 moves uses from x to
  t and changes nothing a size count sees (`skip-gain`).
- term: `--root-elim-max-def-nodes` bounds t's cone (default 0, no bound:
  the gain already bounds the DAG; the bound is for consumers that expand
  terms).

The gain is an estimate: values other than `true` / `false` are not
computed (so `and(c, ...)` with a folded c is not seen), and what other
rules make of the result (`x - y` after x := y, a linear equation after
x := a * b) is not seen. Such a substitution is skipped at gain 0. The
trial estimate (next) sees them.

### The trial estimate

`--root-elim-estimate=trial` (`RootElimOptions::Estimate::Trial`; the
default stays `folds`). The gain of a costed definition is measured on
the substitution as the size rules would leave it:

- The rebuild runs in a speculation, as the step does. Each tentative node it makes or finds
  (an existing node is in normal form) gets the size
  rules before its users are rebuilt over it: the rules of its operator in
  the port order, the first that changes it fires, again on the result,
  up to `--root-elim-trial-steps` (16) firings or a node that existed.
  The rules run through a `Machine` of the run's rule set, options and
  sort resolver (`runArena` makes it); its builds make tentative nodes,
  as a lookahead chain does ("Lookahead").
- A fanout read in a rule's match or build answers "shared" (at least 2;
  firings that read one are counted, `trial-fanout=`): a new node has no
  users yet and an arena node's fanout after the commit is not known.
  Every rule that reads a fanout reads it only to open a node of fanout
  1 (the private AC variants, `lin.sum`), so "shared" opens less, never
  more. `lin.sum` still opens a linear node whose bases meet another
  argument's, which is the cancellation of `(y + 1) - y`. (A first
  version skipped such a rule, which also skipped `lin.sum` on every sum
  with a linear argument.)
- The gain is a trial dereference over fanout, as the shadow build's
  ("Gain by shadow build"): the new nodes a commit would keep are the
  tentative nodes reachable from the new conjuncts (each costs its
  adderCost); an arena node loses the uses of the dropped tentative nodes
  and of the old root at the rebuilt slots, and gains the new root's; a
  node whose fanout drops to 0 is freed (it gains its adderCost) and its
  arguments lose a use. So a cone that becomes unused below a folded
  ancestor counts too, which the folds estimate missed.
- Then the speculation is rejected, and a candidate that passes is built
  again as the pure substitution and committed: the step and its
  certificate are those of the folds estimate. The size phase after the
  round makes the folds the trial predicted.

What the trial does not model: the DAG-aware policy's cost gates (a trial
fires the first rule that changes a node, as the port does), rules at
the nodes a rule build makes below its result, and rules at the old
nodes (normal already after a size phase). Within a round, an earlier
step leaves its substitution unnormalized until the size phase; a trial
over it would credit that step's folds to the next candidate. So under
the trial the costed kinds (atom, term, term-term) run only in a round
in which no constant definition fired: constants propagate first, and a
costed candidate sees the size rules' normal form, except for the costed
steps of its own round.

A trial can see only what the size rules do. Without `lin.sum` they do
not cancel a linear term outside an equation: `add.normalize` flattens a
sum, folds its constants and sorts it, but does not merge `y` and
`(bvmul y #xff)`, and `bvsub` of a sum stays. So `(y + 1) - y` stays as
it is, with or without the substitution, and x := y + 1 is skipped at
gain 0 by the trial too (`cancel` in the test). With
`--rewrite-lin-sums` the trial's rules include `lin.sum`, which opens
`y + 1` because its base meets `y`, and x := y + 1 fires ("Linear sums",
"With the trial estimate").

### T = t and the orientation

`--root-elim-term-terms` (`RootElimOptions::termTerms`, off). A root
`T = t` whose sides are neither atoms nor constants is a definition in
both orientations, and so is an `x = t` with x an atom (t := x, which
replaces the occurrences of t by x). Both orientations go through the
checks (x occurs elsewhere, x not in t, nothing eliminated in t) and the
estimate; the one of larger gain is taken, against `--root-elim-min-gain`
as before. Ties keep the base orientation: x := t for an atom x, and for
T = t the side of higher rank replaced by the other (toward smaller
terms), the term order breaking a rank tie. A step whose x is not an atom
is labelled `root-elim.term-term`; `reversed=` counts the x = t read as
t := x. The certificate is unchanged: `subst` reads (p, q) from the `=`
in either order.

The reversal t := x wins only through rule folds that are asymmetric
between x and t, since the other effects (merges, nodes freed) are the
same in both orientations and a tie keeps x := t. No small input where it
wins strictly has been found (the size rules treated the atom and the
term alike in every shape tried), so `reversed=` is 0 in the tests and
this path is untested.

A non-atomic x joins the eliminated set (its node id) as an atom does,
and the cone walk of t refuses any eliminated node, not only atoms, so a
later definition never reads T = t back the other way. With the switch
off the set holds atoms only, as before.

### Orientation, cycles, order

- Orientation: a constant side is t; an atom side is x; two atoms by uses.
- No cycles: x does not occur in t. A non-constant definition eliminates x
  for the rest of the run, and a later x = t whose x or t holds an
  eliminated atom is skipped (`skip-eliminated`), so a definition is never
  read back the other way. After x := t, x occurs only in c_k.
- Order in a round: const, then lit, then const-term, then atom, then
  term (then term-term); within a kind by conjunct position. Under the
  trial estimate the last three run only in a round without a constant
  step. Positions are stable within a
  round (a step keeps the root's arity), and each step re-reads its
  conjunct from the current root (an earlier step may have rewritten it).

### Rounds and the other phases

`runArena`: the size phase (the policy's rules, as without the flag),
then rounds of root elimination, each followed by a fresh size phase on
the same arena and log; a round that substitutes nothing ends the loop.
The loop runs to the fixpoint. `--root-elim-rounds` (10000) is a
safeguard, not a tuning: an atom that a round substitutes by a constant
or a term never occurs outside its definition again (no rule makes an
atom), but a non-atomic term with a constant value (`const-term`) can be
made again by the size rules, so no measure bounds the rounds. A run that
reaches the bound prints `capped=1` and warns `root-elim.round-cap`. (The
bound was 32 until firedancer `txn-pf-v1-reach-acct` needed 440, below.) The
size phase after a round is incremental (`--root-elim-incremental`, on):
it starts from the nodes the round made and the users of nodes the round
left private (a fanout guard may hold now), not from every node
(`Scheduler::restrictStart`). The size phase folds what a
round exposed: new constant conjuncts (`and` flattened into the root,
`x = 5 + 3` folded) are the next round's definitions. Literals cascade
through guards: on the corpus, root elimination converged in at most 24
rounds; with a bound of 8, 32 of the 311 queries stopped at the bound.

The size rules never undo a substitution (no rule replaces a constant by
a term). The bit-blast rule set (a phase after the size rules on another
line of work) would run after the last size phase of the loop: the size
rules sort sums by the term order and would undo its chains.

One log and one rule file for all phases: the subst steps have no rule
program (`rid`), only the class.

A chain of guard literals needs one round per link: firedancer
`txn-pf-v1-reach-acct.ss0` has 440 (690 substitutions, 678 of them
literals), each literal exposed only by the size rules folding the
previous one. Under the old bound of 32 its output stayed at 2.91M CNF
clauses of our back end; at the fixpoint 2.41M (and 0.67M with linear
equations, "Linear equations"). Rewrite time: 21 s capped, 237 s to the
fixpoint with whole-cone size phases.

Incremental size phases (`--root-elim-incremental`, on; solve-eqs' phase
loop the same, `--solve-eqs-incremental`):

- A phase starts from the nodes the round made, the nodes it left
  private and their users, and the waiters of the last phase whose
  trigger the round fired (`Rewriter::WaitCarry::triggered`: a watched
  fanout out of its range, a node made with a waited-for structure).
- The last phase's open waits (rejected candidates waiting for a fanout
  change or a structure, "Revisiting rejected candidates") are open again
  in the next one (`Rewriter::giveWaits`), as if one Rewriter had run
  both, and so is the mffc.users probe cache (`Rewriter::takeProbes`,
  `giveProbes`; valid by the arena's cone flags and the probes' reads, as
  within a run). Two triggers are not seen across the runs: a structure
  that appears by patching an existing node between them, and a fanout
  that leaves its range and returns between them; the sweep below covers
  those.
- The engine's wakes do not cover every retry that a whole-cone phase
  makes. On txn the incremental fixpoint left 134 steps for a whole-cone
  phase (bv.eq.linear 96, add.private 18, add.extract 8, add.normalize 7,
  bool.and 5). So when a round substitutes nothing, a whole-cone size
  phase checks the fixpoint (`sweep-fired=` on the output line); if it
  folds anything, the rounds go on. A whole-cone phase after the result
  fires nothing.
- Queuing every waiter instead (not only those whose trigger fired)
  reaches the whole-cone path's output byte for byte, at 177 s.

txn-pf-v1, rewrite time (one machine, other load; the same arm before and
after):

| path | whole-cone phases | incremental, every waiter | incremental + sweep (default) |
|---|---|---|---|
| `--rewrite-root-elim` (440 rounds) | 237 s | 236 s (177 s with the probes kept) | 122 s |
| `--rewrite=dag`, solve-eqs uncapped (408 phases) | 273 s | 204 s (147 s with the probes kept) | 93 s |

The default path's output is not byte-identical to the whole-cone one: a
different order of the same rules reaches another fixpoint (45,527 nodes
against 46,026 on the root-elimination-only arm; our back end's CNF
609,785 against 609,393 clauses with linear equations, +0.06%). Of the
35 gap queries one other output differs (stellar
`scope-mut3-adoptfrom-nomark-K1`, same CNF, 1,672 clauses); the sweep
folds something on 3 of them.

Effort (`sea-terms --rewrite-effort=full|fast`, full by default): fast
bounds root elimination and solve-eqs to 32 rounds / phases each (the
old bounds), never runs the whole-cone check of the fixpoint, and does
not warn when that preset bound is reached (`capped=` is still
reported). The steps are those of full, fewer: every log certifies the
same way. An explicit `--root-elim-rounds` or `--solve-eqs-rounds`
replaces the preset bound and warns when it is reached (the user asked
for that bound as a safeguard); the whole-cone check stays off. On the
35 gap queries and the two other txn-pf-v1 queries (`--rewrite=dag
--rewrite-root-elim`; rewrite time, our back end's CNF clauses):

| queries | full | fast |
|---|---|---|
| all 37 (sum) | 216 s, 7.90M | 38 s, 11.40M |
| txn-pf-v1-reach-acct | 98 s, 0.61M | 13 s, 2.75M |
| txn-pf-v1-mut-read | 49 s, 0.96M | 7 s, 1.57M |
| txn-pf-v1-reads | 58 s, 0.96M | 8 s, 1.71M |

Only the three txn-pf-v1 queries change in CNF; of the other 34, 33
outputs are byte-identical and stellar `scope-mut3-adoptfrom-nomark-K1`
differs with the same CNF (the sweep's work); no verdict changes. On the
default path (`--rewrite=dag`, solve-eqs) the three take 129 / 85 / 79 s
full and 10 / 5 / 5 s fast (CNF 0.61M / 0.96M / 0.96M against 2.87M /
1.56M / 1.72M). Fast logs of nki N2-D2-K4, step-vs-cancel and
txn-pf-v1-mut-read certify with both checkers, Lean fallback 0.

Where the time goes now (perf, the default `--rewrite-root-elim` path,
122 s): the size phases 86%, root elimination's rounds 3.8%. The group
phase takes 39% (`proposeUsers` 20%: it still walks the whole cone for
shared sums each phase; the probes it recomputes 14%), the rules at the
nodes 38% (the `and` rules on the 30k-argument root 17%,
`bv.eq.linear-deep` and its leaf walks 21%). Next: propose only for the
shared sums whose users the phase touched; the root conjunction.

Before (the first incremental version, each phase a new Rewriter with
an empty probe cache, 152 s): the size phases 86%, 56% in the group phase
(`proposeUsers` 43%), the rules at the nodes 24% (the `and` rules on the
root 12%), root elimination's rounds 2.9%.

### Results

Corpus: the 311 pure bit-vector queries of the term-format corpus (140
with the top-level fold of sea-vc on, `def`; 171 with it off, `ss0`),
each rewritten from its input by `--rewrite=dag` (off) and `--rewrite=dag
--rewrite-root-elim` (on), default options.

Steps: 534 (def, 21 queries changed) and 6,445 (ss0, 162 changed): const
580, lit 4,764, const-term 1,441, atom 194, term 0. Skipped at gain 0:
1,394 (mostly x = y with nothing to merge), x in t: 32. The output DAG:
ss0 629,900 -> 506,286 nodes (0.80), def 253,806 -> 251,193.

Certificates: all 311 logs accepted by both checkers (Python `ok`, Lean
`checked`; 6,979 subst steps). The Lean checker needed its SAT fallback
for 523 subst steps of 21 queries (stellar, two vcc): see "Open". A fix
to the Lean subst class is pending.

CNF clauses after z3's pipelines (rlimit-bounded; ratio of sums, geometric
mean and median of per-query ratios (A+1) / (B+1), in every row):

| comparison | def sum / gm / med | ss0 sum / gm / med |
|---|---|---|
| naive: on / off | 1.001 / 0.859 / 1.000 | 0.342 / 0.418 / 0.744 |
| on: propagate-values + naive / naive | 1.000 / 1.000 / 1.000 | 1.000 / 1.000 / 1.000 |
| simplify + naive: on / off | 0.998 / 0.856 / 1.000 | 0.309 / 0.388 / 0.540 |
| simplify + naive (on) / propagate-values + naive (off) | 0.482 / 0.586 / 0.556 | 1.058 / 0.954 / 1.000 |
| simplify + naive (on) / solve-eqs + naive (off) | 0.469 / 0.479 / 0.508 | 0.966 / 0.924 / 1.030 |
| solve-eqs (max_occs 2) + naive: on / off | 0.976 / 0.829 / 1.000 | 0.477 / 0.433 / 0.556 |
| full qfbv: on / off | 1.003 / 1.000 / 1.000 | 0.999 / 0.948 / 1.000 |
| ours (the certified bit-blaster's CNF): on / off | 0.997 / 0.788 / 1.000 | 0.421 / 0.508 / 0.718 |
| ours, LRAT steps (unsat on both sides) | 0.989 / 0.500 / 1.000 | 0.683 / 0.461 / 0.736 |

No verdict changed (156 unsat, 153 sat on both sides; two queries the
certified back end did not finish within its SAT limit before are sat
now).

Reading:

- After root elimination z3's propagate-values finds nothing (1.000 on
  every query): the pass covers its propagation.
- propagate-values and solve-eqs run z3's rewriter on what they change, so
  they are compared with our output plus z3's `simplify` alone. There,
  on ss0 our pass matches propagate-values (sum 1.06, gm 0.95) and is
  close to unbounded solve-eqs (sum 0.97, gm 0.92, median 1.03), which
  also drops definitions (our output keeps `x = t`). On def the
  comparison is dominated by z3's rewriter, not by root facts
  (`--vc-fold-top-eqs` left none).
- z3's own preamble (full qfbv) gains little from the pass: it did the
  same work before.
- Without `simplify`, `naive (on)` is behind `propagate-values (off)`
  (ss0 sum 1.20): the residue is z3's rewriter (one query: naive 70,723
  clauses, simplify 5,995, and propagate-values finds nothing on our
  output), a gap of the size rules, not of root elimination.

SAT validation (z3 default solver, rlimit-bounded, three seeds, median
rlimit count) on 18 queries whose solving moved under earlier rewrites or
z3 bumps: geometric mean 0.91 on / off, no verdict changed. Best: a
firedancer reachability query (ss0) at 0.07 (every seed below every seed
off). Worst: a vcc query (ss0) at 2.15 (every seed); its CNF after z3's
full pipeline grows from 16,805 to 29,167 clauses while the size after
z3's preamble is the same, so the cost is in z3's bit-level passes, not
examined yet (Open).

### Results: the trial estimate and T = t

The same 311 queries, from the same inputs, against the base pass
(default options, `folds`): `trial` is `--root-elim-estimate=trial`,
`trial+tt` adds `--root-elim-term-terms`, `folds+tt` is the switch alone.
With both options off, every log and output term file is byte-identical
to the base pass's.

| arm | steps | const | lit | const-term | atom | term | term-term | skip-gain | skip-occurs |
|---|---|---|---|---|---|---|---|---|---|
| base | 6,979 | 580 | 4,764 | 1,441 | 194 | 0 | 0 | 1,394 | 32 |
| trial | 7,070 | 580 | 4,764 | 1,449 | 277 | 0 | 0 | 1,228 | 83 |
| trial+tt | 7,070 | 580 | 4,764 | 1,449 | 277 | 0 | 0 | 1,228 | 83 |
| folds+tt | 6,979 | 580 | 4,764 | 1,441 | 194 | 0 | 0 | 1,394 | 32 |

The skip counters count attempts, one per candidate and round, so they
also move with the number of rounds that reach the costed kinds. The
trial adds 83 atom steps and 8 const-term steps that the constants
they expose make, in 11 queries (firedancer step queries, one nki, one
stellar); the other 300 logs are the base's. The output DAG: ss0 506,286
-> 505,709 nodes (0.9989), def 251,193 -> 251,161. No x = t fires under
either estimate, and `--root-elim-term-terms` changes nothing: after the
size rules the corpus has no root `T = t` and no root `x = t` with t not
a constant. A census of the output's root conjuncts finds `x = y` (1,070,
in 18 queries; the remaining skip-gain candidates: nothing merges or
folds), `T = c` (484, mostly `bvand` of two `ite`s and `concat` of atoms
equal to a numeral) and Boolean terms. The kinds are for producers whose
queries have such roots; this corpus has none.

CNF clauses on the 11 changed queries (the other 300 outputs are the
base's), z3's naive pipeline (`bit-blast`, `tseitin-cnf`) and the
certified back end's CNF:

| | DAG nodes | z3 naive | ours |
|---|---|---|---|
| base | 35,824 | 1,338,562 | 1,906,134 |
| trial | 35,215 | 1,289,450 | 1,840,308 |
| trial / base | 0.983 | 0.963 | 0.965 |

Most of it is three firedancer queries (`step-claims-cancel`,
`step-claims-frag`, `step-revert`: 180 nodes, about 14,000 z3 clauses
and 20,000 of ours each); three grow slightly (at most 0.3%). No
verdict changed. Certificates: the 11 changed logs (388 subst steps)
are accepted by both checkers, with no step left to the Lean checker's
SAT fallback.

Cost: the rounds themselves (size phases excluded) take about the same
time under either estimate on the corpus, so the trial costs about what
the folds estimate does: it does not build the root node of a rejected
candidate, which the folds estimate does, and that pays for its rule
tries. The overhead of the pass is in the size phases after each round,
not in the estimate.

### Open

- The Lean checker reads the hypothesis's constant by the view's handle
  of its class (`skey`: a node whose handle is a `true` / `false`
  literal). When a step rebuilds a node congruent to one an earlier step
  proved `false` (`and(false, c)` after the size rules folded the old
  one), the elaborator can make that node the handle of `false`'s class,
  and the hypothesis (l, false) no longer matches; the SAT fallback then
  proves the step. The Python class reads the class's constant and
  accepts. A fix belongs in the checker (a class constant as the key, or
  a literal as the handle); the pass is not changed around it.
- The folds estimate sees merges and immediate folds only; the trial
  estimate sees the size rules (up to the limits above) and is not the
  default: on the corpus it gains 0.1% of the DAG at no extra cost, too
  little to decide. With `lin.sum` the trial sees a cancellation such as
  `(y + 1) - y` after a substitution, but the corpus has no root
  definition with an arithmetic side ("Linear sums", "With the trial
  estimate").
- A root `concat(a, b) = c` stays one const-term definition; splitting it
  into `a = c_hi`, `b = c_lo` (a size rule) would make the atoms constants.
- Contextual substitution under `or`, `=>` and `ite` guards (the class is
  the base for it) is not done.
- The vcc query whose CNF after z3's full pipeline grows 1.7x with the
  pass (SAT validation above): mechanism not found yet.
- Every number and switch (rounds (10000, a safeguard), min gain 1, no
  size bound, constants uncosted, const-terms on, the folds estimate, 16 trial steps,
  term-terms off) is untuned.
- Orientation by cost over all candidates of a class, solved forms of
  linear equations, one step for a batch of substitutions and dropping
  the eliminated definitions: SolveEqs.md (design).

### In z3

z3's `solve_eqs` (the tactic and the simplifier) eliminates variables:
it orients `x = t` by its own tests (x an uninterpreted constant, no
occurrence of x in t, `max_occs`), and also solves linear equations for a variable through its
theory solvers (`extract_eqs`, `solve_eqs.theory_solver`) and, with
`context_solve`, under guards; it substitutes over the whole goal and
moves the definition to the model converter, so its result is only
equisatisfiable. A z3-native form of this pass would keep the definition
(no model converter needed), take a non-atomic left side through
`expr_substitution`, which already maps arbitrary terms, and decide each
substitution by its effect: apply the substitution and `th_rewriter` to
the conjuncts that contain x, compare the shared size of the old and the
new conjuncts (`get_num_exprs` counts a shared subterm once, a stand-in
for the adder cost), and drop the new terms if it did not shrink.
Reference counting frees the dropped terms, so a rejected trial needs no
speculation machinery; what z3 would need is a cheap way to find the
conjuncts that contain x (a parent index over the goal, which the
arena's use lists give for free), a rewriter cache that survives the
trials, and a per-term cost the simplifier can read. Hypothesis: the proof of a
step is z3's `subst`-like rewrite under the hypothesis `x = t`, which its
proof objects can express as a `rewrite` justified by the definition.

## Linear sums

Code: `linSumBuiltin` (`lib/Expr/ArenaBvRules.cpp`), the rule `lin.sum`
of `bvSliceDag`, `Budgets::linLeaves`. Front end: `sea-terms
--rewrite=dag --rewrite-lin-sums` (off by default; the machine option
`lin.sum`). Test: `test/Expr/arena-lin-sum.test`.

The size rules normalize a sum as a multiset of terms (`add.normalize`,
`add.private`: flatten, fold numerals, sort) and decide equations as
linear forms (`bv.eq.linear`). Outside equations nothing reads a sum as
a linear combination: `y + y * 255` keeps both terms, and `(y + 1) - y`
and `x - (x - z)` stay, because `bvsub` is folded only for a numeral
(`sub.const`) or one node on both sides (`sub.self`). Root elimination
exposed it: a substitution whose gain comes from such a cancellation is
estimated at gain 0 and skipped ("Root elimination", Open).

### The rule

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
- Emitted: a coefficient k at most 2^(w-1) is positive (the term, or
  `t * k`); a larger one is negative, -k mod 2^w, and its term goes to N.
  With N empty the result is the sum of P, the constant last (the form of
  `add.normalize`). Otherwise it is `P + c - N`, `-N` (`bvneg`) when P
  and c are empty, or `P + c + -N` when no `bvsub` may be made (below).
- Budget: 64 bases over all arguments (`Budgets::linLeaves`, untuned);
  over it the rule does nothing (counted, `RewriteStats::overBudget`).

Constraints from the engine:

- The potential counts `bvsub` nodes first (elim: "Termination"), so a
  step that makes a `bvsub` and frees none is never admitted. The rule
  emits `P - N` only when the step frees one: the root is a `bvsub`, or
  an opened `bvsub` dies with it. Otherwise it emits `P + c + -N`. The
  termination argument is unchanged.
- Cost guard: the rule is cost-gated, so the policy fires it at gain >= 0
  and only if the potential drops. Opening a shared node keeps it alive:
  `(a + b + c + d) - a` with the sum used elsewhere would make `b + c +
  d` next to it (gain -w) and is rejected; `x - (x - z)` with `x - z`
  shared folds to z (gain w: the outer `bvsub` goes, the shared one
  stays).
- The form by cost: `P - N` and `P + -N` cost the same under adderCost,
  and `P - N` is one adder with a carry-in in a bit-blaster, so it is
  taken where allowed. adderCost would prefer `t * (2^w - k)` for a
  negative term (one `bvmul`, w, against a `bvneg` or the `bvsub`), but it
  counts a `bvmul` as w whatever its constant, while a bit-blaster builds
  one adder per set bit of the constant, and -k has the high bits set. A
  first corpus run with that choice turned `0 - 4 * a` (64 bits) into `a
  * #xff..fc`. Negative coefficients therefore never become multipliers:
  a bit-level decision that adderCost cannot express, and a reason to give
  bvmul by a numeral a cost by its constant (open).

The `~x + 1` forms of the bit-blast rule study ("Bit-blast rules" on its
branch) made the CNF larger and are not used; `bvneg` appears only where
no `bvsub` may be made or nothing is positive.

Certification: each step is one `e` step of class `lin`, which compares
the linear forms of both sides read through every linear node (shared
ones too), so no widening was needed.

### Results

On the 311 pure corpus queries (`--rewrite=dag`, with and without root
elimination), with the flag off the outputs are byte-identical to the
rewriter without the rule (311 of 311 in both arms). With it on:

| measure | dag def | dag ss0 | dag+root-elim def | dag+root-elim ss0 |
|---|---|---|---|---|
| queries changed | 43 | 30 | 43 | 30 |
| adderCost, sum ratio | 0.9986 | 0.9978 | 0.9985 | 0.9994 |
| DAG nodes, sum ratio | 0.9999 | 0.9997 | 0.9999 | 0.9999 |
| z3 naive CNF clauses, sum ratio | 1.0014 | 0.9957 | 1.0018 | 1.0024 |
| our back end's CNF clauses, sum ratio | 0.9974 | 0.9968 | 0.9974 | 0.9982 |
| our back end's LRAT steps (unsat), sum ratio | 1.136 | 0.964 | 1.137 | 0.995 |

- adderCost drops on 33 queries and rises on none; the node count rises
  on 6 (a `bvneg` or an `x * 2` with its numeral in place of a `bvsub`
  or `x + x` of equal cost).
- 329 `lin.sum` steps in 74 queries (333 with root elimination); every
  changed query certifies with both checkers, no Lean fallback.
- No sat / unsat verdict of our back end changed; one query that hit the
  SAT limit is now solved (sat).
- The LRAT steps of the def queries are dominated by six nki scatter
  queries whose unsat proofs grow from 41k to 216k steps (three) and from
  313k to 454k (three) at the same clause count: solver search on a
  reordered CNF, not CNF size. The z3 naive CNF grows most on
  three vcc byte-buffer queries (up to 15%) where `(a + b) - a` became b
  and a shared `x + 16` became `y - 16`; mechanism not examined.
- Root elimination's decisions are the same (its gain estimate does not
  run the size rules: `skip-gain` stays at 1,394).

Default: off. The rule never raises adderCost and certifies, but its
effect on this corpus is small and mixed at the bit level. The gain it
was built for, cancellations exposed by root substitution, needs the
root-elimination estimate to see it first (next).

### With the trial estimate

The trial estimate runs the size rules through a `Machine` with the run's
options, so `lin.sum` is in its rule set when the flag is on. A first
version of the trial skipped every rule that read a fanout, and `lin.sum`
reads one for each linear argument, so it never fired on `(y + 1) - y`;
the trial now answers such a read "shared" ("The trial estimate").

The 311 queries, four arms, all with `--rewrite=dag --rewrite-root-elim`:
(a) the defaults, (b) `--rewrite-lin-sums`, (c) `--root-elim-estimate=
trial`, (d) both.

| arm | steps | const | atom | skip-gain | queries changed | DAG nodes | adderCost |
|---|---|---|---|---|---|---|---|
| (a) | 6,979 | 580 | 194 | 1,394 | | 1 | 1 |
| (b) | 6,973 | 574 | 194 | 1,394 | 73 | 0.9999 | 0.9992 |
| (c) | 7,070 | 580 | 277 | 1,228 | 11 | 0.9992 | 0.9997 |
| (d) | 7,064 | 574 | 277 | 1,228 | 77 | 0.9991 | 0.9989 |

(lit and const-term steps: 4,764 and 1,441 in (a) and (b), 1,449 in (c)
and (d); no x = t step in any arm. Ratios are of sums over the corpus
against (a).)

On the 77 queries that change in some arm, CNF clauses and the LRAT
steps of our back end (unsat in every arm), as ratios of sums against
(a); z3's naive pipeline is the P8c one (`bit-blast`, `tseitin-cnf`, the
division operators as their `_i` forms):

| arm | z3 naive CNF | our CNF | our LRAT steps | LRAT without nki scatter |
|---|---|---|---|---|
| (b) | 0.9972 | 0.9969 | 1.046 | 0.977 |
| (c) | 0.9981 | 0.9970 | 1.006 | 1.007 |
| (d) | 0.9951 | 0.9939 | 1.048 | 0.979 |

- The two switches do not interact on this corpus: (d) is (b) plus (c).
  The root-elimination counters of (d) are those of (c), the trial makes
  the same number of rule firings with and without `lin.sum`, and no
  trial reads a fanout. The DAG and adderCost changes of (d) are the sums
  of those of (b) and (c), and so are our CNF changes.
- The reason is the corpus, not the estimate: no root conjunct of any
  input query is an equation with an arithmetic side (75 such equations
  sit under an implication guard), and after the size rules the root
  equations are `x = c`, `x = y` and `T = c` with T a `bvand`, `bvxor` or
  `concat`. Root elimination substitutes atoms by atoms and constants
  only, so there is no `y + 1` to cancel.
- No verdict of our back end changes; 77 of 77 changed logs of (d)
  certify with both checkers, no step left to the Lean checker's SAT
  fallback.
- The LRAT rise of (b) and (d) is the six nki scatter queries of
  "Results" above (same clause count, more search); without the 18 nki
  scatter queries (23 unsat queries left) LRAT drops by about 2% in (b)
  and (d).

Defaults stay off for both. Each gives a fraction of a percent; the
combination gives the sum of the two, not more. Cancellations after
substitution need definitions with arithmetic sides, which on this
corpus appear only under guards: contextual substitution ("Root
elimination", Open) is the place where they could matter.

Open:
- `bv.eq.linear` still cancels by node identity only: `x * 3 = x + y`
  is not `x * 2 = y`. The same coefficient merge applies there.
- adderCost counts a `bvmul` by a numeral as w whatever the constant.
- The z3 naive CNF regressions on the vcc queries.
- `Budgets::linLeaves` (64) is untuned.

### z3

z3's polynomial rewriter (`poly_rewriter`, the `bvadd` / `bvmul` part of
`bv_rewriter`) does the same normalization by term: `bvsub` becomes
`a + (-1) * b`, monomials with one power product are merged and zero ones
dropped, and with `flat` every nested sum is opened (`som` also
multiplies out products). It has no notion of a shared sum: flattening
a sum used by several users copies its terms into each, which on a sum
chain grows the adders by orders of magnitude (the `sum-chain` family,
"Candidates, engine, scheduler"), and its normal form keeps negation as
a multiplication by -1 for the bit-blaster. The DAG-aware version adds a
use count per node (open a nested sum only when it dies with its user or
when a cancellation needs it), a cost guard on the whole step (adders
freed minus made, reused nodes free), and an emitted form chosen by
adder cost (a subtraction for negative coefficients). In z3 this would
be a `dependent_expr_state` simplifier, or a mode of `poly_rewriter`
that reads formula-local use counts.

## ite chains

Code: the four `ite.chain` programs of `bvSliceDag`
(`lib/Expr/ArenaBvRules.cpp`). Front end: `sea-terms --rewrite=dag
--rewrite-ite-chains` (on by default, `=false` turns it off; the machine
option `ite.chain`).
Test: `test/Expr/arena-ite-chain.test`.

An ite whose arm repeats an arm of an inner ite selects between two
values only, under a combined condition. `bv.ite-merge` covers two of
z3's four one-sided cases (`ite(c, x, ite(d, x, y))` and `ite(c, ite(d,
x, y), y)`); the size rules had no rule for the other two, and none for
two inner ites over one pair of arms. Example: `ite(a or b, 0, ite(c, v,
0))` stays as two 8-bit multiplexers.

### The rule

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
the other rules (`bool.or` flattens `or(or(a, b), not c)`, `bool.neg`
folds `not not d`, `bool.ite-and-or` turns a Boolean ite with a constant
or repeated arm into a connective).

The gate. The rule never decides on sharing itself; it is cost-gated,
and the engine's gain ("Gain by shadow build") decides. For an ite of
width w (adderCost: w per ite, 1 per not, and, or, Boolean ite):

- programs 1, 2: the root is replaced by an ite (w for w), the inner ite
  is freed only if it dies with the root (w), and the new connective and
  not cost 1 each unless they exist: gain w - 2 for a private inner ite,
  -2 for a shared one. A width-1 ite never pays (gain -1);
- programs 3, 4: two inner ites, a Boolean ite (1) and for 4 a not:
  gain 2w - 1 (or 2w - 2) when both are private, w - 1 (w - 2) when one
  is shared, below 0 when both are.

Programs 1 and 2 at gain 0 (w = 2) do not pass: the potential's cost
component stays and its ops component rises. The test pins the rejected
cases: a shared inner ite under program 1, both inner ites shared under
program 3, width 1.

Certification: every step is one `e` step of class `bool`, which
decides it as a truth table over the conditions with the arms as leaves
(both checkers; the corpus counts and one limit are under Results). The four
programs are `smt-bounded` (22 instances each). `Machine::match` now
skips a rule whose machine option is off for every rule; before, only
lemmas read `RuleDef::option`.

### Results

On the 311 pure corpus queries, `--rewrite=dag --rewrite-root-elim`
without (re) and with (ite) the flag. The rule fires on 100 queries
(19,422 steps: program 1 17,029, program 2 2,118, program 3 226, program
4 49) and changes exactly those outputs.

| measure (sum over 311) | re | ite | ratio | better / worse |
|---|---|---|---|---|
| adderCost | 3,789,697 | 3,645,201 | 0.962 | 98 / 1 |
| DAG nodes | 757,479 | 748,533 | 0.988 | 50 / 41 |
| z3 naive-aig CNF clauses | 20,428,347 | 20,117,883 | 0.985 | 78 / 19 |
| z3 simplify + naive-aig CNF clauses | 16,806,587 | 16,844,682 | 1.002 | 44 / 51 |
| sea-arena-solve CNF clauses | 31,298,269 | 30,791,776 | 0.984 | 93 / 6 |
| sea-arena-solve AIG nodes | 15,750,148 | 15,424,288 | 0.979 | 94 / 5 |

By suite (adderCost; z3 naive-aig; sea-arena-solve clauses): stellar
(41 queries fire) 0.937; 0.931; 0.927, firedancer (25) 0.979; 0.996;
0.992, vcc (33) 0.973; 0.994; 0.994, nki (1) 1.000 in all three.

- The gap that z3's `simplify` still finds on our output (naive-aig
  minus simplify + naive-aig) shrinks from 3.62M to 3.27M clauses, 9.6%.
  After
  `simplify` both arms are within noise (+0.2%): z3 makes the same merges
  itself, so the remaining difference is the shapes the two orders leave.
- Verdicts: sea-arena-solve decides every query in both arms with the
  same verdict (156 unsat, 155 sat); z3's aig pass decides one more query
  (unsat) before the CNF in the ite arm.
- adderCost rises on one query (+1, a vcc query, through a different
  later rewrite) and DAG nodes on 41 (a not and a connective replace an
  ite; the measure is not node count).
- z3 naive-aig grows on 19 queries, most on two vcc `string_eq_*
  _ignore_case` queries (+5.3%, +6.8%), where 16 steps of program 1
  rewrite `ite(g, x, ite(i = k, 0, x))` to `ite(not(i = k) or g, x, 0)`
  for byte loads x with one guard g. sea-arena-solve shrinks on both. The
  pattern alone, 8 copies with a shared guard, shrinks z3's naive-aig
  CNF (1767 to 1396 clauses), so the growth comes from the context
  (hypothesis: the bit-level products of g with x that other ites over g
  and x share before the step; not examined).
- Certification (both checkers, on the 100 queries where the rule
  fires): 100 pass both with no Lean fallback. On one stellar query
  (`scope-spec-K2`, def) a program 1 step has a condition c that is an
  `or` of 22 arguments on both sides. The `bool` class opened c at every
  abstraction depth (its truth table needs the inner ite and `or(c, not
  d)` opened, and c sits at depth 1 and 2) and gave up after 4096
  assignments: Python rejected the step, Lean needed 2 SAT fallbacks.
  The class now first keeps the nodes both sides share as atoms ("Rule
  classes", bool), and both checkers decide the step in the class. A
  sample of 30 queries without the flag certifies alike before and after
  (no fallback, the same Lean class counts).
- With the flag off the outputs are byte-identical to the rewriter
  without the rule (311 of 311).

### Default

On by default in `sea-terms --rewrite=dag`, the size rules of the
DAG-aware set; `--rewrite-ite-chains=false` turns it off, and then the
outputs are those of the rewriter without the rule. The precondition for
the default was that every step certifies in both checkers without
fallback: it holds (see Results: 100 of 100 queries where the rule fires,
no Lean fallback; the same check with the default on, 10 of those queries across the four suites: both checkers ok, Lean fallback 0 on all). The rule
lowers adderCost on 98 of 100 queries where it fires, our back end's CNF
on 93 (6 worse), and z3's naive-aig CNF on 78 (19 worse); the gate keeps
every shared inner ite.

Where the default does not apply: other policies (the rule is in the
DAG-aware set only), and the comparison against SeaM (`sea-rewrite-bench
--arena`, `sea-vc --x-arena-compare`), which mirror SeaM's own options
(`machineOptions`) and have no flag for it: SeaM has no ite.chain, so the
comparison keeps the rule off to stay a comparison of the same rules.
`runArena` takes the machine options from its caller and has no default of
its own.

### Open

- Per-candidate gain only: a shared inner ite whose every user is an
  ite.chain root dies only when all of them fire, and no single step sees
  that (gain -2 each). `mffc.users` groups the users of a shared sum
  only; extending it to an ite is the same mechanism.
- The z3 naive-aig growth on the vcc `string_eq_*` queries.
- `ite(c, k, x) = k` -> `c or x = k` is already done by `cmp.ite-push`
  (then `bool.ite-and-or`), cost-gated the same way: it fires when the
  ite is private and the compare tree pays.

### z3

z3's `bool_rewriter::mk_ite_core` with `ite_extra_rules` (and
`elim_ite`) has the same four one-sided rules and the two two-ite merges,
plus the same-condition cases (`bool.ite-same-cond` here), and
`try_ite_value` lifts an equation with a value over ite arms (`cmp.ite-
push` here). It applies them to every ite whatever the inner ite's other
users: on a shared inner ite the rewrite keeps the inner multiplexer for
the other users and adds the combined condition, so it costs gates. The
DAG-aware version is the same rule set with one gate: the step's gain,
computed with sharing (the inner ite counted as freed only when it dies
with the root, reused nodes free), must be nonnegative and the potential
must drop. In z3 this would be a use count in `mk_ite_core`'s callers (a
`dependent_expr_state` simplifier that reads formula-local use counts),
the same change "Linear sums" proposes for `poly_rewriter`.

## Comparisons with numerals

Code: `cmpSliceBuiltin`, `cmpRangeBuiltin`, `CmpBuild`
(`lib/Expr/ArenaBvRules.cpp`), `cmpCost` (`ArenaMachine.cpp`), the class
`check_cmp` (`utils/arena-check.py`). Front end: `sea-terms --rewrite=dag`
(on by default, `--rewrite-cmp=false` turns it off; the machine option
`cmp`; sea-rewrite-bench and sea-vc --x-arena-compare pass their own
options and leave it off). Tests: `test/Expr/arena-cmp.test` (the rules,
the cost scoping), `test/Expr/arena-check-cmp.test` (the class),
`sea-arena-dag-test` ("rule cost").

A comparison of a term with a numeral is a w-bit comparator. When the
numeral has low zero bits or high zero (or one) bits, the comparison reads
fewer bits: `x <u 16` is `x[7:4] = 0`. z3's `bv_le2extract`
(`bv_rewriter::mk_leq_core`) makes this rewrite on every comparison it
sees, and its `(bvule r1 (+ r2 a))` case splits a range only for `r1 =
r2` ("other cases ... TBD"). The arena had no comparison rule at all.

### The rules

`cmp.slice` (class `cmp`, cost-gated), for the eight orders with one
numeral side, normalized to `x < k` or its negation:

- unsigned `x <u c`, 0 < c < 2^w: drop the j low zero bits of c (`x <u c`
  iff `x[w-1:j] <u c >> j`); with C = c >> j odd and p its bit length,
  - C = 1: `x[w-1:j] = 0`;
  - high zeros (p < w - j): `x[w-1:j+p] = 0 and x[j+p-1:j] <u C`;
  - high ones (C has q leading ones, then a zero): `not(x[w-1:w-q] =
    ones) or x[w-q-1:j] <u r`, r the bits below the ones; C all ones:
    `not(x[w-1:j] = ones)`;
  - a narrow compare `x[hi:lo] <u C'` is itself a zero or all-ones test
    when C' is a power of two or its low zeros follow ones only;
- signed `x <s c`: the sign test `x[w-1:w-1] = 1` for c = 0, `sign or x <u
  c` for c > 0, `sign and x <u c` for c < 0 (the unsigned part narrowed as
  above); `x >=s 0` is `x[w-1:w-1] = 0`;
- `<=`, `>`, `>=` through `x < c + 1` and the negation; the bounds of the
  domain decide to true or false.

When x is an extract, the slices are taken of its argument (one base term
for the class).

`cmp.range` (class `cmp`, cost-gated): `(x + k) op c`, with `x + k` a
`bvadd` of two arguments, one a numeral, and **private** (fanout 1). The
set of values of `x + k` that satisfy op c is an interval mod 2^w (a
signed order shifts by 2^(w-1)); subtracting k gives an interval [a, b)
of x, mod 2^w:

- empty or everything: false or true;
- a = 0: `x <u b`; b = 0: `x >=u a`;
- a < b: `x >=u a and x <u b`; a > b (it wraps): `x <u b or x >=u a`;

each bound narrowed as `cmp.slice` narrows it, in the same step. x must
not be an extract or another `y + k'` (the class reads `x + k` as k added
to x from its bit 0).

### The cost

Under adderCost a comparison costs 1 (a Boolean node) and an extract its
width, so no narrowing can pay: `x <u 16` (1) against `x[7:4] = 0` (4 +
1). The two rules are judged by `cmpCost` (their own cost, "Per-rule
costs"): adderCost, except that an order comparison costs its operands'
width w (a comparator is a w-bit carry chain) and an extract costs 0
(wiring; it would otherwise count a narrow compare twice). `=` keeps
adderCost's 1, so a zero test of a slice costs 1: cmpCost underestimates
the slice tests and favours the rewrite, like z3, which applies it
unconditionally. Untuned. Every other rule keeps adderCost.

Before the rules carried their cost, `--rewrite-cmp` made cmpCost the
whole run's cost. That alone (both rules off) changed 12 of the 311
corpus outputs and neither adderCost nor the node count: under cmpCost
an extract is free, so `bv.extract.concat` on the low half of a shared
concat costs its width (32 in the stellar `scope-*` queries) and was
rejected; under adderCost it ties and fires. With the cost scoped, the
same 12 outputs differ from the global-cost run, by these steps.

### Sharing and Sage2 family (a)

Sage2 family (a) (the z3 study of QF_BV Sage2 files) is `bit7(u) = 1 and u <u 63` on
one 32-bit `u = 4200 - S`: z3 turns the bound into a slice of u and its
extract push turns the bit into a narrower sum, so bound and bit sit on
two terms and the SAT solver does not relate them. The rule here does
not split them:

- `cmp.slice` reads slices of the compared node itself; the node stays,
  and its other users (the bit) read the same node. The arena has no
  extract-over-arithmetic push (the parity study lists it as not to
  adopt), so the slice is never moved into the sum.
- `cmp.range` moves a bound from `x + k` to x. That would put the bound
  and the bit on two terms when `x + k` has other users, so the rule
  fires only on a private `x + k`. A shared one keeps its comparison,
  which `cmp.slice` may still narrow on the sum (`arena-cmp.test`, the
  shared case: bit and bound both on slices of `s + 4`).

### The class cmp

`check_cmp` (about 110 trusted code lines, 144 with docstrings): a and b are
Boolean; not / and / or are opened, Boolean constants are values, every
other node must be an atom: an order, = or distinct with exactly one
numeral side (by class constant), the other side a view of a base term t
(by class):

    [extract hi lo of] [t + kf, a bvadd of t and one numeral, read as t,
    else] t

The atom holds iff rel(y, c) with y = ((((v + kf) mod 2^w) >> lo) mod 2^m
+ ks) mod 2^m, v the value of t, m the width of the view; a signed order
sets ks = 2^(m-1) and adds it to c, which makes it the unsigned order. All
atoms must read one base t (at most 64 atoms); the Lean class bounds 128 entries with repeats and the not / and / or depth at 16, and a step outside its bounds goes to its fallback.

The decision is by bits. Each atom is a small automaton over the bits of
v from bit 0 up: the carry of + kf from bit 0, the carry of + ks from bit
lo, and the order of the sum bits against c so far (a differing higher
bit decides). The class runs all atoms together: level 0 is the initial
vector, level i + 1 the successors of every vector of level i under bit 0
and bit 1, merged (at most 4096 vectors per level). After w levels each
vector gives every atom's value; a and b must agree on each.

Soundness: every value v of t takes a path through the levels, so its
vector is among the final ones, and that vector's atom values are the
atoms' values at v (the automaton computes the compare exactly, mod 2^w).
So a and b agree under every interpretation: a plain equality, and the q
claim is unchanged. Complete for the fragment (one base, the bounds).
The Lean checker's class (sea-arena-lean `V/Cmp.lean`, `cmp_sound`) is
the same procedure on the step's view, proved: the automaton's invariant
(ripple-carry adders and the compare from the least significant bit,
`crun_inv`, `crun_final`), the exploration's coverage (`cexplore_covers`),
the atoms' meaning through extract, bvadd, the numerals and the signed
orders (`cAtom_ok`), and the Boolean evaluation (`cEval_ok`).

Cost: the levels hold few vectors (a vector is determined by the prefix
of v up to O(atoms) breakpoints), so a step costs about w * atoms *
vectors; a rule step has at most four atoms.

The class reads one level of extract and one `t + k`; a range over an
extract (an 8-bit field of a 64-bit word plus a numeral) would need the
adder to start at the field's bit, and `cmp.range` does not fire on it
(14 firedancer queries had such steps before the guard).

### Results

On the 311 pure corpus queries, `--rewrite=dag --rewrite-root-elim` (the
current defaults, ite chains on) without (base) and with `--rewrite-cmp`
(cmp). 14,905 cmp steps (cmp.slice about 13,000, cmp.range about 1,900)
in 289 queries; with the flag off the outputs are those of the
rewriter without the rules (311 of 311).

| measure (sum over 311) | base | cmp | ratio | better / worse |
|---|---|---|---|---|
| adderCost | 3,645,201 | 4,025,674 | 1.104 | 10 / 277 |
| cmpCost | 4,332,994 | 3,641,081 | 0.840 | 287 / 0 |
| DAG nodes | 748,533 | 778,065 | 1.039 | 4 / 283 |
| z3 naive-aig CNF clauses | 20,117,883 | 18,289,600 | 0.909 (gm 0.865) | 234 / 22 |
| z3 simplify + naive-aig CNF clauses | 16,844,682 | 16,991,666 | 1.009 (gm 0.978) | 125 / 79 |
| sea-arena-solve CNF clauses | 30,791,776 | 29,248,023 | 0.950 | 284 / 0 |
| sea-arena-solve AIG nodes | 15,424,288 | 14,789,052 | 0.959 | 283 / 1 |

(better / worse for z3: by more than 1%.)

- The gap that z3's `simplify` still finds on our output (naive-aig minus
  simplify + naive-aig) shrinks from 3.27M to 1.30M clauses: 60% of it
  closes. After `simplify` the arms are within 1% (z3 makes these
  rewrites itself; nki is 4.6% larger there, vcc 5% smaller).
- adderCost and the node count rise by construction: an extract node
  costs its width under adderCost and a comparator 1; cmpCost, which
  counts the comparator, drops on 287 queries and rises on none.
- z3's `aig` pass depends on the term order: the same query in another
  argument order of its commutative operators, or after a `(check-sat)`
  before the `apply`, changes its CNF by up to 15% (the two-level rules
  and `max_sharing` follow node ids). The table's z3 rows are one order
  per arm, with `(check-sat)` first. Measured with 3 orderings per arm
  and no `(check-sat)` before the `apply`: naive-aig, sum of the
  per-query medians, is 0.922 of base (gm 0.888); 203 queries are better
  in every ordering and 3 worse in every ordering. Of the 22 queries
  worse in the single-order run, most are within that variation.
- Where the slice loses under z3's `aig`: a sum with a numeral, `x + K`,
  whose bound is sliced (`(x + K)[hi:lo] = 0`, cmp.range does not fire
  on a shared sum) while another order comparison reads the same sum.
  With an equality as the other user, or no other user, the slice form
  is smaller; with another comparator it can be larger. The two forms
  are the same function; the difference is in how `aig` compresses the
  adder's carry chain.
- Verdicts: sea-arena-solve decides every query in both arms with the
  same verdict (156 unsat, 155 sat). z3's aig pass decides one query
  (unsat) before the CNF in base and not in cmp.
- Certification: all 311 logs pass both checkers (`arena-certify
  --checker=both`), Lean fallback 0; the Lean checker decides 14,779 cmp
  steps by the class (the rest are trimmed by the elaborator as unused).

The cmp column is the run in which `--rewrite-cmp` made cmpCost the
whole run's cost. With the cost scoped to the two rules ("Per-rule
costs"; the same 311 queries, the defaults with cmp on): 12 outputs
differ from that run, all by `bv.extract.concat` steps that adderCost
admits (gain 0) and cmpCost rejected (10 stellar `scope-*-K2`, 2 stellar
`ttl-*`). adderCost 4,025,674 and the node count 778,065 are unchanged
(no query differs); cmpCost rises by 1,344 (3,641,081 to 3,642,425, 12
queries); sea-arena-solve's CNF (29,248,023 clauses), AIG and verdicts
are those of the global-cost run on all 311 (the byte concats bit-blast
to the same AIG). All 311 logs pass both checkers, Lean fallback 0,
14,779 cmp steps by the Lean class.

### Default

On by default in `sea-terms --rewrite=dag`; `--rewrite-cmp=false` turns
it off, and then the outputs are those of the rewriter without the rules.
The precondition of a default holds (every step certifies in both
checkers without fallback), and our back end's CNF drops 5% with no query
worse. cmpCost is limited to the two rules' gain ("Per-rule costs"), so
the other rules are judged as with the flag off. z3's naive-aig CNF,
measured over several term orders, drops too (Results).

### Open

- cmpCost: an order comparison at width w, an extract at 0, `=` at 1
  (untuned; the zero tests are underestimated). It judges the two rules
  only; the root elimination's trial estimate takes no step of them
  ("Per-rule costs").
- A shared `x + k` whose every user is a comparison would die if all were
  split together (`mffc.users` does that for sums whose users have
  candidates; `cmp.range` proposes none on a shared sum).
- `cmp.range` over an extract operand (a field plus a numeral): the class
  would need the adder to start at the field's bit.
- Signed bounds other than the sign test become `sign or x <u c` / `sign
  and x <u c`. When x is an extension, the slice tests are narrowed to
  its source by `bv.extract.ext` and `bv.eq.ext` ("Extracts of
  extensions", "Equations of extensions"); otherwise the signed high part
  stays a high slice of all zeros or all ones.
- Under z3's `aig`, slicing the bound of a sum with a numeral that
  another order comparison also reads can make the CNF larger (Results).

### z3

z3's `bv_rewriter::mk_leq_core` applies `bv_le2extract` to every `bvule`
(and through `mk_ult`'s negation to the strict orders): `a <=u b` with b's
bits above lnz zero becomes `a[w-1:lnz+1] = 0 and a[lnz:0] <=u b[lnz:0]`,
and the mirror for a numeral on the left; it drops no low bits (the
narrow compare keeps all of them) and has no high-ones case. Its
`(bvule r1 (+ r2 a))` case handles one constant shape. Neither reads
sharing; z3's extract push over sums then moves a slice of a sum into a
narrower sum, which is what separates bound and bit in Sage2 family (a).
The DAG-aware version: slices of the compared node itself, the range
split only on a private sum, and a cost that counts the comparator.

## Extracts of extensions

Code: `extractExtBuiltin` (`lib/Expr/ArenaBvRules.cpp`). Front end:
`sea-terms --rewrite=dag` (on by default, `--rewrite-extract-ext=false`
turns it off; the machine option `extract.ext`). Test:
`test/Expr/arena-extract-ext.test`.

`bv.extract.ext` (class `slice`, cost-gated under adderCost, like the
other extract rules) reads `extract(hi, lo, zext / sext(v))`, v of width
n, through the extension:

- hi < n: `extract(hi, lo, v)` (v itself for all of its bits);
- zero_extend, lo >= n: the numeral 0;
- lo < n <= hi: the extension of v's part, `zext / sext(hi - n + 1,
  v[n-1:lo])`;
- sign_extend, lo >= n: copies of the sign bit, `sext(hi - lo,
  v[n-1:n-1])` (the sign bit itself for one bit).

z3 reads a zero_extend as `concat(0, v)` and pushes the extract into the
concat; this is the same rewrite for both extensions. It is wiring: the
bit-blasted form does not change, and the gain is in what reads the
result (a test of zero bits is decided, a test of v's bits reads v).
Under adderCost a slice inside v replaces an extract by an extract (gain
0, plus the extension when it dies; the potential's rank component
admits it), and a straddling slice or a slice of sign copies of a
shared extension adds a node and is rejected.

It is not an extract over arithmetic (which the arena does not push):
an extract of an extension is wiring on both sides.

Results (311 pure corpus queries, the defaults of `sea-terms --rewrite=dag
--rewrite-root-elim`, against the same run with `--rewrite-extract-ext=false
--rewrite-eq-ext=false`, whose outputs are those of the rewriter before
the two rules on all 311): 973 steps in 168 queries.

| measure (sum over 311) | base | extract.ext | ratio | better / worse |
|---|---|---|---|---|
| adderCost | 4,025,674 | 4,011,959 | 0.9966 | 23 / 7 |
| DAG nodes | 778,065 | 776,294 | 0.9977 | 23 / 5 |
| sea-arena-solve CNF clauses | 22,297,740 | 22,295,895 | 0.9999 | 17 / 0 |
| sea-arena-solve AIG nodes | 14,550,660 | 14,549,875 | 0.9999 | 19 / 0 |
| z3 naive-aig CNF clauses, sum of medians of 3 orders | 17,802,457 | 17,781,929 | 0.9988 (gm 0.9992) | 10 / 4 |

- Every step has gain >= 0 under adderCost; the 7 queries with a larger
  adderCost (+0.03% to +1.4%) take another order of greedy steps
  afterwards (one `bv.concat.merge` fewer).
- z3 naive-aig: better / worse by the median over 3 argument orders (no
  `(check-sat)` before the `apply`), by more than 1%; better or worse in
  every pairing of orders: 2 / 1.
- Verdicts: the same in both arms (156 unsat, 155 sat). All 311 logs pass
  both checkers, Lean fallback 0.

## Equations of extensions

Code: `eqExtBuiltin` (`lib/Expr/ArenaBvRules.cpp`), `seg_eq_lits` and
`check_slice` (`utils/arena-check.py`). Front end: `sea-terms
--rewrite=dag` (on by default, `--rewrite-eq-ext=false` turns it off; the
machine option `eq.ext`). Tests: `test/Expr/arena-eq-ext.test` (the
rule), `test/Expr/arena-check-slice-eq.test` (the class, with a
differential against truth tables).

`cmp.slice` turns a bound on an extension into tests of its slices:
`(sext32 v) <s 2` becomes `sign = 1 or (sext32 v)[63:1] = 0`.
`bv.extract.ext` reads the sign bit as `v[31:31]`, and the 63-bit slice
as `sext32(v[31:1])`, which no rule narrows further. An equation of a
zero_extend with a numeral, `zext(c) = 97`, is common on its own (byte
compares widened to a word).

### The rule

`bv.eq.ext` (class `slice`, cost-gated, adderCost: every rule of `=`
carries the run's cost, `RuleSet::finish`): `X = K`, K a numeral on
either side, X `zext / sext(v)` or `extract(hi, lo, zext / sext(v))`, v
of width n. Bit j of X is bit lo + j of v below n, then a zero bit
(zero_extend) or a copy of v's sign bit (sign_extend):

- zero_extend: a one bit of K at a zero bit of X makes it false; X all
  zero bits (lo >= n) and K = 0 makes it true;
- sign_extend: the bits of K at the copies and at v's sign bit (when the
  slice holds it) not all equal make it false;
- otherwise `v[min(hi, n-1):lo'] = K'`, lo' = min(lo, n - 1), K' the bits
  of K over v's part (the sign bit's for a slice of copies only); v
  itself for all of its bits.

It covers the zero tests, the all-ones tests (`cmp.slice`'s
`not(... = ones)`; the not stays) and any numeral. It makes no order
comparison, so the termination argument with two costs ("Per-rule
costs") is unchanged.

### The class: an equation against a constant

The class `slice` decides bit-vector sides by their segment lists. For
Boolean sides it reads each side as an equation against a constant:

- a side is a Boolean constant (the constant of its class): true is the
  empty set of literals, false is false;
- or `S = T` (the operator `=`, two arguments) with S and T bit-vectors
  of one width w, and the segment list of T all constant bits, else that
  of S (the other side is then S); any other Boolean node is outside the
  fragment and the step is rejected;
- the constant side gives a w-bit value K. Bit j of the other side's
  segment list (from bit 0, the last segment) against bit j of K: a
  constant bit that differs makes the side false; bit i of a term class c
  gives the literal ((c, i), K's bit j); one (c, i) required 0 and 1
  makes the side false. Otherwise the side is its set of literals.

a = b holds iff both sides are false, or both have one set of literals.
Soundness: an equation holds iff each of its bits agrees, and bit j of a
segment list is the constant bit or bit i of term c (the segment lists'
meaning, as for bit-vector sides); so it holds iff every literal holds,
and it is false in every interpretation when two of its bits cannot
agree. Two sides with one set of literals are therefore equal, and two
false sides are equal. The literal sets of a false side are not compared.
`arena-check-slice-eq.test` pins it: the narrowings the rule makes, five
rejections, and 600 random steps over views of two atoms (extensions,
extracts, concats with numerals, widths 1 to 4) against their truth
tables, none accepted false, none true rejected.

The Lean checker's class (sea-arena-lean `V/Slice.lean`, `sliceEq`, in
`slice_sound`) is the same procedure on the step's view; the reference's
constant of a class is a view entry to a constant there. With a Lean
checker that does not have the class, these steps go to its fallback.

### Results

The same 311 queries, both rules on (the defaults) against both off:
`bv.eq.ext` 14,235 steps in 189 queries, `bv.extract.ext` 975.

| measure (sum over 311) | base | both rules | ratio | better / worse |
|---|---|---|---|---|
| adderCost | 4,025,674 | 3,997,286 | 0.9929 | 173 / 7 |
| DAG nodes | 778,065 | 775,664 | 0.9969 | 38 / 40 |
| sea-arena-solve CNF clauses | 22,297,740 | 22,293,294 | 0.9998 | 31 / 0 |
| sea-arena-solve AIG nodes | 14,550,660 | 14,535,936 | 0.9990 | 163 / 0 |
| z3 naive-aig CNF clauses, sum of medians of 3 orders | 17,802,457 | 17,813,330 | 1.0006 (gm 1.0002) | 13 / 12 |

- Nodes rise on 40 queries: a narrowed equation has a new, narrower
  numeral while the old one stays with its other users.
- z3 naive-aig: better or worse in every pairing of orders, 2 / 3. Two of
  the worse have thousands of `zext(c) = K` (byte compares), +6% and +11%
  by the median. The bit-blasted function is the same (our CNF does not
  change there); z3's `aig` builds another structure from it. z3's QF_BV
  solve of the two, 3 seeds each, is in the same range in both arms.
- Verdicts: the same in both arms. All 311 logs pass both checkers with
  the Lean class `sliceEq`, Lean fallback 0.
- The signed bound of the opening example ends as `v[31:31] = 1 or
  v[31:1] = 0`.

### Open

- An equation of two non-constant sides (`zext(a) = zext(b)`) is outside
  the class, and the rule does not fire on it.
- Default on. The Lean class must be in the checker that certifies; with
  an older Lean checker the steps fall back.

## Linear equations

Code: `lib/Expr/ArenaLinEq.cpp` (`include/sea/Expr/Arena/LinEq.hh`),
`runArena`'s linEq. Front end: `sea-terms --rewrite-lin-eqs` (on by
default with `--rewrite=dag`, off with `--rewrite=port`;
`--rewrite-lin-eqs=false` turns it off) and the `--lin-eqs-*` options. Test: `test/Expr/arena-lin-eq.test`.

The gap sample (35 queries, our back end's CNF against z3 and Bitwuzla)
showed that most of Bitwuzla's normalize gain over the arena output is
equalities between linear forms of 64-bit sums: cancellations across the
two sides, negative terms moved over, one canonical difference shared by
several equations. `bv.eq.linear` cancels terms by node identity only
and does not read through `bvsub`, `bvneg` or a product by a numeral.

### The rule

A phase after root elimination and solve-eqs, followed by the size rules.
Every live equation `l = r` of bit-vectors with a linear side (`bvadd`,
`bvsub`, `bvneg`, `bvmul` by a numeral) is read as linear forms over its
bases (every other node, by identity after a hashcons pass; a product by
a numeral is distributed, as the class `lin` reads it). D is the form of
l - r without its constant c0, its terms in the chain order, the leading
coefficient at most 2^(w-1) (else D and c0 are negated). The equation
becomes:

- no base: true or false (`lin.eq-const`);
- one base: `k * T = c` (`lin.eq-num`; `(c1 - k * T) = c2` gives `k * T =
  c1 - c2`);
- more: `P - N = c` (`diff`) or `P + c' = N` (`bal`; c' = -c), P and N the
  terms of positive and negative coefficient (negated), each a
  left-associated chain of binary sums, a term `t` or `t * k`
  (`lin.eq-diff`).

The chain order (`--lin-eqs-order`): bases that occur in more equations
first, ties by term key (`freq`, default), or the term key (`key`); a
family of equations over common bases then shares the prefixes of its
chains (hash-consing). The size phase after the phase flattens a prefix
that only one equation uses (`add.private`); that changes neither the
adder count nor the AIG (k terms are k - 1 adders either way), and a
shared prefix stays a node, so the gate's estimate of shared prefixes
holds; the phase runs once, so no later lin-eqs phase loses the chain. One `e` step per equation, class `lin`, which
accepts an equation whose l - r has the input's form up to sign: no new
checker code in either checker.

### The gate

A single equation rarely pays: the first equation of a family pays for
the chain the others reuse. The phase therefore decides for all
equations at once: an AIG estimate of the whole query, by reference
counts over the DAG in which every candidate equation is a switch
between its forms (the old one, diff, bal); a node that exists and stays
costs nothing. Moving a switch adds the nodes that become live and
removes the ones that die. Costs per effective bit (e: the bits that are
not constant; a sum of zero-extended k-bit terms has k + ceil(log2
terms), a product by a numeral adds its bit length, a numeral has its
bit length; for a `bvsub` and for the `=` that reads it, the larger
operand width plus one, the high bits being copies of one borrow):

| node | AND gates |
|---|---|
| `=` of two terms | 4 e |
| `=` with a numeral | 1 e |
| `bvadd` of k terms | 7 e per adder, 4 e for the numeral |
| `bvsub` | 10 e |
| `bvmul` by k | 7 (w - tz(k)) per set bit of k after the first |

Measured on sea-arena-solve's blaster (64-bit, one operator in a
non-eliminable context): adder 6.9 w, adder with a numeral 3.4 w, `bvsub`
9.9 w (it negates, then adds), `bvneg` 3 w, `=` of terms about 4 w and
with a numeral about w. `--lin-eqs-cost` sets them; untuned.

`--lin-eqs-gate`: `site` takes the equations one by one from none, each
in the form that lowers the estimate most; `global` (default) also starts
from all equations in their first new form and puts each in its best
form given the others, passes until nothing moves, and keeps the better
of the two; `none` takes every equation. `--lin-eqs-form`: `bal`
(default; untuned), `diff`, or `best` (the gate chooses per equation).
Counters: `rewrite.lin-eqs` (`sites`, `fired`, `gated`, `bal`, the
estimate before and its change).

### Results

The 35 gap queries, `sea-terms --rewrite=dag --rewrite-root-elim` with
`--rewrite-cmp`, `--rewrite-ite-chains` and solve-eqs on (`--solve-eqs-rounds=32`,
`--solve-eqs-tier=3`), the lin-eqs options `--lin-eqs-gate=global
--lin-eqs-order=freq --lin-eqs-cost=4,1,7,10,4 --lin-eqs-max-bases=64`
and the form of each row, our back end's CNF clauses
(sea-arena-solve, `--sat-limit 1`), sums in millions; worse: queries
larger than today by more than 0.5%.

| arm | sum | worse | nki N4-D5-K4 | txn-pf-v1 |
|---|---|---|---|---|
| today (root elimination capped at 32) | 10.66 | | 3.53 | 2.91 |
| root elimination to the fixpoint | 10.16 | 0 | 3.53 | 2.41 |
| + lin-eqs diff | 5.93 | 1 | 1.19 | 0.67 |
| + lin-eqs bal | 5.98 | 0 | 1.43 | 0.61 |
| + lin-eqs best | 5.87 | 2 | 1.20 | 0.66 |
| (z3 full; Bitwuzla) | (5.74; 7.22) | | (1.14; 2.63) | (; 0.66) |

- Before the estimate was calibrated (adder 7 for a `bvsub`, ties
  accepted) diff gave 8.27M over the capped baseline with 9 queries
  worse; the calibrated `bvsub` cost and strict improvements took them
  out except one.
- The query diff loses: firedancer `step-vs-cancel.ss0` (+4.0%: 85
  equations `zext(a) * k1 + c = T * k2` to `T - zext(a) * m = c'`); the
  estimate calls them a gain and is insensitive to the constants within
  25%. Mechanism not examined.
- bal against diff: nki N2-D2-K4 0.069M against 0.094M, nki N4-D5-K4
  1.43M against 1.19M. `best` follows the estimate, which prefers diff on
  both: the estimate does not see what makes bal smaller there.
- Time in the phase: at most 0.18 s per query (nki N4-D5-K4: 15k
  equations).

### Default

On by default in `sea-terms --rewrite=dag`, form `bal`: bal is the form with no query of the sample above today
(diff loses step-vs-cancel by 4%; bal is 0.8% larger in sum). The 311
corpus sweep is the gate of the default.

Open:
- The estimate's misses (step-vs-cancel; bal on nki N2-D2-K4).
- Order comparisons with linear sides (not done).
- With drop-def on, the phase runs before it and does not see the
  definitions drop-def will remove ("The size phase before drop-def").
  It ran after drop-def before, and its steps then followed the `w`
  step: the checkers rejected such a certificate (`w.phase`).

## The size phase before drop-def

Code: `runArena` (`lib/Expr/ArenaCompare.cpp`), `Arena::setDying`,
`solve::pendingDrops` (`lib/Expr/ArenaSolveEqs.cpp`). Test:
`test/Expr/arena-drop-last.test`.

drop-def is the final phase: after a `w` step the log admits only `d`,
`w`, `x` and `q` steps (SolveEqs.md, "drop-def"), so no size rule can run
on what a drop exposes. A definition that drop-def removes still counts
as a use for every phase before it. In a commute miter the kept
definitions `var14 = v3 * v2` and `var20 = v3 * v4` gave the inner
products of the miter `(v3 * v2) * v4 = (v3 * v4) * v2` a fanout of 2;
`bv.ac.private` opens only arguments of fanout 1, and the full
`bv.ac.mul` flatten did not pass the cost gate. The output kept the
miter; running the rewriter again on its output folded it to `false` in
5 steps.

The phase order with drop-def on (`--solve-eqs-drop-defs`, SolveEqsRun::
dropDefsOutput):

1. the size phase, root elimination's rounds (if on), solve-eqs' phases,
   each followed by a size phase, as before;
2. `pendingDrops`: the root conjuncts drop-def will remove, to its
   fixpoint, and the nodes only they use (their MFFC, as `residualCost`
   computes it); `Arena::setDying` marks these nodes dying;
3. lin-eqs ("Linear equations"), which skips dying nodes (no site, no
   cost) and is followed by a whole-cone size phase when it fires;
4. otherwise a last size phase: incremental from the nodes that lost a
   use to a dying node and their users; with the sweep (full effort) a
   whole-cone phase follows when the incremental one fired;
5. `clearDying`, then drop-def's `w` steps as before.

Dying nodes are a search-only view; the structure, the log and the
certificate do not change. `Arena::fanout` leaves out the argument edges
from dying nodes, so every reader of a fanout sees the definitions as
gone: the `*.private` builtins' fanout guards, the shadow build's MFFC
gain, the group phase, the lookahead and the probe cache (whose recorded
fanouts then differ and are recomputed). The edges follow the table: a
patch of a dying node's argument moves the discount from the old target to
the new one (redirect), a kill ends it. The engine tries no rule at a
dying node, the group phase (`mffc.users`, `add.extract`) does not walk
into one or take one as a root (`arena.group` if a proposal does), and
neither the group phase nor the lookahead counts one as a user, so no
step changes a definition into a form drop-def cannot remove. Kill and
collect read every use (`fanoutAll` is that count), so no node a dying
definition still uses is removed.

A definition `x = t` whose term a step of the phase rewrites follows it:
the step's `e` replaces t, the patch moves the definition's edge to the
replacement, and the definition stays droppable (x still occurs only in
it). In that miter, `var16 = (v3 * v2) * v4` became `var16 = v2 * v3 * v4`
before the miter folded. drop-def checks every definition again on the
structure at its time (`dropDefs`: atom of one use, conjunct of one use);
a definition the phase made not droppable stays (the counters show it as
`drop-pending` larger than `dropped`).

The set is closed after every change outside a speculation
(`Arena::settleDying`): a node that is still held but only by dying nodes
(an atom of a definition, a term private to the dropped conjuncts, a term
whose last kept use a step of the phase removed) becomes dying, so its
own argument edges leave the fanouts too, to any depth; a dying node that
a node not dying uses again (a step's hash-consing hit) stops being dying,
and its arguments count its edges again. The dropped conjuncts are pinned:
the root `and`, which is not dying, uses them, and they stay dying while
they live. So the search sees the cone of the roots through nodes that
are not dying (less the cone of a pinned conjunct that a node not
dying uses again), and fanout 0 says a node is gone.

The gain is that view's: the trial dereference frees a node once its last
counted use goes (a freed dying node, a pinned conjunct, takes no use from
its arguments), and a step that uses a gone node again
(`Rewriter::shadowOver`) pays its cost; if the node is dying and not
pinned, its argument edges count again before the trial dereference, and the
arguments that were gone are paid too, to any depth. Freeing a set and
building it again cost the same. The check mode (`--arena-check-gain`)
recounts the potential over the cones of the roots without entering
dying nodes (`potentialOf`) and compares it with every costed step's
gain and change of the potential, as in the other phases.

Without the charge the phase cycled: with `s = (a + b) + c` kept and
`x = (a + b) + d` dying, add.normalize flattened s (a + b private, its
cost freed) and add.extract rebuilt `a + b` from the flattened sum at no
cost (the definition still held the node), until the fire limit; on
queries with thousands of definitions the run did not end. A first charge
covered only nodes that dying nodes use directly: the arguments of a
freed sum that only the sum used kept a counted use from it once dying
nodes held the sum. And `add.extract` proposed pairs of dying sums: their
trial dereference took uses that were never counted from live arguments,
a gain without a change, and a random input with a few nested shared
sums cycled until the fire limit (test/Expr/arena-drop-cycle.test).

Counters (`rewrite.solve-eqs`): `drop-pending=` the definitions the phase
took as gone, `drop-size-fired=` its steps.

Results: the commute miters rewrite to `false` (with the
numeral folds below; without them the residue was `var29 = 1` and
`bvor(var29, bvnot #b1) = 0`); the certificates pass both checkers
with no Lean fallback.

Open:
- The `true` conjuncts drop-def leaves in the root `and` stay (one
  query: 4,884). Removing them is an `ac(and)` step, which the format
  does not admit after a `w` step, and the `w` step's b must be a with
  each definition replaced by `true` exactly; a node replaced by `true`
  elsewhere does not help. Options: a `w` form whose b also drops the
  `true` arguments of the `and`s on the paths to the definitions (both
  checkers and docs/Format.md change), or leave them (a solver drops them
  at once).
- The incremental phase plus a whole-cone phase after a firing is an
  untuned choice; ancestors of a node that lost a use above its users are
  reached only by the whole-cone phase.
- The rewrite time of the extra phase: within 1.15x of the run before it
  on ten queries of 28k nodes with about 9k definitions (fast effort);
  not measured on a full corpus.
- A node that stops being dying is not queued: no rule runs at it until
  something wakes it or a whole-cone phase visits it (a wake gap, as
  below).
- A pinned conjunct that a step uses again (an index hit) stays dying: its
  argument edges stay discounted. Search only; the certificate does not
  depend on it.
- bv.eq.bool is not retried in an incremental size phase when a user is
  patched to (= p true); the whole-cone phase catches it (a wake gap).

## Numeral folds and double negation

Code: `makeBvSliceDag` (`lib/Expr/ArenaBvRules.cpp`). Tests:
`test/Expr/arena-num-folds.test`, `test/Expr/arena-not-not.test`.

No rule was rooted at `bvnot`, `bvneg` or the shifts, so a substitution
that made their argument a numeral left `bvnot #b1` and `bvshl #x01
#x09` in the output (the miter's residue). The DAG-aware set has these
programs (the port set is unchanged, as with `bv.cmp.num`):

| label | root | programs | class | gate | measure |
|---|---|---|---|---|---|
| `bv.not.num` | bvnot | 1: `-k - 1` mod 2^w | eval | never-raises | size |
| `bv.neg.num` | bvneg | 1: `-k` mod 2^w | eval | never-raises | size |
| `bv.shift.num` | bvshl, bvlshr, bvashr | 6: per operator an amount below w and one at least w (0, or the sign: a shift by w - 1) | eval | never-raises | size |
| `bv.neg.neg` | bvneg | 1: `bvneg(bvneg x) = x` | lin | never-raises | size |
| `bv.not.not` | bvnot | 1: `bvnot(bvnot x) = x` | lin | never-raises | size |

The eval class of both checkers evaluates every bit-vector operator
(`eval_op` in `utils/arena-check.py`; `Sem.bvOp` through `evalU` in the
Lean checker). lin reads `bvneg` in both, so `bvneg(bvneg x)` has one
linear form with x. lin also reads `bvnot x` as `-x - 1` (two's
complement) in both, so `bvnot(bvnot x)` is `-(-x - 1) - 1 = x`.

Checker versions: `bv.not.not` needs the lin class that reads `bvnot`:
`utils/arena-check.py` from this change, and sea-arena-lean with
`LForm.not` (its CHANGELOG: "Class `lin` reads `bvnot`"). An older Lean
checker decides the step only through its SAT fallback (one call per
step; `lean.fallback: sat-calls` counts it), and with `--no-fallback`
rejects it (`e.class`). An older `arena-check.py` rejects it. The lit
tests run the Lean checker only with the feature `arena-lean`
(`SEA_ARENA_LEAN`, unset in CI), so CI checks the step with the Python
checker of the same commit.

Obligations: all 87 programs of the DAG-aware set (84 rewrite programs,
3 lemmas) are `smt-bounded`. The shift programs read the amount from a
numeral; `arena-obligations.py` enumerates every amount up to the bound
that the guard before the shift states (`amount < w`), and reports a
symbolic amount without such a guard as unsupported
(`arena-obligations.test`).

## Profile of the arena pipeline

A perf profile (`--call-graph fp`, Release with `-g -fno-omit-frame-pointer`) of
`sea-terms --rewrite=dag` over typical sea-vc queries, SMT-LIB queries and a 58
MB SMT-LIB file found four algorithmic costs, fixed without changing any output
(the out terms, the log and the stat lines are byte-identical on every query
below):

- `bool.and` / `bool.or` looked for x and not x by a scan of the terms per not
  term, quadratic in the arity, and every dry build of a root `and` ran it (the
  58 MB file: 297k conjuncts, 41% of the time). Now one hash set of the terms.
- `Rewriter::exists` hashed every node a commit made over all its arguments, the
  rebuilt root included (29% on the 58 MB file). Wide nodes now pass a cheap key
  filter first ("Revisiting rejected candidates", "Wide nodes").
- solve-eqs: the congruence closure's signature table was a
  `std::map<std::vector<uint64_t>, uint32_t>` per pass (15% of a fast rewrite of
  a sea-vc query), now a hash map over a bump-allocated pool; `admissible`
  sorted the reaching root slots with `llvm::sort`, which hands unsigned to
  qsort (19% of a query with a long guard chain), and needs only whether one
  exists.
- `bv.eq.linear-deep` walked the nested sums of each side per try (18.6% of a
  full rewrite of a large sea-vc query); sum leaf sets are memoized per epoch
  ("Dry-run estimators" above, `Machine::sumLeaves`).

CPU seconds (user, Release `-O2 -g`, the best of three runs, one run for the
full pipeline of the large sea-vc query and the 58 MB file, on a loaded machine:
differences under 10% on the small queries are noise):

| query | before | + and / or | + wide filter | + solve-eqs | + sum leaves |
|---|---|---|---|---|---|
| large sea-vc query A, full | 118.8 | 113.0 | 117.7 | 116.1 | 94.4 |
| large sea-vc query A, fast | 15.3 | 15.0 | 15.5 | 12.8 | 11.9 |
| sea-vc query B, fast | 8.7 | 9.0 | 8.6 | 7.4 | 7.6 |
| sea-vc query C, fast | 7.2 | 7.2 | 7.9 | 6.5 | 6.6 |
| SMT-LIB query with a long guard chain, fast | 5.6 | 4.9 | 5.3 | 3.5 | 3.1 |
| SMT-LIB query D, fast | 1.5 | 1.6 | 1.5 | 1.0 | 1.0 |
| SMT-LIB query E, fast | 2.8 | 2.8 | 2.4 | 2.5 | 2.5 |
| 58 MB SMT-LIB file, fast | 1298 | 472 | 390 | 332 | 348 |

Other sea-vc and SMT-LIB queries (0.1-1.9 s) do not change beyond noise. The
runs on the 58 MB file of the last three columns ran side by side (the last
under perf); the sum leaves are 0.1% of its profile, and a run of the last build
alone took 391 s. solve-eqs now takes most of the 58 MB file's run (65% of the
profile, `planDelta` 54%; 212-263 s against 478 s before).

Open, from the same profile: the root is redefined in the log at every change of
a conjunct (57% of a full log of the large sea-vc query); the group phase walks
the whole cone in incremental phases (`proposeUsers`, 30-41% of a full rewrite
of it); `Arena::hashcons` of the whole arena per round (4-6%). The congruence
closure is rebuilt per solve-eqs phase, as "Classes" in SolveEqs.md decides, and
only its census (`cc-*`) reads it.
