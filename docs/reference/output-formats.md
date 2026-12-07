# Output formats and exit codes

## Text

`sea-vc` and `sea-run` print `key: value [k=v ...]` lines on stdout, one
fact per line, in a stable order. Diagnostics go to stderr as
`Warning: <message> [kind]` and `Error: <message> [kind]`, where `kind` is
a short stable tag. The diagnostics of a job that sea-vc runs and relays
(the cut query of `--unroll-check-cuts`) carry the job's prefix,
`[unroll-cuts.<kind>]`, so that they are not taken for the run's own. With
`--smt2`, the query goes to stdout and the statistics to stderr.

The main lines of `sea-vc`:

| line | meaning |
|---|---|
| `tool.version: sea-mlir <x.y.z> (<git describe>)` | the first line of every run |
| `vc.config: <path>` | a profile that was loaded, in order |
| `program: @<name>` | the program checked |
| `vc.ptr-mode: opaque|address` | the pointer model |
| `object: name=obj.<id> order= kind= base= size= align=` | a placed object (with `--seam`); `obj.<id>` is its constant in the query |
| `vc-time: <s>` | query generation, including the SeaM rewriting |
| `vc.ackermann-constraints: <n>` | consistency constraints added for read-only arrays |
| `vc.ro-arrays: uf=<n> kept-array=<n> reads=<n>\|off-ackermann` | `--ro-arrays=uf`: read-only arrays given to the solver as uninterpreted functions, arrays kept (used other than by select), distinct reads; `off-ackermann`: the eager lowering ran ([Ackermann.md](../design/Ackermann.md#read-only-arrays-as-functions-ro-arraysuf)) |
| `vc.ack-relax-stop: unsat\|consistent\|unknown\|rounds\|timeout` | `--ack-relax`: how the lazy rounds ended (`consistent`: a sat model that breaks no omitted constraint; `rounds`: the bound was reached and the whole query was solved, warning `vc.ack-relax-fallback`; `timeout`: `--timeout` bounds the whole loop and is gone, `result: unknown`, `solve-timeout: true`); then `vc.ack-relax-rounds`, `vc.ack-relax-kept` (constraints given to the last relaxed solve), one `vc.ack-relax-round: <i>\|fallback kept= result= broken= [unevaluated=] [conflicts= rlimit=] [engine=] time=` per solve, and `vc.ack-relax-conflicts` (z3, summed). `--ack-relax-mode=incremental` adds `vc.ack-relax-mode: incremental`, `vc.ack-relax-time` (the rounds, the fallback and the assertions) and, on z3, `engine=tactic\|smt\|sat\|incremental` per round (the z3 solver of the check, inferred from its statistics keys; conflicts and rlimit are the check's share of z3's running counts). `vc.ack-relax: all\|off-no-ackermann` and `vc.ack-relax-candidates` come with the other `vc.*` counters ([Ackermann.md](../design/Ackermann.md#lazy-constraints-ack-relax)) |
| `assume.a-sep: seam=<n>`, `assume.a-null: seam=<n>`, `assume.a-nowrap: seam=<n>` | `--seam`: the rewrites that rest on each pointer premise (A-SEP: no cell accessed through two objects; A-NULL: no access through an object of size 0; A-NOWRAP: no access address wraps); 0: the answer does not use it |
| `seam.premises: assumed accesses=<n> conditions=<m>` | the premises were on for $n$ accesses; $m$ of them have a non-constant in-bounds condition (what a bounds check would check) |
| `seam.premises: off (fallback: an access leaves its object)` | `--seam-out-of-object=fallback`: the premises were dropped after a static out-of-object access |
| `seam.out-of-object: accesses=<n> object=<a> shared=<s> unknown=<u> null=<z> gap=<g>` | $n$ accesses leave their object on every address alternative, by where they land, pairwise (`shared`: a gap cell out-of-object accesses, or address alternatives outside their object, through two provenances reach); the premises stay, so an `unsat` holds only if the `object`, `shared`, `unknown` and `null` ones do not execute (A-SEP or A-NULL may break if they do, through the alternatives that meet; the warning also names A-NULL for any one through null and A-NOWRAP for any one whose address wraps, each if it executes through that alternative); `gap`: no other provenance found in their cells (best effort, not a proof that A-SEP holds); `seam.out-of-object-at:` names the first 8 (`with=`: the other access of a shared pair) |
| `assume.memset-bound: count=<n> bound=<K>` | $n$ symbolic-length memsets were bounded by $K$; counted where `sea-expand-memset` made the bounds, so it may include bounds the answer no longer needs (a later fold proved one redundant, or the lowering erased its memset) |
| `assume.symbolic-size-bound: allocs=<n> room=<r>` | `--lower` of an abstract program: $n$ allocations of non-constant size got $r$ units of room each (`--max-symbolic-size`, default 4096) and `assume(size <= r)` (`--symbolic-size=assume`, the default; warning `place.symbolic-size-assume`); $n$ is counted at placement, so it may include bounds the answer no longer needs (a later fold proved one redundant, or the lowering erased its allocation). An `unsat` holds only for sizes up to $r$. Not with `--symbolic-size=assert`, which asserts the bound instead |
| `place.slots: none\|aligned\|fallback\|file` | `--lower` of an abstract program: the placement's rule (`--place-slots`; `fallback`: the aligned slots did not fit, warning `place.slots-fallback`; `file`: `--place-in`) |
| `place.objects: <n>`, `place.slot-bits-max: <s>`, `place.span-up: <bytes>`, `place.span-stack: <bytes>`, `place.over-aligned: <n>` | the placed objects except null; the largest slot exponent, s = bitwidth(max(room, 1)); the bytes from the lowest base to the highest end (base + max(room, 1)) of the objects other than stack ones (the upward window) and of the stack objects (the stack window; 0: none); the objects whose base is a multiple of a power of two larger than their align, read from the bases. `place.over-aligned` is not 0 under `--place-slots=none` either (0x08048000 is a multiple of 2^15): compare two runs, not the number alone (where to look when a verdict differs between placements, [Placement files](#placement-files)). These numeric lines are BRUNCH_STAT `place.<key>`; `place.slots` is not |
| `solve-time: <s>` | the solver's check |
| `solver.z3-tactic: <t>`, `solver.z3-logic: <logic>`, `solver.z3-param: <key=value>` | z3 only: `--z3-tactic` when not the default, `--z3-logic` when given, one `solver.z3-param` per `--z3-param` value, in order |
| `smt.z3-max-memory-mb: <n> aig-max-memory=<m>` | z3 and `--solver=arena` (its z3 solve): z3's peak allocation in this process in MB (its statistic `max memory`, read after the check of the verdict), and the limit of the steps after bit-blasting in z3's QF_BV tactic (`tactic.qfbv.aig.max_memory`, `--z3-aig-max-memory`). The peak counts every earlier query of the process. A check whose z3 tactic ran its SAT engine, with the peak at or above the limit, is warning `smt.aig-limit-exceeded` |
| `arena.config: effort=<e> drop-defs=0\|1 tactic=<t>` | `--solver=arena`, after the solve or the reach targets: the rewrite's effort, drop-def, and the tactic of the last solve as given (`postblast`, `aig`, `bitblast`, `default`, an expression; `none` when no solve ran) |
| `arena.checks: <n>`, `arena.rewrite-time: <s>`, `arena.solve-time: <s>`, `arena.nodes-before: <n>`, `arena.nodes-after: <n>` | `--solver=arena`: sums over the run's arena checks. rewrite-time: import, rewrite and export; solve-time: z3's check; nodes: the cones at import and after the rewrite. BRUNCH_STAT `arena.<key>` of each |
| `arena.rewrite: rewrites=<n> solve-eqs-fired=<n> dropped=<n> rewrite-timeouts=<n> bv-check-time=<s>` | `--solver=arena`: the rewrites done, solve-eqs firings, definitions dropped (`--arena-drop-defs`), rewrites that took the whole `--timeout`, and the time of the check of the bit-vector layer before the import |
| `solver-answer: sat\|unsat\|unknown` | the solver's answer, right after its check; not the verdict (a `sat` is settled by the replay) |
| `result: sat|unsat|unknown|none` | the verdict, one line per run that reached a solver: `sat` or `unsat` only with exit status 0 and a confirmed answer (a `sat` after its replay confirms it); every other ending prints `unknown`, and the error lines and the status say why. `none`: no verdict (`--vcgen-only`, `--split-candidates`, `--check-inb --vcgen-only`); `--reach` prints none |
| `solve-timeout: true`, `mem-limit: hit` | why the result is `unknown` |
| `mem-limit-phase: <phase> [run=<n>]` | after `mem-limit: hit`: the phase that was running (the last `vc.phase` start; `none`: before the first phase, while reading the input; `solve` for the solver's own limit) |
| `mem-limit-progress: time= blocks= blocks-total= ops= ops-total= nodes-made= [rss-mb= vm-mb=] peak-rss-mb= [slowest-op= slowest-op-time= slowest-op-at=] [biggest-op= biggest-op-nodes= biggest-op-at=]` | after a hit in `encode`: the counters of its last progress tick (the fields of the `vc.phase progress` event, [Logging](logging.md); every `--progress-interval` seconds, so up to that old); absent before the first tick |
| `mem-limit-op: <op> ops=<n> at=<where>` | after a hit in `encode`: the operation being encoded (the `n`-th in encoding order) and its first source position, else location name, else `-` (characters other than printable ASCII, `"`, `\` and space shown as `?`) |
| `budget: hit resource=nodes\|rss limit=<n> nodes-live=<n> nodes-made=<n> rss-mb= vm-mb= peak-rss-mb= phase=<p> [run=<n>] time=<s> [rw-cache=<n> rule-calls=<n>]` | after `result: unknown`: `--max-nodes` (live terms) or `--max-rss` (MiB) was exceeded in encoding or solving, never after the solver's `sat` / `unsat` (exit status 8, error `vc.node-budget` / `vc.rss-budget`); the census of that moment follows ([Logging](logging.md), `vc.mem`) |
| `budget.op-in-progress: <op> nodes=<n> at=<where>` | a hit in `encode`: the operation being encoded and the terms it made so far |
| `budget.op: <operator> live=<n>` | the operators with the most live terms (`--mem-top`, largest first) |
| `budget.rule: <rule> fired=<n> recent=<n>` | the rewrite rules by firings (`recent`: since the last `vc.mem` beat) |
| `budget.site: <op> nodes=<n> at=<where>` | the operations of `encode` that made the most terms (SeaM's rewriting of their loads and stores included); with `--seam-stats` the `seam.*` counters follow, with `--brunch-stats` `BRUNCH_STAT budget nodes\|rss` |
| `hint: split: open-aliases=<n>[ ackermann-constraints=<m>]; rerun with --split-candidates ...` | an `unknown` of a `--seam` run (not a split) whose normalized query has $n > 0$ open alias questions, or none and $m > 0$ constraints of the Ackermann lowering (then shown): where to look next |
| `ite.values: kind=mem\|addr\|int values= over-guards= sites= listed= dropped= leaves-max= capped=` | `--ite-stats` (the run's first encoding, before any solver; stderr under `--smt2` in text): values whose term is an ite tree; `int`: integers in the backward slice of a mul / div / rem operand; `over-guards`: values with a block guard among their conditions' atoms; `capped`: values whose leaf, condition or guard set reached the cap (256) |
| `ite.site: kind= values= leaves= conds= guard-atoms= capped= name= loc=` | `--ite-stats`: per location of a kind (most leaves first; at most `--ite-stats-max`): the most distinct leaves, conditions and guard atoms over its values; `name`: the first value (a `--split-leaves` selector) |
| `ite.loads: loads= dynamic= ite= ite-index= from-bits= symbolic= sites= listed= dropped=` | `--ite-stats`: loads the encoding met; `dynamic`: address term with a free constant (numerals and object bases are ground), by kind |
| `ite.load-site: kind= loads= loc=` | `--ite-stats`: dynamic loads per kind and location (most first; at most `--ite-stats-max`) |
| `split.candidates: open-aliases= leaves-candidates= bool-candidates= bool-listed= bool-dropped= bool-values= reads= same-object-open= memop-open= vc-time=` | `--split-candidates`: the census; `bool-dropped`: Boolean candidates beyond `--split-candidates-max`; `reads`: array reads (index not a numeral) of the query at the solver boundary, the reads Ackermann pairs; `open-aliases`: `IS_OVERLAP` questions only; `same-object-open`: one-object questions reduced to an offset compare and left open; `memop-open`: open in-tests of memset / memmove / memhavoc reads (neither attributed). `seam.alias.open.all` = `open-aliases` + `same-object-open`; `seam.alias.open-memop.all` = `memop-open` |
| `split.leaves-candidate: name= leaves= unknown-leaves= open-aliases= direct= own= reads= loc=` | `--split-candidates`: an ite-valued address (a `--split-leaves` selector); `direct`: open questions holding its term itself; `own`: open questions no other candidate is behind; `reads`: array reads whose index holds its term |
| `split.bool-candidate: name= target=value\|guard open-aliases= addrs= reads= cond-reads= covers= same= loc=` | `--split-candidates`: an i1 value or block guard (a `--split` selector) in the ite conditions behind open questions or in the index of an array read; `reads`: reads with it in an ite condition of the index; `cond-reads`: of those, with it as a whole condition; `covers`: other candidates in its Boolean structure; `same`: other values with the same term (`-`: none; a split replaces the named value only) |
| `split.assumed-candidate: name= assumed=1\|0 branches= selects= loc=` | `--split-candidates`: an i1 value an assume fixes (to `assumed`) that still guards branches or selects (`vc.assumed-branches`; a `--split` selector); not ranked, in program order |
| `split.arith-candidates: arith-nodes= int-values= candidates= listed= dropped=` | `--split-candidates`: `arith-nodes`: multiplication, division and remainder nodes (and the multiplication overflow predicates) of the query at the solver boundary; `int-values`: integer values whose term is an ite tree; `candidates`: integer, i1 and guard candidates that control one or more nodes; `dropped`: beyond `--split-candidates-max` |
| `split.arith-candidate: name= target=int\|value\|guard arith= mul= div= direct= feeds= cases= same= loc=` | `--split-candidates`: a value controlling arithmetic (heuristic). An int (a `--split-leaves` selector) counts a node with its term, or an ite over the atoms of its tree's conditions, in an operand; an i1 value or guard (a `--split` selector) one with it in an ite condition of an operand. `direct`: nodes with the int's term itself; `feeds`: other int values whose term holds it; `cases`: leaves (int; 0: more than `--split-max-paths`) or 2; `same`: other values with the same term. Ranked by `arith`, ints first, `feeds`, `direct`, `cases` (untuned) |
| `arith.total: ops= attributed= unattributed= locations= shared=` | `--arith-stats` (with `--smt2`, text: on stderr): the distinct `bvmul`, `bvudiv`, `bvsdiv`, `bvurem`, `bvsrem`, `bvsmod` and mul-overflow predicate nodes of the query the solver gets; `unattributed`: made or rewritten after the encoding (SeaM rules, the boundary's expansions such as `ptr.index` address arithmetic); `shared`: nodes made by ops at several locations, counted at each |
| `arith.op: op= width= operands= count= unattributed= [conds= conds-max=]` | `--arith-stats`, per operator, operand width and operand kind. The numeral operands are dropped first (the rewriter flattens products, e.g. `(bvmul y (ite ..) #x03)`); of the rest: `numeral` (at most one operand left: linear), else `ite-num` (an operand is path-merged: its value tree, through ite branches, concat parts, extract, sign / zero extension, bvneg and bvnot, holds an ite; and every leaf of it is a numeral), else `ite-sym` (an operand is path-merged), else `nonconst` (two or more non-constant operands, none path-merged); a value stored on two paths and loaded as bytes is a concat of ites; ite kinds: `conds` the distinct ite conditions of the group, `conds-max` the most of one node. A product by a path-merged value (`ite-*`) is cheap per path and can be expensive as one bit-blasted term |
| `arith.loc: op= width= operands= count= [conds-max=] loc=` | `--arith-stats`, per source location of the sea op (mul, div, rem, umulo, smulo, ptr.index) that made the node; `loc` is the last field (it may carry ` inlined-at=` and ` name=`) |
| `nondet: site= [ctx=] callee= width= value=` | an input from the model; `ctx=[3,0]` (jsonl `ctx`, a string): the context of an unrolled copy of the site ([Unroll.md](../design/Unroll.md)); `*` in it is the summary entry of a summarized loop (`ctx=[*]`, [PureLoops.md](../design/PureLoops.md), D6) |
| `memread: site= [ctx=] addr= width= value= [obj=&<id>[<off>]]` | a memory cell from the model, with the object and offset it lies in |
| `unroll-cuts: unreachable\|reached\|unknown\|error cuts= reached= [folded=] [incomplete=]` | `--unroll-check-cuts`, after an unsat (with `--check-inb`: after an unsat of every part, before `check-inb.discharges:`; with `--reach`: after `reach.summary:`, from the cut targets' answers, no rounds): the cut check's answer over its rounds (jsonl kind `unroll-cuts`, fields `status`, `cuts`, `reached`, `folded`, `incomplete`): `reached` cuts reported; `folded` (`--reach`, when nonzero): the cuts that are no reach target, erased by the lowering with their dead blocks, unreachable; `incomplete=unknown` or `error` when a round after the first reached cut stopped the check (`--reach`: another cut is unknown, or reach ended with an error), so other cuts may be reachable. Not printed after a `sat`: a finding wins ([Unroll.md](../design/Unroll.md), "Composition with a job") |
| `unroll-bound-reached: head= ctx=` | `--unroll-check-cuts`: a reachable cut, the head id of its loop and the context of the head copy the bound left out; one line per reached cut, ordered by head id (as text), then context, before `unroll-cuts:`; exit status 9 |
| `summarize: loops= refused=` | `--summarize-loops`: the `sea.loop`s replaced by their summary, and those with a summary the first slice refused (a `summarize.<why>` warning each; they stay loops) ([PureLoops.md](../design/PureLoops.md)) |
| `summary-cex: unconfirmed loops=` | a confirmed `sat` of a program `sea-summarize-loops` made (`loops=` summarized loops): not a run of the original program, since it reads fresh values at context `[*]` or fails a summary obligation (the failing assert's `name=sea.summary.init\|step\|exit`); then `result: unknown`, exit status 10 |
| `unroll: bound= copies= cuts= loops= [at=]` | `--unroll=k`: sea-unroll's bound (of loops without their own), the block copies, cut blocks and loops; `at=<head>:<k>,...` the per-loop bounds (`--unroll-at`, `--unroll-bounds`; [the loops file](loops-file.md)), only when there are any |
| `assume.unroll-bound: cuts= bound= [at=]` | `--unroll=k` left cuts: the answer holds only for executions in which every loop head runs at most its bound per context (`bound`, or the loop's own in `at=<head>:<k>,...`, only when some loop has one); discharged by `--unroll-check-cuts`, which then does not print it |
| `unroll-cuts.<line>` | `--unroll-check-cuts` (not with `--reach`, whose ledger is the run's own): a ledger line of the cut query's job (`assume.*`, `seam.premises`, `seam.out-of-object*`, `seam.ptrint*`, `seam.inb-violation*`, `premise.failed`, and `vc.goal-constant`: the lowering erased every cut, so none is reachable) or a line that explains its failure status (`seam-check*`, `narrow-check*`, `budget*`), relayed with this prefix, those of the last round only (the round whose answer ends the check; when every cut is reached, the last sat round) (jsonl: a `stat` record, key `unroll-cuts.<key>`); the cut check's answer rests on them |
| `replay: <status>` | the interpreter's status on the model's inputs, normally `assert-failed` |
| `replay: assert-at: <where>` | where the failing condition is computed ([below](#where-a-counterexample-fails)) |
| `at: <MLIR location>` | the whole MLIR location of the op that ended the replay |
| `replay: assert-op: <where>` | the `sea.assert` that failed |
| `replay: assert-path: <where> <- <where> ...` | up to five branch locations on the way, most recent first |
| `print: <path> = <value>` | a print operation evaluated in the replay ([notation](print.md)) |
| `validate: checked= mismatches= dontcare=` | values compared between the model and the replay |
| `premise.failed: <name> [size=<n> room=<r>] at=<where>` | the replayed run fails a premise assert, not a property assert: the answer is inconclusive (exit status 4, error `vc.premise-failed`). `--symbolic-size=assert`: name `symbolic-size-bound`, at the allocation whose size $n$ in the counterexample exceeds its room $r$ (`?`: not found). A bound on the size in the harness passes it; so can a rerun with `--max-symbolic-size` $\ge n$, if placement can give that much room (an unbounded nondet size can be far larger: `place.out-of-space`) |
| `vc.ack-stride-promise-broken: <gep> promise=<P1\|P2\|P3> what=<nusw\|nuw\|inbounds> breaks=<n> via-memory=<0\|1>` | `--ack-stride` (default on with `--seam`): a model that puts two executed reads whose constraint the stride rule dropped at one index, and a replay that fails and breaks a GEP promise at an access. The GEP of the first such access, the part of its promise broken, its flag, the number of (access, broken promise) pairs of the run, and whether the pointer went through memory. Exit status 4, error `vc.ack-stride-promise-broken` ([PtrIndex.md](../design/PtrIndex.md) section 5) |
| `vc.ack-stride-promise-broken-access: <op> <where>` | the access of that line: the first of the run whose address carries a broken promise |
| `interp.earlier-version-loads: <n>` | loads of an earlier memory version in the replay; `validate` checks their values |
| `interp.earlier-version-memmoves: <n>` | memmoves of the replay whose source is an earlier memory version |
| `mismatch: ...` | one value where they differ (then exit status 2) |
| `seam.rule.<rule>: <n>` | how often a SeaM rule fired (`--seam-stats`) |
| `seam-check: firings= checked= valid= invalid= unknown= unexpressible= covered= failed= [unknown-rlimit=] premise-false=` | `--seam-check`, after the verdict: each rule firing (or a sample) checked as `premise => lhs = rhs` ([SeaM.md](../design/SeaM.md#rule-trail-and-per-firing-check)). `unexpressible`: the premise cannot be stated; `premise-false`: the premise is unsatisfiable, so the firing holds only vacuously. Neither is counted valid; `invalid`, `failed` and `premise-false` give exit status 5 |
| `seam-check-premise-false: id= rules= premises= op= loc=` | one premise-false firing, then its `seam-check-lhs:` and `seam-check-rhs:` lines. The rule is correct under its premise, but no assignment satisfies the premise (with the layout). Either the rules gave a pointer the wrong object (a SeaM bug), or the access leaves its object (an A-INB violation: the discharge job, `--check-inb`, finds it), or the firing is on a path no execution takes; the check does not tell these apart (fail closed). Warning and error `seam.check-premise-false` |
| `vc.sink-assumes: <n>` | assumes moved by `--sink-assumes` |
| `vc.expand-memmove: k=<K> expanded=<n> bytes=<n> kept-symbolic=<n> kept-over-k=<n> kept-word-layout=<n> kept-abstract=<n> kept-tracked=<n> kept-companion-mirror=<n> kept-ptr-companion=<n>` | `--expand-memmove`: memmoves expanded into copies (and their length in index units, `bytes`) and kept, by reason ([Short memmoves as copies](../design/SeaM-memops.md#short-memmoves-as-copies-expand-memmovek)) |
| `vc.range-fold: mode=<on\|check> <key>=<n> ...` | `--range-fold`: keys in alphabetical order: `bool`, `checks`, `depth-cap`, `empty`, `facts`, `facts-skipped`, `facts-used`, `icmp`, `no-facts`, `queries`, `select`, `wrap-flags` ([Range folding](../design/RangeFold.md#counters)) |
| `vc.assume-fold: uses=<n> by-assume=<n> by-assert=<n> by-edge=<n> values=<n> branches=<n> selects=<n> asserts-held=<n> asserts-failed=<n> blocks=<n> int-uses=<n> int-values=<n> rounds=<n>` | `--lower` (on by default; only when it folded a use): `sea-assume-fold`, uses of i1 values that a dominating assume or assert, or every edge into a dominating block (`cond_br %c`: 1 on the true edge, 0 on the false one), fixes replaced by constants (`by-assume` / `by-assert` / `by-edge`: by which kind of fact); `asserts-held` / `asserts-failed`: asserts whose condition became 1 (dropped) / 0 (a direct failure); `blocks`: blocks no path reaches after it; `int-uses` / `int-values`: uses of an integer `x` replaced by `K` under a fact `x == K` (same sources and regions; integers only), distinct such `x`; `rounds`: rounds that replaced a use (a substitution can make a new fact: `icmp eq y, x` with `x` replaced is `y == K`) ([Assume folding](../design/AssumeFold.md#counters)) |
| `vc.prune-edges: edges=<n> by-args=<n> dead-target=<n> falsified=<n> cond-br=<n> unreachable=<n> blocks=<n> rounds=<n> fold-uses=<n>` | `--lower` (on by default; under `--reach` only with `--reach-fold-facts`; only when it pruned an edge): `sea-prune-edges`, edges on which no execution reaches an assert or a halt removed (`by-args`: constant block arguments make the target's leading assume 0; `dead-target`: every path from the target blocks); `falsified`: edges whose arguments falsify an assume, counted where they are (the removed edge may be one before them); `cond-br`: branches made an assume and a br; `unreachable`: branches replaced by `sea.unreachable`; `blocks`: blocks cut off; `rounds`: rounds that pruned; `fold-uses`: uses folded by the assume-fold rewrite between rounds ([Edge pruning](../design/PruneEdges.md#counters)) |
| `vc.assumed-branches: branches=<n> selects=<n> values=<n>` | cond_br / select ops of the program the VC encodes whose condition is a value an assume fixes (any position; only when there is one): with `sea-assume-fold` on, those no check that fixes it dominates; each value is a `split.assumed-candidate` ([Assume folding](../design/AssumeFold.md#what-it-leaves-vcassumed-branches-splitassumed-candidate)) |
| `vc.expand-mem-fill: expanded=<n> cells=<n> kept=<n> expanded-word-layout=<n> expanded-keyed=<n> expanded-other=<n>` | `--lower` of a program with `sea.mem.fill`: fills expanded into cell stores and the stores made (`cells`), fills kept as SeaM `mfill` terms (`--seam`: byte memories), and under `--seam` the fills expanded by kind of memory ([Constant data in memory](../design/MemFill.md#seam-the-mfill-term)) |
| `vc.widen-memory: bytes=<n> classes=<n> k=<K> other=<n> widened-2=<n> widened-4=<n> widened-8=<n>` | `--widen-memory=<K>`: memory classes, the classes widened to each word size (`widened-<k>` for every size up to $K$, at least 8), byte memories kept as bytes, and classes that are not byte memories (word, keyed or wider-cell memories) |
| `vc.box-all: dead=<n> empty=<n> expand-max=<K> expanded=<n> guarded=<n> lowered=<n> nondets=<n>` | `--lower` of a program with `sea.box.all`: box ops erased unused, constant empty boxes (true), `--box-all-expand`, boxes expanded at every index, boxes entered behind a non-empty test, ops lowered to one index (guarded ones included), index nondets made ([sea.box.all](../design/BoxAll.md)) |
| `vc.ptr-load-unwritten: <n>` | `--lower` with `--ptr-meta-root=zero` (default): pointer loads from a memory no pointer store, memset or fill reaches (syntactic: memory operands, memmove sources, block arguments; roots and memhavoc do not count), each warned `fat.ptr-load-unwritten`. Such a pointer has no object (size 0) and is not dereferenceable, so an assume that it is blocks: a harness that means it as an arbitrary input pointer is vacuous there ([The A-INB discharge job](../design/CheckInb.md#stale-pointer-metadata)) |
| `vc.fold: assume-false=<n> assert-false=<n>` | the lowering folded an assume or assert of constant false (warnings `fold.assume-false`, `fold.assert-false`; `sea-merge-asserts` also warns `fold.assert-false` for an assert of constant 0, except the only assert right before the halt without a source location: SeaHorn's error marker `assert false; halt`; canonicalize warns it for a merged assert's branch whose condition a later lowering made 0; an assert that becomes constant only in canonicalize's own folders, such as `icmp ne x, x`, is not reported, though the verdict still shows it); only when one did. The counts are of every program in the file the lowering ran on, not only the selected one |
| `vc.goal-constant: true cause=folded\|no-assert` | the safety goal was decided before the solver, not by it (the line makes no claim that the answer is or is not the intended proof). `folded`: every assertion is true as encoded, by identity (`true`, `x = x` of one term, the connectives over them; after `--simplify` when it is on), whatever made it so: the lowering's folds, which may use the program's facts (`--range-fold` from an assume, load-store forwarding, `sea-assume-fold`), or a claim true by identity. `no-assert`: no assertion is left in a block a path reaches (vacuity, with `vc.statically-safe`). The line only reports (no warning, the status is the unsat's): check that the claim is the intended one. Not under `--reach`; match the key at the start of a line (the cut query's is relayed as `unroll-cuts.vc.goal-constant`); with `--brunch-stats`, `BRUNCH_STAT vc.goal-constant true` and `vc.goal-constant-cause <cause>`. The exit status is the unsat's |
| `vc.statically-safe: no reachable sea.halt ...` | no path reaches the assertion (every one is blocked, e.g. by a folded `assume` of false): it cannot fail; the solver still answers (`unsat`) |
| `seam.ptrint: assumed loads=<n>` | `--ptr-companion=assume`: split pointer loads that rest on A-PTRINT |
| `seam.ptrint: checked loads=<n>`, then `seam.ptrint: holds` or `seam.ptrint: not discharged` | `--ptr-companion=check`: the loads checked, and the answer (`holds` for `unsat`) |
| `seam.ptrint-violated: <where> addr= [obj=] bits= stored=` | `--ptr-companion=check`, `sat`: a split pointer load in the replay that reads bits other than the pointer last stored there |
| `seam.ptrint-unstored: <where> addr= [obj=] bits=` | `--ptr-companion=check`, `sat`: a split pointer load from a cell no pointer was stored to |
| `seam.ptrint-replay: loads= holds= violated= unstored=` | `--ptr-companion=check`, `sat`: the split pointer loads of the replay; the `sat` is confirmed if one fails |
| `assume.a-sep: drop-fresh-memhavoc=<n>` | `--lower` of an abstract program dropped n memhavocs of fresh objects whose no-op rests on A-SEP: a run that executes the memhavoc may also access (read or write, through any pointer, in any order) the memory as it was before it, or the memhavoc's range is not provably in its object (also without `--seam` and with `--seam-premises=0`; the latter also warns `drop-fresh-memhavoc.range`, since the static out-of-object report does not see a dropped memhavoc); a separate memory-safety check discharges it |
| `assume.addr0-is-null: vc null-uses=<n>` | `--lower`: placement puts the null object at address 0, so the VC identifies null with address 0 (n: uses of its segment); a fact about the target, not discharged |
| `assume.memhavoc-null-noop: vc sites=<n>` | `--lower`: memhavocs whose pointer may be null, guarded so that the VC runs them only when it is not, or of a fresh object or null and dropped (`sea-drop-fresh-memhavoc`); both rest on `--memhavoc-null=noop` (under `=error` neither happens) |
| `assume.ptrint-provenance: select=<n> mask=<n>` | `--ptr-int-idiom`: pointer selects written through integers that `sea-ptr-int-idiom` made pointer selects, by form; each result has the object of the pointer that went through the integer, which rests on the assumption that the round trip keeps it ([the pointer sort](../design/PtrSort.md#removing-the-ptr-int-idiom)); not discharged |
| `assume.ptr-meta-intact: unchecked=<n> loads=<n>` | the fat-pointer lowering: `unchecked` `sea.ptr.base` / `sea.ptr.dereferenceable` of pointers loaded from memory (of `loads` pointer loads) read the offset and size stored with the cell without checking that they belong to the loaded address; an integer store or a pointer store over part of a stored pointer leaves the old ones, and with `--ptr-meta-root=free` a cell no pointer was stored to has free ones (not printed with the default `--ptr-meta-root=zero` when the program has no integer write and no partial pointer write into a pointer-holding memory: `vc.ptr-meta-root: zero intact=syntax unchecked=<n> aligned-ptr-writes=<n>`, the last the pointer stores and memmoves whose trusted `align` says they cover whole pointer cells, which the rule relies on). `--ptr-meta-addr=check` checks it for the `--check-inb` bounds checks ([The A-INB discharge job](../design/CheckInb.md#stale-pointer-metadata)) |
| `assume.ptr-int-copy-inb: checked=<n> int-loads=<n> partial-ptr-writes=<n>` | `--ptr-meta-addr=check`: `checked` bounds checks of `--check-inb` compared a loaded pointer's address with the address its metadata belongs to; bytes of a pointer far outside its object can equal that address, so the checks rest on the assumption that pointer bytes reaching another pointer's cell other than whole come from pointers in their object or one past their end. Only when the program has `int-loads` integer loads from a pointer-holding memory and an integer write into one, or `partial-ptr-writes` pointer stores / memmoves into one that may cover part of a stored pointer (no `align` or one below the pointer's size, or a memmove length that is not a constant multiple of it) (syntactic); not discharged ([The A-INB discharge job](../design/CheckInb.md#stale-pointer-metadata)) |
| `assume.memhavoc-null-noop: uses=<n>` | after `replay.original:` (and in `sea-run`): memhavocs of the null pointer the run executed as no-ops, an open semantics decision (`--memhavoc-null`) |
| `assume.addr0-is-null: uses=<n>` | after `replay.original:` (and in `sea-run`): steps of the run that rested on the assumption that address 0 is null; only when there are any |
| `replay.original: status= at= match= nondets= cells= defaulted= unmapped= [box-all-false=(<k>..)]` | `--replay-original`, `sat`: the input program before any pass, run on the model's inputs (with `--ptr-int-idiom`: the program after `sea-ptr-int-idiom`, since the input before it cannot run abstractly); `match=yes` if it fails the same assertion ([below](#replay-on-the-original-program)); `box-all-false`: the first false index of the first false `sea.box.all` of that run |

The [sea-vc reference](../agents/sea-vc/index.md) lists every line, including all counters.

### Reach

`sea-vc --reach` (`=checks`, the default, or `=blocks`) asks, for each
target of the lowered program, whether an execution reaches the top of it
with every earlier assume holding. It prints no `result:` line: it is not
a safety verdict.

| line | meaning |
|---|---|
| `reach.config: kind=checks|blocks solver=incremental|separate rlimit=<n> splits=<n> model-runs=0|1 order=program|deepest` | the run's settings; `splits`: blocks split so that each target has a block right before it |
| `reach: <id> <status> op=<op> [reason=] [replay=] [mismatches=] [witness=] time=<s> at=<where>` | one target, in program order; `status` is `reachable`, `unreachable` or `unknown` |
| `reach.summary: targets= reachable= unreachable= unknown= queries= time=` | the totals |

- Targets with `checks`: every `sea.assume`, `sea.assert` and
  `sea.unreachable` (where the lowering leaves an assume of constant
  false). With `blocks`: every block, at the location of its first located
  op. Sites the lowering removed (an assume of true, the code after an
  assume of false) are not listed. With `--check-align` or
  `--check-ptr-index`, the one merged assert of the promises is a target
  like any other.
- `site=<k>` (at the end of the line): the reach site of the target, the
  position in program order of the input check it stands for. `--reach`
  tags every `sea.assume` and `sea.assert` of the input with it
  (`sea.reach_site`) before any pass; an input that already has the
  attribute keeps its tags, and a tag two checks share is the error
  `vc.reach-site`. The lowering keeps the tag on the checks it keeps, on
  the `sea.unreachable` of an assume folded to false (the same top of op)
  and on the `sea.assume` `sea-merge-asserts` makes of an assert (reached
  once the assert holds; an assert of constant true becomes only that
  assume, with no branch). Checks the lowering makes have none. Two
  lowerings of one input match their targets by site
  (`utils/cover-diff.py`). A check of the constant true also has
  `cond=true`, and `next=<k>`, the site of the next target in its block,
  if there is one: the check is reached iff that target is. Canonicalize
  (in `--lower`) erases such a check, and the site is not listed. With
  `--reach-keep-sites`, canonicalize replaces it (tagged) by a reach-site
  marker, `sea.print "<op>"` with the tag, which is a target too:
  `op=sea.print ... site=<k> of=<op> cond=true` (`of` the check it stands
  for; jsonl field `of`): an input assert whose marker has `cond=true`
  folded to true. The markers of the jobs that drop the program's asserts
  (`--check-inb`, `--check-align`, `--check-ptr-index`,
  `--range-fold=check`) have no `cond=true`. With `--reach-failures`,
  the failure of each tagged assert is a target too: a marker `of=sea.assert.fail`
  with the assert's site and the id `<assert id>.fail`, alone in a block
  reached iff an execution reaches the assert with its condition false
  (`sea-split-assert-failures` before the targets are listed; for a merged
  assert, the landing block of `sea-merge-asserts`).
  The reach lowering leaves `sea-assume-fold` and `sea-prune-edges` out
  (they would erase the checks and blocks they make constant or dead, and
  their targets); `--reach-fold-facts` runs both, an opt-in for performance
  whose targets are a subset ([Assume folding](../design/AssumeFold.md#under---reach),
  [Edge pruning](../design/PruneEdges.md)).
- The id is the target's `file:line:col`, then the call sites it was
  inlined at, each after `@`; a position in the `.mlir` file itself (an op
  the exporter left without a source position) is written with the file's
  basename, so copies of one program in different directories give the
  same ids; `unlocated#<k>` for a target without a position, and `#<n>` on
  the second and later targets with one id. Ids are stable for one input
  and one set of options.
- `reason`: `cfg` (no path from the entry reaches the target), `rlimit`,
  `timeout`, or the solver's words for an `unknown`.
- `replay`: each `reachable` target's model is run in the interpreter.
  `reached`: the run reaches the target and its values agree with the
  model up to it. `mismatch` or `not-reached` is a bug (exit status 2), so
  is a run that reaches a target the VC answers `unreachable`
  (`vc.reach-inconsistent`; only runs that reached their own target, agree
  with the model and stay inside every object count). `memory-error`: the
  run leaves an object before the target. Under `--seam` every model is
  also run on the input program, whose accesses are checked against their
  objects, as for a counterexample (`vc.seam-inb-spurious`); the answer
  rests on the premises, which that run may break (exit status 4).
  `inb=undetermined`: that check could not decide (the run reads a nondet
  memory cell).
- `witness`: with `--reach-witness=<dir>`, the run's `nondet:` and
  `memread:` lines, which `sea-run --input-file` replays; its header says
  on which program: the lowered one (with `--lower`; `sea-opt
  --sea-vc-lower='reach=true'` with the same options: the reach lowering,
  without `sea-assume-fold` and `sea-prune-edges` unless `--reach-fold-facts`) or the input
  program.
- An unreachable check site means unsatisfiable preconditions before it,
  or dead code. The `seam.premises` and `assume.*` lines are the
  assumptions every answer rests on. The reach runs (the replays and the
  in-bounds check)
  use the interpreter's options of the safety replays (`--addr0-is-null`,
  `--memhavoc-null`); after the summary, `assume.addr0-is-null: uses=<n>`
  and `assume.memhavoc-null-noop: uses=<n>` count the steps of all of them
  that rested on those assumptions.

#### Model runs

The replay of a reachable target's model is an execution of the program:
every target it reaches (it is about to execute the target's op) whose
query is still to come is reachable without a query, unless
`--reach-model-runs=false`. Only replays that reach their own target and
agree with the model count; under `--seam`, a target also needs the input
program's run on the model to reach it inside every object, as for the
model's own target.

| line | meaning |
|---|---|
| `reach: <id> reachable op=<op> via=model-run by=<id> [inb=undetermined] [witness=<file>] time=0.000 at=<where>` | a target the model of target `by` reached; `witness`: that model's witness |

- `reach.config` has `model-runs=0|1 order=program|deepest`, and
  `reach.summary` ends with `model-runs=<n>`, the targets decided so.
- The queries go in reverse program order (`--reach-order=deepest`, the
  default; `=program` in order): the model of a deep target passes the
  targets before it.
- The cross-check stays: a clean run that reaches a target the solver
  answered `unreachable` is `vc.reach-inconsistent`.

#### Concrete runs first

With `--reach-corpus` or `--reach-fuzz`, concrete runs decide what they
can before any query, and the solver gets the rest. The corpus files run
first, in order, then the fuzz trials (the mutations of `sea-run --fuzz`);
they run on the program the targets are listed on (after the lowering and
the splits), with the reach replays' interpreter options. The queries of
the rest use a new solver each (`--reach-incremental=false`) unless
`--reach-incremental` is given. A run reaches a
target when it is about to execute the target's op: its prefix up to there
is an execution with every earlier assume holding, which is what the
query asks. What the run does after that (an assume that blocks it, a
failing assert, a memory-safety stop) does not matter.

| line | meaning |
|---|---|
| `reach: <id> reachable op=<op> via=run by=seed:<file>\|trial:<n> [inb=undetermined] [witness=<file>] time=0.000 at=<where>` | a target a run decided; `by`: the first run that reached it, a corpus file or a fuzz trial (1-based, corpus runs counted); `witness`: that corpus file, or with `--reach-witness` the trial's inputs as `<dir>/reach-<k>.txt` |
| `reach.runs: decided=<n> model-run=<n> solver=<n> cfg=<n> unknown=<n> trials=<n> seeds=<n> inb-violated=<n> time=<s>` | after `reach.summary`: the targets the runs decided, model runs decided, the solver decided, the CFG decided (no path), left unknown; the runs made and their time |

- `reach.config` has `corpus=<n> fuzz=<n>` at its end.
- `--reach-query=false`: no query at all; a target no run reached is
  `unknown reason=no-query` (exit status 3), and `reach.config` has
  `query=0`. `utils/cover-diff.py` runs a witness of one lowering so on
  another.
- Under `--seam`, a run that reaches a target also runs on the input
  program, as a model's run does; a run that leaves an object before the
  target, or that leaves one and reaches the target only by a location
  other ops share (a folded assume, a merged assert, a block), so that
  the order is not known, decides nothing (`inb-violated`), and the solver
  answers that target. The same holds for model runs.
- The deciding runs' uses of `addr0-is-null` and of `memhavoc(null)` as a
  no-op are added to the `assume.*: uses=<n>` lines (each run once, the
  whole run).
- The targets the runs decide are not checked against the VC: a run is the
  reference semantics.

#### Block ids

`--reach` also gives every block of the input a stable id before any pass:
`sea.block_ids = ["<n>"]` on its terminator, n its position in the
program. The passes keep them: a block merged into its only predecessor
holds both lists; a split leaves the list on the head and gives the tail
the id `<last>.s<k>` (a piece of the block); a block a pass adds gets
`<last>.<role><k>` (`h` the guarded memhavoc, `m` the memset expansion,
`f` the landing block of a merged assert, `p` / `q` the pass and fail
blocks of an assert's failure target), `x` the exit block of the merged
asserts and `t` R_T's target block; an edge block of
`sea-split-critical-edges` gets `<a>><b>` (the last id of its source, the
first of its target); the ids of an erased block are gone. R_T keeps the
ids, and `sea-vc --smt2` on a program that carries them ends the query
with one comment per block guard, `; sea.block-ids <guard> <id>,<id>...`:
`utils/query-diff.py` builds its Skolem hints from them. A block a path
from the entry reaches without ids (a pass lost them) is the warning
`vc.block-ids-missing`. Without `--reach` (and on a program without ids)
nothing is added.

#### R_T programs

`--reach-programs=<dir>` writes, for each target T, R_T: the program the
targets are listed on (after `--lower`) with every `sea.assert` dropped,
the block of T split right before T and ended by a branch to a new block
`sea.assert false; sea.halt` (T's location; the assert has
`sea.reach_target = "<id>"`), every other `sea.halt` replaced by
`sea.unreachable`, and the blocks no longer reachable from the entry
erased. A run fails R_T's assertion iff it reaches the top of T with every
earlier assume holding: `sea-vc` on R_T answers `sat` iff `--reach` answers
`reachable`, and T's witness fails R_T's assertion in `sea-run`. R_T is in
BMC form when the input is. For a target no path from the entry reaches
(`reason=cfg`), R_T has no assertion and no `sea.halt` left: statically
safe, `unsat`. `sea-vc --reach` on R_T lists its assert with T's id, taken from the
`sea.reach_target` attribute, whatever its location; R_T's other targets
are numbered on R_T (`#n`, `unlocated#k`), and the `sea.unreachable` that
replaced each other `sea.halt` is a target of R_T. Compare R_T programs by
the attribute, not by the other ids. R_T is the program after `--lower` with the run's options:
under `--seam` the lowering keeps memset and memmove of symbolic length,
so run `sea-vc --seam` on it. One `reach.program: <id> op=<op> file=<path>
at=<where> [site=<k>]` line per target, then `reach.programs: <n> dir=<dir>`. `sea-opt
--sea-reach-target="id=<id>"` builds one R_T.

The lines of `sea-run`: `program:`, `nondet:` and `memread:` (with an
`origin`: `input`, `zero` or `random`), `value:` (with `--trace`), the
`print` lines, `status:`, `at:`, `assert-at:`, `assert-op:`,
`assert-ctx: [<i>,<j>]` (an `assert-failed` run in a loop), `assert-path:`,
`box-all-false: index=(<k>[, <k>]) op=<where>` (an
`assert-failed` run in which a `sea.box.all` was false: the first such op
and its first false index, [sea.box.all](../design/BoxAll.md)),
`reached:` (for a `memory-error`), `message:` (for an
error), `deferred:` (with `--defer-memory-errors`, when the run went past a
memory-safety violation), `steps:` and `interp.shadow-outside: <n>` (only
when n > 0: accesses of pointer-indexed shadow memories with a cell outside
its object, which are not errors; see `sea.mem.const` in
[the dialect reference](dialect.md)). See
[Deferred memory errors](fuzzing.md#deferred-memory-errors).

### Replay on the original program

`--replay-original` checks the lowering on each counterexample. The replay
validates the model against the lowered program, the one the VC was made
from; a pass that changes what the program does gives a model that the
lowered program confirms. So after a confirmed `sat`, `sea-vc` also runs
the input program as it was before any pass, with the model's inputs:

- a nondet value by its site: the op kind, the site number and the
  callee (a `sea.struct.nondet` is the `sea.nondet` of the same site after
  `sea-scalarize-structs`). The number alone is not enough: a pass may
  reuse the number of an op it dropped;
- a memory cell lazily, when the run reads it: a cell `<object>+<offset>`
  of an abstract memory is the model's cell at the object's placed base
  (its `sea.segment`) plus the offset; a byte of a memory widened to
  aligned words is its byte of the word (little-endian); a `sea.memhavoc`
  the lowering dropped (`sea-drop-fresh-memhavoc`) reads its chain's
  initial `sea.mem.nondet` (through block arguments), as the lowered
  program does.

Inputs the model leaves unconstrained (`defaulted`) and sites or objects
the lowered program no longer has (`unmapped`, for example a load folded
away or an object never accessed) read as 0. The run defers memory-safety
violations, as `sea-run --defer-memory-errors` does.

The check passes (`match=yes`) when the run fails the same assertion:
`assert-failed`, or `memory-error` that reached that assertion. Before
the clone, each `sea.assert` gets an id, the attribute `sea.assert_id`;
`sea-merge-asserts` copies it onto the branches it makes of the assert,
so both runs name the failing assert by its id, also when two asserts
share a location or have none. If a pass rebuilt that branch without
the attribute, the assert is compared by its location, and only if no
other assert has that location.
Otherwise:

- `match=undetermined`, warning `vc.replay-original-undetermined`, exit
  status unchanged: the interpreter cannot run the original program on
  these inputs (`ptr.to_int` before placement, a pointer load from nondet
  cells), or the run reached the step limit (a `sea.box.all` with a large
  box: the interpreter runs every index), or the run loaded an earlier memory version, which the in-place
  interpreter reads right only if the program's Mem-SSA claim holds; or
  the run read an `unmapped` input; or the assert cannot be told apart;
- `match=no` after a memory-safety violation: exit 4
  (`vc.replay-original-memory-error`). Placement gives the program a
  meaning where the abstract program has an error;
- `match=no`: exit 6 (`vc.replay-original-mismatch`). A pass of the
  lowering is wrong, or the program's behavior depends on where placement
  puts its objects (a pointer one past the end of an object compared with
  the next object).

It is off by default. It runs only on `sat`, costs one interpreter run, and
adds the `replay.original:` line, and, when its failing assert ran in a
loop, a line `replay.original: assert-ctx: [<i>,<j>]` (jsonl `assert_ctx` of
the `replay-original` record). Without a lowering (`--lower` or
`--sink-assumes`) it prints `replay.original: skipped (...)`, and the same
for the check jobs (`--check-align`, `--check-ptr-index`,
`--ptr-companion=check`), whose assertions are not the program's.

### The A-INB discharge job

`sea-vc --check-inb` ([design](../design/CheckInb.md)) prints, before its
`result:` line:

```text
check-inb: checks=<n> static=<n> left=<n> zero-length=<n>
check-inb.solver: <name> (<reason>) ro-arrays=<mode> (<reason>)
check-inb.split: folded=<n> parts=<n> trivial=<n> to-solve=<n>
check-inb.ptr-meta: addr=<off|check> checked=<n> unchecked=<n> aligned-ptr-writes=<n> [root=zero int-writes=<n> partial-ptr-writes=<n> intact=<syntax|assumed> unwritten-loads=<n>]   (--ptr-meta-addr=check, or unchecked queries with --ptr-meta-root=zero)
check-inb-dir: <path>                       (a kept directory only)
check-inb.manifest: <path> parts=<k>        (--vcgen-only only)
check-inb.part: <i> id=<check id> at=<loc> result=<r> status=<exit> time=<s> [solve-time=<s>] [fail-at=<loc>]
premise.failed: <name> size=<n> room=<r> at=<loc> part=<i>   (a part that failed a premise assert)
check-inb.parts: total=<n> unsat=<n> sat=<n> unknown=<n> other=<n> skipped=<n> premise=<n> median-time=<s> max-time=<s> solve-time=<s> time=<s>
check-inb.part-diags: none | <kind>=<parts> ...
[unroll-cuts.<line> ... / unroll-bound-reached: ... / unroll-cuts: ...]   (--unroll-check-cuts, after an unsat of every part)
check-inb.discharges: a-inb a-sep a-null [a-nowrap] | none under=<name>,... | none
```

One `check-inb.part` line per part, as it ends. `a-nowrap` is listed only
when every placed object is smaller than 2^(w-1) units (warning
`check-inb.nowrap-not-implied` otherwise). `under=` lists the
assumptions the result rests on, sorted, or `none`: the parts'
`assume.*` names in effect but the discharged premises, `addr0-is-null`
(the job's placement), the job's own `*-assume` warning kinds, and
`memhavoc-null-noop` when a check passed for the null pointer itself or
the lowering guarded or dropped a memhavoc for it, `ptr-meta-intact`
when a check (or the program's own query) read the metadata of a pointer
loaded from memory without the address check (`--ptr-meta-addr=off`, the
default), and `ptr-int-copy-inb` when a check compared the address
(`--ptr-meta-addr=check`) and the program has an integer load from a
pointer-holding memory and an integer write into one, or a pointer store
or memmove into one that may cover part of a stored pointer.
`unroll-bound` is listed when the program has cuts, unless
`--unroll-check-cuts` answered `unroll-cuts: unreachable`; then
`under=` also has the cut query's `unroll-cuts.assume.*` names in
effect (but the premises the job discharges).
`check-inb.ptr-meta` counts, with `--ptr-meta-addr=check`, the checks of
loaded pointers that check the metadata's address and the program's own
queries that do not, and the pointer writes whose `align` says they
cover whole pointer cells; with `--ptr-meta-addr=off` it is printed when
(with `--ptr-meta-root=zero`) some query of a loaded pointer's metadata
is unchecked. With
`--ptr-meta-root=zero` (default) the `root=zero` fields follow: the
integer writes and partial pointer writes into a pointer-holding memory,
and `intact=syntax` when both are 0 (the unchecked queries then need no
`ptr-meta-intact`), `assumed` otherwise, and `unwritten-loads`, the
pointer loads warned `fat.ptr-load-unwritten`: a discharge that needs an
assume of such a pointer's dereferenceability holds vacuously there. `result` is the part's
`result:` (`error` or `inconclusive` for a part that ended with status 1,
2, 5, 6 or 4, whose own `result:` is `unknown` after a solver `sat`);
`other` counts those. A part whose run failed a premise
assert (`--symbolic-size=assert`, status 4 with a `premise.failed:` line)
is `premise-failed`, counted as `premise`, and its `premise.failed:` line
follows, with `part=<i>`: the job exits 4 (the premise class; with a sat
part too, the same) and prints `result: unknown`. In jsonl the records are
`check-inb`, `check-inb.solver` (solver, reason, ro_arrays (`uf` or `array`),
ro_arrays_reason (`default`, `--ro-arrays` or `--z3-logic`)),
`check-inb.split` (folded, parts, trivial, to_solve),
`check-inb.ptr-meta` (addr, checked, unchecked, aligned_ptr_writes,
[root, int_writes, partial_ptr_writes, intact, unwritten_loads]),
`check-inb-dir` (path), `check-inb.manifest` (path,
parts), `check-inb.part`, `premise` (the part's fields and `part`),
`check-inb.parts`, `check-inb.part-diags`
(one field per kind) and `check-inb.discharges` (fields `premises`,
`under`), with the fields of the text.

The job directory's `manifest.json` (format version 1; fields are only
added) lists every part with its argv, relative to the directory, and
the job-level inputs of the discharges line (`discharge`); its fields and
the rule that rebuilds the line from it and the parts' outputs are in
[the design note](../design/CheckInb.md#the-manifest).

A part that ends with status 1, 2, 4, 5 or 6 also gets `error=<kind>` on
its `check-inb.part` line (the `[kind]` of its first error line, `-`
without one) and a line `check-inb.part-error: <i> <first error line>`
(jsonl `check-inb.part-error`: part, message).

### Where a counterexample fails

After `replay: assert-failed` (`sea-vc`) or `status: assert-failed`
(`sea-run`):

- `assert-op` is the failing `sea.assert`. When `sea-merge-asserts` (part
  of `--lower`) merged several asserts into one, it is the original assert
  that failed, and `at:` shows that assert's whole MLIR location.
- `assert-ctx` (only when not empty) is the loop context of the failing
  assert, written as `ctx=` of a nondet: `[3,0]` is iteration 3 of the
  outer loop and iteration 0 of the inner loop, outermost first. It covers
  CFG loops (the iterations of the interpreter's loop forest) and
  `sea.loop`. A run outside loops prints no line. The replay of a lowered
  program is loop-free, so `sea-vc` gives the context with
  `--replay-original`: `replay.original: assert-ctx` is the context of the
  failing assert in the original program, which still has its loops.
- `assert-at` is where the failing condition is computed: the op that
  defines it, or, for a chain of `sea.and`, the first false conjunct. For
  a constant or block-argument condition (SeaHorn merges its checks into
  one `assert false` reached by branches), it is the last executed op
  before the assert that has a file location, usually the branch of the
  check that failed. Source locations rank over named locations, which
  rank over positions in the .mlir file. Print operations never count.
- `assert-path` lists up to five branches of the run, most recent first.
  In a program with source locations it lists only source locations: a
  `sea.cond_br` without one is shown at the location of its condition,
  else of the last op before it in its block, and is left out if neither
  has one. A program without source locations keeps its .mlir positions.

### Locations

Each `<where>` above, and `at=` in print lines, has the form

```text
<file>:<line>:<col> [inlined-at=<file:line:col>[,<file:line:col>...]] [name=<name>]
```

The position is first: the op's source location if it has one, else its
position in the input .mlir file, or `-` if there is none. For an op
inlined from a callee (`loc(callsite(<callee> at <caller>))`), the
position is the innermost one, in the callee, and `inlined-at=` lists the
call sites, innermost first and the entry function's call last:
`callsite("f.c":3:5 at callsite("g.c":9:2 at "main.c":20:7))` shows as
`f.c:3:5 inlined-at=g.c:9:2,main.c:20:7`. `name=` is the name of a named
location and is the last field: `loc("claim.x")` on line 154 shows as
`p.mlir:154:3 name=claim.x`, and `loc("claim.x"("a.py":61:4))` as
`a.py:61:4 name=claim.x`. Print and `print.object` lines write the same as
`at=<pos> [inlined-at=...] [at_name=<name>]`.

### Placement files

`sea-vc --lower --place-out=<file>` (`sea-opt` pass option
`sea-place-static{place-out=<file>}`) writes the placement of the
program's objects, one object per line; `#` starts a comment:

```text
# sea-place-static placement of @main: one object per line
name=null kind=null base=0x0 size=0 align=4611686018427387904
name=stack.5 kind=stack base=0xbfffffb0 size=80 align=8
name=global.s_allocator_static kind=global base=0x8048018 size=40 align=8
```

`name` is the object's segment name (`<kind>.<site>` for an allocation,
`nondet.<site>` for a nondeterministic pointer, `global.<name>`,
`func.<name>`, `null`), `kind` its kind, `base` its address, `size` the
units reserved (the allocation size, `max-symbolic-size` for a symbolic
one) and `align` its alignment. A concrete program has no objects to place:
the file has the comment only.
A file that cannot be written is the error `place.out-file`.

`--place-in=<file>` (`place-in=<file>`) places every object at the base the
file gives it, instead of computing one. The pass still checks the bases
as an allocator, and each violation is an error:

| error | cause |
|---|---|
| `place.in-unplaced` | an object of the program the file does not name (the file's writer did not have it) |
| `place.in-mismatch` | the file's `kind`, `size` or `align` of an object differs from the object's own |
| `place.in-align` | a base that is not a multiple of the object's alignment |
| `place.in-null` | the null object not at 0, or another object at 0 |
| `place.in-width` | an object that does not fit the program's address width |
| `place.in-overlap` | two objects whose address ranges overlap |
| `place.in-redzone` | an object in the redzone of the object below it (`--place-redzone` units after its end) |
| `place.in-format` | a malformed line, an unknown key or kind, an object named twice |
| `place.in-file` | the file cannot be read |

Objects of the file that the program does not have are holes. Two
lowerings of one program that share a file put their common objects at the
same addresses, so their queries agree on `obj.<name>`
(`utils/cover-diff.py`, [Pass validation](../agents/gates.md#pass-validation)).
Either option needs `--lower`, and a module with one program
(`place.file-programs`).

`--place-slots=aligned` (`slots=aligned`, the default) computes the
placement; `--place-slots=none` (`slots=none`) the packed one, SeaHorn's
(the example above), with a redzone after every object. Aligned: each object other than null owns the slot `[base, base + 2^s)`,
s the least exponent with 2^s >= room + redzone, at least 1 (with the
default redzone of 1 unit: 2^s > max(room, 1), the one-past-the-end address
is in the slot), base a multiple of max(2^s, align).

Every object is followed by its redzone, `--place-redzone` units (default
and least 1) that hold no other object: the one-past-the-end address of an
object is never the address of another object or in it, a postcondition
placement checks (`sea-place-static.postcondition`). The address check of
`--ptr-meta-addr=check` needs it: without it, the bytes of a pointer one
past the end of one object could be the address of the next one, and that
object's metadata would pass the check. The redzone is part of the space
an object takes, in both placements, so the largest object that fits
shrinks by it. A file written before the redzone under
`--place-slots=none` (objects packed end to end) is refused by
`--place-in` now (`place.in-redzone`); write it again. The order and the
windows stay: functions, globals and heap upwards from 0x08048000, stack
downwards from 0xC0000000 within 9 MiB, the compact layout upwards from 1.
A stack object that does not fit its window is the error
`place.out-of-space`, which names the window and the bytes the stack
objects request; the heap has room for large objects (`sea.malloc`).
A symbolic size takes its room. If a slot does not fit, every object is
placed without slots (warning `place.slots-fallback`, `place.slots:
fallback`). The file format does not change; a file written under slots is
read like any other. Nothing downstream reads the mode: a consumer that
needs alignment reads it from the bases.

Verdicts can differ between the two placements only for programs whose
result depends on address bits above the objects' minimum alignment, that
is, on one particular layout; such programs are layout-dependent under the
packed placement too. With a base aligned to at least the object's
alignment a, the address bits below log2(a) come only from the offset in
both placements: flags kept in low bits and alignment tests up to a behave
the same. The bits above are constants in both: the packed placement sets
them by placing objects one after the other, slots set them otherwise.
Both placements stay below 2^32, so high-bit tests (user vs kernel
addresses) do not change; a program that relies on such a split must
model it. An out-of-bounds access is the other case: it can land in the
next object under the packed placement and in the padding of its own slot
under slots (`test/VC/place-slots-oob.mlir`). Under `--seam` such an
access breaks A-INB (and with it A-SEP), the premises the answer rests on;
the A-INB check (`--check-inb`) finds it.

`--place-slots=aligned` with `--place-in` is an error (the file gives the
bases; `place.slots-place-in` in the pass), and so is `--place-slots` on a
program that is placed already (`vc.place-slots-placed`).

## JSONL

`--format=jsonl` prints every stdout line as one JSON object:

```json
{"kind":"<kind>", "<field>": "<value>", "text":"<the text line or lines>"}
```

`text` is the text rendering, so `jq -r .text` gives back the text output.
Integers are JSON numbers below $2^{53}$ and decimal strings above;
addresses (`base`, `addr`) are numbers too. Field order is stable.
Diagnostics stay on stderr as text. `--agent` prints its guide as text
whatever the format.

```console
$ sea-vc double-bad.mlir --format=jsonl | jq -c 'select(.kind=="nondet" or .kind=="replay")'
{"kind":"nondet","site":0,"callee":"nondet_u32","width":32,"value":10,"text":"nondet: site=0 callee=nondet_u32 width=32 value=10"}
{"kind":"replay","status":"assert-failed","at":"double-bad.mlir:8:9","loc":"loc(\"double-bad.mlir\":9:3)","op":"double-bad.mlir:9:3","text":"replay: assert-failed\nreplay: assert-at: double-bad.mlir:8:9\nat: loc(\"double-bad.mlir\":9:3)\nreplay: assert-op: double-bad.mlir:9:3"}
```

The record kinds of `sea-vc`:

| kind | fields |
|---|---|
| `stat` | `key`, `value` (a number when the text is one), and one field per `k=v` of the line: every `key: value [k=v ...]` line that has no kind of its own (`vc-time`, `seam.*`, `vc.ackermann-*`, `seam.premises: value=assumed accesses= conditions=`, `seam.out-of-object: accesses= object= ...`, `seam-check: firings= ...`, `vc.ptr-companion: loads= ...`); a field named `kind`, `text` or `value` twice gets a `_` suffix; `BRUNCH_STAT` lines have `"brunch": true` |
| `line` | `text` only: a line not of the form `key: ...` |
| `program` | `name` |
| `object` | `id` (the segment name, `<seg>`), `symbol` (the query constant, `obj.<id>`: the text's `name=`), `order`, `objkind`, `base`, `size`, `align` |
| `result` | `value` (`sat`\|`unsat`\|`unknown`\|`none`), [`reason`] (`unknown` only: `replay-impossible`, a `sat` whose model the interpreter cannot run; the text line stays `result: unknown`) |
| `nondet` | `site`, [`ctx`] (a string, `[3,0]`), `callee`, `width`, `value` |
| `memread` | `site`, [`ctx`], `addr`, `width`, `value`, [`obj`, `off`] (the object id and the cell's offset in it; text `obj=&<obj>[<off>]`) |
| `replay` | `status`, [`at`, `at_inlined`, `at_name`] (assert-at), [`loc`] (`at:`), [`op`, `op_inlined`, `op_name`] (assert-op), [`path`] (an array, most recent first), [`path_inlined`], [`message`]; one record for the `replay:` / `at:` / `message:` lines (its `text` has several lines) |
| `validate` | `checked`, `mismatches`, `dontcare` |
| `premise` | `status` (`failed`), `name`, [`size`, `room`] (`null`: not found), `at`, [`at_inlined`, `at_name`] (`premise.failed`), [`part`] (`--check-inb`) |
| `reach` | `id`, `status`, `op`, [`via`, `by`] (decided by a run), [`reason`], [`replay`], [`inb`], [`mismatches`], [`witness`], `time`, [`at`, `at_inlined`, `at_name`], [`site`, [`of`], [`cond`, `next`]] (`--reach`; `reach.config`, `reach.summary` and `reach.runs` are `stat` records) |
| `reach.program` | `id`, `op`, `file`, [`at`, `at_inlined`, `at_name`], [`site`], [`of`] (`--reach-programs`; `reach.programs` is a `stat` record) |
| `mismatch` | `def` (`<op> <loc>`), `type`, `interp`, `model` (`null`: none), [`obj`, `off`] (an address: the object it points into) |
| `no-clobber-violated` | `loc` (the `file:line:col` of a load or a memmove) |
| `ptrint` | `status` (`violated` or `unstored`), `at`, `addr`, [`obj`, `off`], `bits`, [`stored`] |
| `ptrint-replay` | `loads`, `holds`, `violated`, `unstored` |
| `replay-original` | `status`, `at`, `match`, `nondets`, `cells`, `defaulted`, `unmapped`, [`box_all_false`], [`earlier_version_loads`], [`earlier_version_memmoves`], [`earlier_version_is_modified`], [`assert_ctx`], [`expected`, `got`, `message`] (not a match); skipped: `status` `skipped`, `reason`; one record for the `replay.original:` lines (`--replay-original`) |
| `smt2` | the query in `text` (`--smt2`: its header, the query, its `; sea.block-ids` lines); the statistics follow as records on stdout (text mode: stderr) |
| `split-part-start` | `part` (`--split*`: the part's own records follow) |
| `split-part` | `part`, `choice`, `result`, `vc_time`, `solve_time`, `dag`, `alias_open`, `alias_open_pairs`, `alias_open_memop`, `rows`, `ack_reads`, `ack_pairs`, `ack_constraints`, `check` |
| `split-verdict` | `result`, `parts`, `unsat`, `sat`, `unknown`, `none`, `hardest_part`, `hardest_solve_time`, `check_unknown`, `check` (`on`\|`off`), `leaf_structural`, [`stopped`] |
| `split-candidate` | `name`, `loc`, `leaves`, `open_aliases` (`--split-auto`) |
| `arith-total` | `ops`, `attributed`, `unattributed`, `locations`, `shared` (`--arith-stats`) |
| `arith-op` | `op`, `width`, `operands`, `count`, `unattributed`, [`conds`, `conds_max`] |
| `arith-loc` | `op`, `width`, `operands`, `count`, [`conds_max`], `loc`, [`loc_inlined`], [`loc_name`] (`--arith-stats`) |
| `split-candidates` | `open_aliases`, `leaves_candidates`, `bool_candidates`, `bool_listed`, `bool_dropped`, `bool_values`, `reads`, `same_object_open`, `memop_open`, `vc_time` (`--split-candidates`) |
| `split-leaves-candidate` | `name`, `loc`, `leaves`, `unknown_leaves`, `open_aliases`, `direct`, `own`, `reads` |
| `split-bool-candidate` | `name`, `loc`, `target` (`value`\|`guard`), `open_aliases`, `addrs`, `reads`, `cond_reads`, `covers`, `same` (names, comma-separated; `-` for none) |
| `split-assumed-candidate` | `name`, `loc`, `assumed`, `branches`, `selects` |
| `split-arith-candidates` | `arith_nodes`, `int_values`, `candidates`, `listed`, `dropped` |
| `split-arith-candidate` | `name`, `loc`, `target` (`int`\|`value`\|`guard`), `arith`, `mul`, `div`, `direct`, `feeds`, `cases`, `same` |
| `ite-values` | `value_kind` (the text's `kind=`), `values`, `over_guards`, `sites`, `listed`, `dropped`, `leaves_max`, `capped` |
| `ite-site` | `value_kind`, `values`, `leaves`, `conds`, `guard_atoms`, `capped`, `name`, `loc` |
| `ite-loads` | `loads`, `dynamic`, `ite`, `ite_index`, `from_bits`, `symbolic`, `sites`, `listed`, `dropped` |
| `ite-load-site` | `addr_kind` (the text's `kind=`), `loads`, `loc` |
| `hint` | `topic` (`split`), `open_aliases`, [`ackermann_constraints`] (only with `open_aliases` 0), `option` (`--split-candidates`) |
| `check-inb` | (--check-inb) checks, static, left, zero\_length |
| `check-inb.solver` | solver, reason (default \| --solver \| --z3-\<option\> \| no yices in this build), ro\_arrays (uf \| array), ro\_arrays\_reason (default \| --ro-arrays \| --z3-logic) |
| `check-inb.split` | folded (checks the optimize stages removed before the split), parts, trivial (folded to true in their own optimize: not run), to\_solve |
| `check-inb.ptr-meta` | addr (off \| check), checked, unchecked, aligned\_ptr\_writes, \[root, int\_writes, partial\_ptr\_writes, intact, unwritten\_loads\] (--ptr-meta-addr=check, or unchecked queries with --ptr-meta-root=zero) |
| `check-inb-dir` | path (a kept job directory: --check-inb-dir, --check-inb-keep, --vcgen-only) |
| `check-inb.manifest` | path, parts (--check-inb --vcgen-only: the parts and manifest.json written, none run; result: none) |
| `check-inb.part` | part, id, at, result, status, time, \[solve\_time\], \[fail\_at\], \[error\] (a failed part: its error kind, `-` without one); one per part, as it ends |
| `check-inb.part-error` | part, message (a failed part's first error line) |
| `check-inb.parts` | total, unsat, sat, unknown, other, skipped, premise, median\_time, max\_time, solve\_time (summed over the parts), time |
| `check-inb.part-diags` | one field per diagnostic kind of the parts' stderr: the number of parts that reported it |
| `check-inb.discharges` | premises (`a-inb a-sep a-null[ a-nowrap]` or `none`; a-nowrap only when every object is below 2^(w-1) units), under (the assumptions the result rests on: the parts' assume.\* names in effect but the discharged premises, addr0-is-null (the job's placement), the job's \*-assume warning kinds, memhavoc-null-noop when a check passed for null or a memhavoc was guarded for it, ptr-meta-intact / ptr-int-copy-inb when a check rests on the loaded pointer metadata; comma-separated, or `none`) |
| `terms` | (--terms) the query as a term file in text; the statistics follow as records on stdout (text mode: stderr) |
| `unroll-cuts` | (--unroll-check-cuts) status (unreachable, reached, unknown, error), cuts, reached, \[folded\] (--reach: cuts erased with their dead blocks, no target; unreachable), \[incomplete\] (unknown, error: a later round stopped the check); after the unroll-bound-reached records; the jobs' ledger lines before them (the last round's; none under --reach): stat records, key unroll-cuts.\<key\> (text unroll-cuts.\<line\>) |
| `unroll-bound-reached` | head, ctx (a reachable cut; one per cut) |
| `summary-cex` | value (unconfirmed), loops (--summarize-loops: a confirmed sat of a summarized program; then result: unknown, status 10) |
| `print` | path (scope.tag\[.leaf\|\[i\]\]), \[scope\], \[at\], \[at\_inlined\], \[at\_name\], \[depth\] (tree), and the value: type (iN\|ptr\|addr), integers fmt + value (signed for fmt s), pointers obj + off \[+ state end\|oob\|freed\], addresses addr \[+ obj/off with provenance, else near/near\_off for a `~obj[off]` hint\], repr (the value's text: `100 : si64`, `&heap.3[0]`); error (dangling\|stale\|pointer-bytes\|not-a-pointer) + ref, unknown (`?`), default (model default) when they apply ([Counterexample notation](print.md), [Counterexamples](../agents/sea-vc/replay.md)) |
| `print.mem` | (hexdump header) path, obj + lo + hi (or addr\_lo/addr\_hi without provenance), bytes (hex, 00 where unknown), unknown / default: \[\[lo,hi),...\] byte ranges, repr |
| `print.mem.row` | path, row (one hexdump row as text) |
| `print.scope` | (--print=tree) path, tag, depth |
| `print.object` | id, objkind, size, \[label\], \[at\], \[at\_inlined\], \[at\_name\], \[base\], \[freed\] |
| `print.note` | message |
| `print.truncated` | count |

An object has the same id in every record: its print name (`stack.1`,
`heap.3`, `global.g`) in `object.id`, `print.object.id`, and `obj` of
`print`, `print.mem`, `memread`, `mismatch` and `ptrint`. Join records on
it. The `*_inlined` fields are arrays of `file:line:col` strings, the
entry function's call last; `path_inlined` is parallel to `path`, with
`[]` for an entry that was not inlined. Each location field is present
only when it applies. An `i1` printed with `fmt` `auto` has a JSON
boolean as its `value`.

`sea-run` has `program`, `nondet` and `memread` (with `origin`; a cell of
an abstract memory has `obj` and `off` instead of `addr`), `value` (with
`--trace`), `status` (one record for the `status:`, `at:`, `assert-*`,
`reached:`, `message:` and `deferred:` lines, with the location fields of
`replay`; `reached` and `reached_at` for a `memory-error`, `deferred`,
`deferred_kind` and `deferred_at` for a run that went past a violation),
`stat` (for `steps`), `reach` (with `--reach-targets`: `id`, `status`
`reached` or `not-reached`, `op`, [`by`], [`witness`], [`at`,
`at_inlined`, `at_name`]), and the print kinds.

## BRUNCH statistics

`--brunch-stats` adds `BRUNCH_STAT <key> <value>` lines for tools that
collect results into tables: the result, the times, the exit status, the
in-bounds assumption, the `--ack-relax` outcome (`vc.ack-relax-stop`,
`-rounds`, `-kept`, `-conflicts`), with `--solver=arena` `arena.checks`,
`arena.rewrite-time`, `arena.solve-time`, `arena.nodes-before` and
`arena.nodes-after`, and with `--seam-stats` every SeaM counter. The
other output is unchanged. The benchmark harness runs with it.

## Exit codes

| status | `sea-vc` |
|---|---|
| 0 | `unsat` (with `vc.goal-constant: true`, decided before the solver: folds or no reachable assertion), or `sat` confirmed by replay: the replayed run fails an assertion; with `--ptr-companion=check`, a split pointer load fails its A-PTRINT guard (`seam.ptrint-violated` or `seam.ptrint-unstored`) |
| 1 | error: bad input, not in BMC form, unsupported operation, replay impossible (a `sat` of a program with a memory update without `inplace`, which the interpreter cannot run: error `vc.replay-impossible`, `result: unknown`, jsonl `reason` `replay-impossible`; the warning `vc.update-not-inplace` names such updates on every run, whatever the verdict) |
| 2 | `sat`, but the replay disagrees with the model (a value differs, or the run shows no failure of the property: `vc.replay-no-failure`): a bug, or a load of an earlier memory version whose cell was overwritten (counted as `interp.earlier-version-loads`). Also the model of the Ackermann lowering not a function on an array (`vc.ackermann-inconsistent`), except under `--ack-own` or `--ack-arm` when every such pair is one the ownership drop (or ARM's premise classes: across bases, size 0) dropped and the replay fails the assertion with no mismatch: then 0 with the warning `vc.ack-own-collision-excused` |
| 3 | `unknown`, including a timeout or a memory limit |
| 4 | with `--seam`: a `sat` whose replay leaves an object; the in-bounds assumption does not hold, the answer is inconclusive, and the program has a memory-safety error. With `--replay-original`: the original program's run makes a memory-safety violation and does not fail the same assertion. With `--symbolic-size=assert`: the replayed run fails a premise assert (`premise.failed`), not the property; inconclusive (decided before `--replay-original`: the input program has no premise assert). With `--ack-stride`: a `sat` whose model puts two executed reads whose constraint the stride rule dropped at one index, and whose replay fails and breaks a GEP promise at an access (`vc.ack-stride-promise-broken`): the answer is that run; it takes precedence over 2 (a mismatch the Mem-SSA no-clobber claim explains, `replay: no-clobber-violated`, is printed too) and, as for the in-bounds case, can hide a bug on that run |
| 5 | with `--seam-check`: an invalid rewrite (a bug), or a premise-false firing (a SeaM premise false on every execution: a bug, an access out of its object, or a firing on a dead path); do not trust the verdict. It takes precedence over 0, 2, 3 and 4, not over 1 |
| 6 | with `--replay-original`: `sat` confirmed on the lowered program, but the original program on the same inputs does not fail the same assertion: the lowering changed what the program does (a bug in a pass, or a program whose behavior depends on where placement puts its objects) |
| 8 | `--max-nodes` or `--max-rss` exceeded in encoding or solving: `result: unknown` and `budget: hit` with the census; also in a split or `--reach` run. Not an answer of the solver (never printed after its `sat` / `unsat`) and not the `unknown` 3 of a timeout or memory limit |
| 9 | with `--unroll-check-cuts`: the query (with `--check-inb`: every part) is unsat within the unroll bound, and some cut is reachable (`unroll-bound-reached:`, one per cut): the bound was reached, `result: unknown`, not unsafe. The cut query's status 3 is 3 when no cut was reached before it, else 9 with `incomplete=unknown`; its other failures are the run's status in any round. With `--reach`: some cut target is reachable; 9 over reach's 0 and 3, not over 1, 2 or 4 |
| 10 | a `sat` of a summarized program (`--summarize-loops`, or a program `sea-summarize-loops` made), confirmed by replay on it, that is no run of the original (`summary-cex: unconfirmed`, `result: unknown`): the summary is wrong or too weak, or the program is unsafe; confirm by unrolling |

With `--reach` the status is not a verdict: 0 when every target is
decided and every reachable one replays to it; 3 when some target is
`unknown`; 4 when a replay stops at a memory-safety violation before its
target; 2 for a replay that disagrees with the model; 1 for an error; 8 when a
budget stops the run (before the reach summary). Each
takes precedence over the ones before it in this list. With
`--unroll-check-cuts`, a reachable cut target makes 0 or 3 status 9.

| tool | exit codes |
|---|---|
| `sea-run` | 0: the run ended, with any status but `error` or `memory-error`; 4: `memory-error` (with `--defer-memory-errors`: a memory-safety violation on a run that reached the end or a failing assertion; like `sea-vc`'s 4 (A-INB), plus double free and bad free); 1: error (bad input, a missing input value, an unsupported operation). `--fuzz`: 0 when the trials ran, assertion failures included; 4 when they found a memory-safety finding (`fuzz.memory-safety`, with `--defer-memory-errors`); 1 on a bad option or corpus file, or a failure that does not replay |
| `sea-opt` | 0: ok; 1: a parse, verifier or pass failure |
| `sea-seam-export` | 0: exported; 1: error, nothing on stdout; 3: exported, but some rule firings cannot be expressed |
| `sea-reduce-test test` | 1: interesting; 0: not interesting |
