# sea-vc: Slow runs and blowups

The details behind the `sea-vc --help` category `slow` and the workflow topics of `sea-vc --agent`, which point here. Sections: the reference text of the area, its commands with their notes, its output lines and jsonl records, and every option of the category with its full description (`--help` shows one line each). [sea-vc reference](index.md) lists the pages.

## Reference

<a id="slow-or-timeout"></a>SLOW OR TIMEOUT: read docs/agents/slow-vc.md. First commands:

```text
  sea-vc p.mlir <flags> --smt2 > q.smt2; z3 -v:10 -st q.smt2   # size or
                                 #   search: num-exprs per step, conflicts
                                 #   (the query is the solving run's,
                                 #   folded by --vc-fold-top-eqs unless
                                 #   =false: equisatisfiable with the VC;
                                 #   the query-diff tools turn it off)
  sea-vc p.mlir <flags> --z3-param=verbose=10   # the same inside a run
  sea-vc p.mlir <flags> --dag-stats --vcgen-only  # size with sharing
  sea-vc p.mlir <flags> --ack-dump-pairs=f --eq-audit   # big terms by value
  utils/reduce-test.py (--agent): reduce on a counter, not on time
```

<a id="memory-trace"></a>MEMORY TRACE (--mem-trace = --log=vc.mem; docs/agents/blowups.md; on stderr, or the log file, each line flushed): while Expr nodes are made, every --mem-trace-interval=\<s\> seconds (default 10, untuned; a beat also waits 20 times its census's time; 0: every check), and at the end of each phase: `log: vc.mem beat|phase-end phase=<p> [run=<n>] time=<s> <memory> nodes-live=<n> nodes-made=<n> [rw-cache=<n> rule-calls=<n>] [op=<op> op-at=<where> op-nodes=<n>] top-ops=<n>:<operator>,... [top-rules=<n>:<rule>,...] [top-sites=<n>:<op>@<where>,...]`: live hash-consed nodes, nodes made so far, the rewriter's cache entries and rule calls; in encode the op in progress and the nodes it made so far; the operators with the most live nodes; the rules fired since the last beat; the sea ops (encode) that made the most nodes. Lists: --mem-top=\<n\> items (default 8), count first, `-` when empty. The checks run every 4096 nodes made, so a phase that makes none (solve) has its phase-end line only. Budgets: --max-nodes=\<n\> (live nodes), --max-rss=\<MiB\>, checked at the same points and at phase boundaries: exceeded, the run stops with result: unknown, budget: hit and the census ([OUTPUT FORMATS](output.md#output-formats)), status 8. The budgets bound encoding and solving: once the solver has answered (sat, unsat) they are off, so a verdict is never replaced (the replay is bounded by --mem-limit only). Off (no flag): one compare per node made.

<a id="progress"></a>PROGRESS (--progress = --log=vc.phase, --progress=false = vc.phase:0; on stderr, or the log file; each line flushed as it is written): `log: vc.phase start phase=<name>` at the start of each phase and `log: vc.phase end phase=<name> time=<s> <memory> <sizes>` at its end; phases: lower, encode, simplify (with the rewriter's normalization), solver-term, ackermann, solve, replay (sat only). A killed run's last start line names the phase it was in. A run that restarts (the --seam-out-of-object=fallback, the --ack-stride retry of --reach) repeats them from encode. \<memory\>: rss-mb vm-mb (now; Linux only, else omitted) peak-rss-mb (so far), in MB; vm-mb is what --mem-limit bounds. Inside encode, every --progress-interval=\<s\> seconds (default 10, untuned; 0: after every block; checked before each op and after each block, so never inside one op): `log: vc.phase progress phase=encode run=<n> time=<s> blocks=<d> blocks-total=<n> ops=<d> ops-total=<n> nodes-made=<n> <memory> [slowest-op=<op> slowest-op-time=<s> slowest-op-at=<where>] [biggest-op=<op> biggest-op-nodes=<n> biggest-op-at=<where>]`: blocks encoded of those reachable; ops whose encoding started (no terminators); the op that took longest and the one that made the most Expr nodes so far (SeaM's load / store rewriting is part of its op; block joins are in no op). One op can dominate the phase: these fields name it once it ends. Under --mem-limit the counters are kept without the log, for the mem-limit-\* lines of a hit ([OUTPUT FORMATS](output.md#output-formats)).

## Commands

```text
  sea-vc p.mlir --lower --ite-stats --vcgen-only  # which memories,
                                 #   addresses and integers feeding
                                 #   arithmetic are ite trees over block
                                 #   guards, and the loads at non-ground
                                 #   addresses, per source line; no solver
  sea-vc p.mlir --mem-trace --max-nodes=50000000  # a VC blowup: a
                                 #   heartbeat of what grows (vc.mem beats on
                                 #   stderr) and a diagnosed stop (budget:
                                 #   hit, the census, status 8) instead of
                                 #   an out-of-memory kill;
                                 #   docs/agents/blowups.md
  sea-vc p.mlir --progress       # = --log=vc.phase: the start and end
                                 #   (time, memory, sizes) of each phase on
                                 #   stderr; progress inside encode
  sea-vc p.mlir --lower --seam --vcgen-only --arith-stats  # the products,
                                 #   divisions and remainders of the query
                                 #   the solver gets, by operand kind
                                 #   (numeral: linear; ite-num / ite-sym: an
                                 #   operand is path-merged, ite / concat of
                                 #   ites, leaves numerals or not; nonconst:
                                 #   two non-constant terms) and per source
                                 #   location: a
                                 #   product by a path-merged value (ite-*)
                                 #   is cheap per path and can be a solver
                                 #   cliff as one term (try --split on its
                                 #   condition); see Output lines below
```

## Output lines

```text
  vc.dag-size: <n>                (--dag-stats: distinct nodes of the query
                                  the solver gets; with --smt2 on stderr)
  vc.dag-op: <op> <n>             (--dag-stats: distinct nodes per operator)
  rwbench.<key>: ...              (--x-rewrite-bench=N, hidden: the
                                  --simplify rules timed on the query before
                                  --vc-canonical-sums; docs/design/Arena.md)
  arena.<key>: ...                (--x-arena-compare, hidden: the arena BV
                                  slice against the current rewriter at the
                                  same point; verdict identical|ac-order|
                                  order-cascade|differ; --x-arena-policy=
                                  port|dag|reject; --x-arena-no-revisit,
                                  --x-arena-no-fanout-revisit,
                                  --x-arena-no-lookahead,
                                  --x-arena-ties=id|term|walk: the dag
                                  scheduler switches; arena.rows: total=
                                  live= killed= edges=, the arena's table
                                  at the end; sea-rewrite-bench --agent
                                  lists the keys)
  arith.total: ops=<n> attributed=<n> unattributed=<n> locations=<n>
               shared=<n>          (--arith-stats; with --smt2 on stderr:
                                  the distinct bvmul / bvudiv / bvsdiv /
                                  bvurem / bvsrem / bvsmod / mul-overflow
                                  predicate nodes of the query the solver
                                  gets; unattributed: made or rewritten by a
                                  stage after the encoding (SeaM rules,
                                  the boundary's expansions, e.g. address
                                  arithmetic of ptr.index); shared: nodes
                                  of several locations, counted at each)
  arith.op: op=<op> width=<w> operands=numeral|ite-num|ite-sym|nonconst
            count=<n> unattributed=<n>[ conds=<n> conds-max=<n>]
                                  (per operator, operand width and kind,
                                  numeral operands dropped first (n-ary
                                  products): numeral = at most one operand
                                  left; else ite-num = an operand is
                                  path-merged (its value tree, through ite
                                  branches, concat, extract, extensions,
                                  bvneg, bvnot, holds an ite) with numeral
                                  leaves only; else ite-sym = one is
                                  path-merged; else nonconst. ite kinds:
                                  conds = the distinct ite conditions of the
                                  group, conds-max = the most of one node)
  arith.loc: op=<op> width=<w> operands=<kind> count=<n>[ conds-max=<n>]
             loc=<file:line:col>[ inlined-at=..][ name=..]
                                  (per source location of the sea op that
                                  made the node: mul / div / rem / umulo /
                                  smulo / ptr.index; loc is the last field)
  ite.values: kind=mem|addr|int values= over-guards= sites= listed= dropped=
    leaves-max= capped=           (--ite-stats, after the run's first
                                  encoding, before any solver; on stderr
                                  under --smt2 in text; with or without --vcgen-only
                                  and --seam; not with a split: values of
                                  the kind whose term (as encoded) is an ite
                                  tree (addr: or ptr-from-bits of one).
                                  mem: memory values; addr: addresses; int:
                                  integers in the backward slice of an
                                  operand of mul / udiv / sdiv / urem / srem
                                  / umulo / smulo / sdivo, through integer
                                  and i1 ops and block arguments, not
                                  through memory. over-guards: values with
                                  a block guard among the atoms of their
                                  conditions; sites: distinct locations;
                                  capped: values whose leaf, condition or
                                  guard set reached the cap, 256)
  ite.site: kind= values= leaves= conds= guard-atoms= capped= name= loc=
                                  (per location of a kind, most leaves
                                  first, at most --ite-stats-max (40; 0:
                                  all); leaves / conds / guard-atoms: the
                                  most over its values of distinct leaves,
                                  distinct ite conditions, block guards
                                  among the conditions' atoms; name: its
                                  first value, a --split-leaves selector;
                                  a block argument without a position has
                                  its block's first op's)
  ite.loads: loads= dynamic= ite= ite-index= from-bits= symbolic= sites=
    listed= dropped=              (--ite-stats: loads the encoding met;
                                  dynamic: address term with a free
                                  constant (numerals and object bases are
                                  ground), by kind: ite (an ite tree, or
                                  ptr-from-bits of one), from-bits (a
                                  pointer read back from memory), ite-index
                                  (an ite below the top: an index chosen by
                                  a path or a select), symbolic (other))
  ite.load-site: kind= loads= loc=  (per kind and location, most first, at
                                  most --ite-stats-max)
  budget: hit resource=nodes|rss limit=<n> nodes-live=<n> nodes-made=<n>
      [rss-mb= vm-mb=] peak-rss-mb= phase=<p> [run=<n>] time=<s>
      [rw-cache=<n> rule-calls=<n>]   (after result: unknown: --max-nodes
                                  (live hash-consed Expr nodes) or
                                  --max-rss (MiB) exceeded; the census of
                                  that moment follows; rw-cache: entries of
                                  the rewriter's cache)
  budget.op-in-progress: <op> nodes=<n> at=<where>   (a hit in encode: the
                                  op being encoded, the nodes it made so far)
  budget.op: <operator> live=<n>  (the operators with the most live nodes,
                                  --mem-top of them, largest first)
  budget.rule: <rule> fired=<n> recent=<n>   (the rewrite rules by firings,
                                  recent: since the last vc.mem beat)
  budget.site: <op> nodes=<n> at=<where>   (the sea ops whose encoding,
                                  SeaM rewriting included, made the most
                                  nodes; the op in progress counted so far)
                                  Then, with --seam-stats, the seam.*
                                  counters; with --brunch-stats
                                  BRUNCH_STAT result unknown, budget
                                  nodes|rss, status 8. Error
                                  vc.node-budget / vc.rss-budget
```

## jsonl records

The records of this area (`--format=jsonl`): `arith-total`, `arith-op`, `arith-loc`, `ite-values`, `ite-site`, `ite-loads`, `ite-load-site`. Their fields: [Output formats and exit codes](../../reference/output-formats.md#jsonl).

## Options

The full descriptions; `sea-vc --help` shows one line each.

- `--progress`: Log the start and end of each phase on stderr, or the log file: an alias of --log=vc.phase (=false: vc.phase:0) (lower, encode, simplify, solver-term, ackermann, solve, replay, replay-original); the end with time, memory and sizes; progress lines inside encode (--progress-interval)
- `--progress-interval=<seconds>`: vc.phase progress lines inside encode: one when this many seconds passed since the last (checked before each op and after each block); 0: one after every block (default 10, untuned); under --mem-limit also how often the mem-limit-progress note is refreshed

    Details: the `vc.phase progress` lines inside `encode`: one every `s` seconds (default 10, not tuned); `0`: one after every block ([Logging](../../reference/logging.md))

- `--mem-trace`: A memory heartbeat on stderr, or the log file: an alias of --log=vc.mem (=false: vc.mem:0); `log: vc.mem beat` lines every --mem-trace-interval seconds while Expr nodes are made and `log: vc.mem phase-end` lines: rss, live nodes, the operators with the most live nodes, the rules fired since the last beat, the sea ops that made the most nodes (docs/agents/blowups.md)

    Details (`--mem-trace`, `--mem-trace-interval=<s>`, `--mem-top=<n>`): a memory heartbeat on stderr, or the log file (= `--log=vc.mem`): every `s` seconds (default 10) while terms are made, and at the end of each phase, the memory, live terms and the top operators, rules and operations (`n` each, default 8) ([Logging](../../reference/logging.md))

- `--mem-trace-interval=<seconds>`: Seconds between vc.mem beats (default 10, untuned; a beat also waits 20 times its own census's time; 0: at every check, every 4096 nodes made, however slow)
- `--mem-top=<n>`: The length of each top list of vc.mem beats and of a budget stop's census (default 8)
- `--mem-watch-step=<n>`: Testing only: the --mem-trace / budget checks run every \<n\> Expr nodes made (default 4096; --max-nodes=\<m\> lowers it to m/8)
- `--budget-test-hit=<phase>`: Testing only: the budgets report a hit (resource=test, error vc.test-budget, status 8) at the end of the named phase, if they are still armed (not after the solver answered or reach decided)
- `--max-nodes=<n>`: Budget of live Expr nodes (hash-consed, 0: none), for encoding and solving (not after the solver answered): when exceeded, stop with `result: unknown`, `budget: hit resource=nodes` and the census (budget.\* lines), error vc.node-budget, status 8; checked every n/8 (at most 4096) nodes made and at phase boundaries (deterministic)

    Details (`--max-nodes=<n>`, `--max-rss=<MiB>`): budgets of live terms and of resident memory, checked as terms are made and at phase boundaries (`--max-nodes` deterministically): exceeded, `result: unknown`, `budget: hit` and the census of that moment (`budget.*` lines, [Output formats](../../reference/output-formats.md)), error `vc.node-budget` / `vc.rss-budget`, exit status 8 ([Diagnosing a VC blowup](../blowups.md))

- `--max-rss=<MiB>`: Budget of resident memory in MiB (0: none): as --max-nodes, `budget: hit resource=rss`, error vc.rss-budget (an error vc.rss-budget-unsupported at startup where the process's memory cannot be read); checked every 4096 Expr nodes made and at phase boundaries (not inside the solver's check: --mem-limit bounds that)
- `--dag-stats`: Print the size of the query as a DAG (vc.dag-size) and the distinct DAG nodes per operator (vc.dag-op: \<op\> \<n\>)
- `--arith-stats`: Print the multiplications, divisions and remainders of the query the solver gets, by operator, width and operand kind (numeral, ite of numerals, ite with symbolic leaves, two non-constant terms), with the distinct ite conditions, in total (arith.total, arith.op) and per source location of the sea op that made them (arith.loc; nodes made or rewritten by a later stage: unattributed). Works with --vcgen-only

    Details: print the multiplications, divisions and remainders of the query the solver gets, by operator, width and operand kind (numeral, ite of numerals, ite with a symbolic leaf, two non-constant terms), and per source location of the sea op that made them (`arith.*` lines; works with `--vcgen-only`)

- `--ite-stats`: Report the values whose VC terms are ite trees (memories, addresses, integers feeding mul/div/rem) per source location, with leaves and conditions, and the loads at non-ground addresses by kind and location (ite.\* lines; also with --vcgen-only; not with a split)
- `--ite-stats-max=<uint>`: --ite-stats: the most ite.site lines per kind and ite.load-site lines (default 40; 0: all); the summary lines count the rest
- `--x-mem-limit-plant-replay`: Test only: under --mem-limit, the replay of a sat hits the memory limit as it starts (as an allocation that fails there)
- `--x-rewrite-bench=<uint>`: Measurement only: at the last encoding step (before --vc-canonical-sums), rewrite the query N times with a fresh rewriter of the --simplify rules (BvRules.hh, no memory rule, no premise) and print the times and counters (rwbench.\* lines; include/sea/Expr/RewriteBench.hh, docs/design/Arena.md). The query is not changed. Its time and nodes count in vc-time and the --max-nodes budget. 0: off
- `--x-arena-compare`: Measurement only: at the place of --x-rewrite-bench, run the arena BV slice (include/sea/Expr/Arena/Machine.hh) and the current rewriter of the --simplify rules once each on the query and compare the outputs modulo term order (arena.\* lines; docs/design/Arena.md, "The BV slice"). The query is not changed
- `--x-arena-policy=<string>`: With --x-arena-compare (an error without it): the arena's policy, port (default), dag (DAG-aware: arena.vs-port and arena.cone-port lines added; docs/design/Arena.md, "DAG-aware scheduler") or reject
- `--x-arena-no-revisit`: With --x-arena-compare: do not wake the nodes of rejected candidates when a node they would make appears (docs/design/Arena.md, "Revisiting rejected candidates")
- `--x-arena-no-fanout-revisit`: With --x-arena-compare: do not wake the nodes of rejected candidates when a fanout their costing read changes (docs/design/Arena.md, "Revisiting rejected candidates")
- `--x-arena-no-lookahead`: With --x-arena-compare: cost every step alone, without the follow-ups its rule enables (docs/design/Arena.md, "Lookahead")
- `--x-arena-ties=<string>`: With --x-arena-compare --x-arena-policy=dag: the queue's order among nodes of one rank, id, term or walk (docs/design/Arena.md, "Term-order ties in the queue")
- `--x-arena-log=<string>`: With --x-arena-compare: write \<prefix\>.log, .in.terms, .out.terms and .rules.json for utils/arena-certify.py
- `--x-arena-dumps=<string>`: With --x-arena-log: the query files, a comma-separated list of terms (docs/design/ArenaFormat.md; what utils/arena-check.py reads) and smt2 (for solvers; not read by the checker); default terms
- `--x-arena-log-input-ref`: With --x-arena-log and terms dumps: the log names \<prefix\>.in.terms and its hash instead of defining the input
