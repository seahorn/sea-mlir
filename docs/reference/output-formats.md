# Output formats and exit codes

## Text

`sea-vc` and `sea-run` print `key: value [k=v ...]` lines on stdout, one
fact per line, in a stable order. The position of an inlined op is
followed by ` inlined-at=` and its call sites
([below](#where-a-counterexample-fails)); on a list of positions
(`assert-path`, `split-asserts.assumed`) each `inlined-at=` belongs to the
position before it. Diagnostics go to stderr as
`Warning: <message> [kind]` and `Error: <message> [kind]`, where `kind` is
a short stable tag. The diagnostics of a job that sea-vc runs and relays
(the cut query of `--unroll-check-cuts`) carry the job's prefix,
`[unroll-cuts.<kind>]`, so that they are not taken for the run's own. With
`--smt2`, the query goes to stdout and the statistics to stderr. Under
`--format=jsonl` the diagnostics are records on stdout
([Diagnostics](#diagnostics)).

The main lines of `sea-vc`:

| line | meaning |
|---|---|
| `tool.version: sea-mlir <x.y.z> (<git describe>)` | the first line of every run (with `--smt2` on stderr); `--version` prints `sea-vc (sea-mlir <x.y.z> (<git describe>))` instead, then the LLVM/MLIR, build and solver versions |
| `vc.config: <path>` | `--config`: each profile loaded, in order, right after `tool.version` (with `--smt2` on stderr) |
| `covers: ignored=<n>` | the input has n `sea.cover` goals and the run does not ask about them (no `--reach` with the kind `covers`): sea-vc erased them before any pass; a cover changes no verdict ([Reach](#reach)) |
| `link: files=<n> funcs=<m>` | `--link`: the side files linked into the input and the sea.func macros they added ([PureFunctions.md](../design/PureFunctions.md), section 4) |
| `lemmas: count=<n> applies=<k> [axioms=<a> instances=<i> scope=module]` | the input has lemmas: the lemmas whose obligations this run checks with the program, and the applications in the input's programs ([Lemmas.md](../design/Lemmas.md)); with axioms (counted in `count`, no obligation) their number and their applications, counted over the whole module (`scope=module`, as for `uf.instances:`; `assume.uf-axiom:` and `uf.axiom:` count per program, `scope=program`) ([Lemmas.md](../design/Lemmas.md#axioms)) |
| `program: @<name>` | the program checked |
| `vc.ptr-mode: opaque|address` | the pointer model |
| `object: name=obj.<id> order= kind= base= size= align=` | `--seam`: a placed object of the base registry, in allocation order (`order`); `obj.<id>` is its constant in the query |
| `vc-time: <s>` | generating the VC: the encoding (with `--seam` the SeaM rewriting of every load and store) and building the query (with `--smt2` on stderr) |
| `vc.ackermann-constraints: <n>` | consistency constraints added for read-only arrays |
| `vc.ro-arrays: uf=<n> kept-array=<n> reads=<n>\|off-ackermann` | `--ro-arrays=uf`: read-only arrays given to the solver as uninterpreted functions, arrays kept (used other than by select), distinct reads; `off-ackermann`: the eager lowering ran ([Ackermann.md](../design/Ackermann.md#read-only-arrays-as-functions-ro-arraysuf)) |
| `vc.ack-relax-stop: unsat\|consistent\|unknown\|rounds\|timeout` | `--ack-relax`, after the rounds: how they ended (`unsat`, `unknown`: the last round's answer; `consistent`: a `sat` whose model breaks no omitted constraint, a candidate; `rounds`: the bound was reached and the whole query was solved, warning `vc.ack-relax-fallback`; `timeout`: `--timeout` bounds the whole loop and is gone, `result: unknown`, `solve-timeout: true`); then `vc.ack-relax-rounds`, `vc.ack-relax-kept` (constraints given to the last relaxed solve), one `vc.ack-relax-round: <i>\|fallback kept= result= broken= [unevaluated=] [conflicts= rlimit=] [engine=] time=` per solve, and `vc.ack-relax-conflicts` (z3, summed). `--ack-relax-mode=incremental` adds `vc.ack-relax-mode: incremental`, `vc.ack-relax-time` (the rounds, the fallback and the assertions) and, on z3, `engine=tactic\|smt\|sat\|incremental` per round (the z3 solver of the check, inferred from its statistics keys; conflicts and rlimit are the check's share of z3's running counts). `vc.ack-relax: all\|off-no-ackermann` and `vc.ack-relax-candidates` come with the other `vc.*` counters ([Ackermann.md](../design/Ackermann.md#lazy-constraints-ack-relax)) |
| `assume.a-sep: seam=<n>`, `assume.a-null: seam=<n>`, `assume.a-nowrap: seam=<n>` | `--seam` with the premises: the SeaM rewrites that rest on each pointer premise; 0: the answer does not use it. A-SEP: no cell is accessed through two different objects in one execution; A-NULL: no access of positive width through an object of size 0, such as null; A-NOWRAP: no access address base + offset wraps. A bounds check of the program (A-INB) discharges all three. `assume.a-sep:` may also carry `drop-fresh-memhavoc=<m>` (its own row below; without `--seam` or with `--seam-premises=0` the only field) |
| `seam.premises: assumed accesses=<n> conditions=<m>` | `--seam`: the premises were on for `n` program accesses; `m` of them have an in-bounds condition that is not constant (what a bounds check would check) |
| `seam.premises: off [(fallback: <reason>[; <reason>])] [(lowering: drop-fresh-memhavoc=<n> rests on A-SEP)]` | `--seam` without the premises: the VC runs without them; `fallback`: why the run was made again, each retry before it in order: `an access leaves its object` (`--seam-out-of-object=fallback` dropped the premises after a static out-of-object access; warning `vc.seam-fallback-conditional`), `the model breaks a GEP promise` (`--reach`: without the stride rule, warning `vc.ack-stride-reach-retry`), `sat under A-PTRINT` (with the exact companion, warning `vc.ptrint-sat`); `lowering`: the memhavocs the lowering dropped still rest on A-SEP |
| `seam.out-of-object: accesses=<n> object=<a> shared=<s> unknown=<u> null=<z> gap=<g>` | `--seam`, `n` > 0 (warning `vc.seam-out-of-object`): `n` accesses leave their object on every address alternative, classified pairwise by where they land in the placement. `object`: in another object (A-SEP may break if one executes through that alternative and the cell is also accessed through the other object); `shared`: a gap cell that an out-of-object access, or an address alternative of another access outside its object, also reaches through another provenance, one of the two a write (A-SEP may break if both execute through the alternatives that meet); `unknown`: a symbolic offset or length, or a gap cell such an access may reach; `null`: in an object of size 0 (A-NULL breaks if one executes through that alternative); `gap`: no other out-of-object access or address alternative the check sees reaches the cell through another provenance (best effort, not a proof that A-SEP holds). The premises stay. Whatever its class, an access with an address alternative in an object of size 0 also breaks A-NULL, and one whose address wraps (base plus signed offset outside the address space) A-NOWRAP, if it executes through that alternative; the warning names both. An `unsat` holds for the executions that reach none of the `object` / `shared` / `unknown` / `null` ones and none the warning names for A-NULL or A-NOWRAP; `--seam-out-of-object=fallback` runs again without the premises. `seam.out-of-object-at:` names the first 8 (`with=`: the other access of a shared pair) |
| `assume.memset-bound: count=<n> bound=<K>` | `n` > 0: `--lower` without `--seam` expanded `n` symbolic-length memsets / memmoves with `assume(len <= K)` (`K`: the largest bound); counted where `sea-expand-memset` made them (the program attribute `sea.memset_bound`; a program lowered by an older sea-mlir, read by `sea-vc` without `--lower`, marks each assume with its `K` instead, and those count too), so it may include bounds the answer no longer needs (a later fold proved one redundant, or the lowering erased its memset). An `unsat` holds only for lengths up to `K`. With `--smt2` on stderr |
| `assume.symbolic-size-bound: allocs=<n> room=<r>` | `n` > 0: `--lower` of an abstract program: `n` allocations of non-constant size got `r` units of room each (`--max-symbolic-size`, default 4096) and `assume(size <= r)` (`--symbolic-size=assume`, the default; warning `place.symbolic-size-assume`); `n` is counted at placement (the program attribute `sea.symbolic_size_bound`), so it may include bounds the answer no longer needs (a later fold proved one redundant, or the lowering erased its allocation). An `unsat` holds only for sizes up to `r`. Not with `--symbolic-size=assert`, which asserts the bound instead and records nothing |
| `place.slots: none\|aligned\|fallback\|file` | `--lower` of an abstract program: the placement's rule (`--place-slots`; `fallback`: the aligned slots did not fit, warning `place.slots-fallback`; `file`: `--place-in`) |
| `place.objects: <n>`, `place.slot-bits-max: <s>`, `place.span-up: <bytes>`, `place.span-stack: <bytes>`, `place.over-aligned: <n>` | the placed objects except null; the largest slot exponent, s = bitwidth(max(room, 1)); the bytes from the lowest base to the highest end (base + max(room, 1)) of the objects other than stack ones (the upward window) and of the stack objects (the stack window; 0: none); the objects whose base is a multiple of a power of two larger than their align, read from the bases. `place.over-aligned` is not 0 under `--place-slots=none` either (0x08048000 is a multiple of 2^15): compare two runs, not the number alone (where to look when a verdict differs between placements, [Placement files](#placement-files)). These numeric lines are BRUNCH_STAT `place.<key>`; `place.slots` is not |
| `solve-time: <s>` | the solver's check; not with `--smt2` |
| `solver.z3-tactic: <t>`, `solver.z3-logic: <logic>`, `solver.z3-param: <key=value>` | z3 only: `--z3-tactic` when not the default, `--z3-logic` when given, one `solver.z3-param` per `--z3-param` value, in order |
| `smt.z3-max-memory-mb: <n> aig-max-memory=<m>` | z3 and `--solver=arena` (its z3 solve), after the check of the verdict: z3's peak allocation in this process in MB (its statistic `max memory`), and the limit of the steps after bit-blasting in z3's QF_BV tactic (`tactic.qfbv.aig.max_memory`, `--z3-aig-max-memory`). The peak counts every earlier query of the process. A check whose z3 tactic ran its SAT engine (as the QF_BV tactic does), with the peak at or above the limit, is warning `smt.aig-limit-exceeded`: the steps may have been skipped. A skip on a non-incremental check always warns (an incremental check that z3 hands back to its tactic when the incremental solver gives up is not noted); a warning can be a false alarm (the peak came after the steps, or from an earlier query: the guard reads the allocation after bit-blasting, the peak bounds it). To check: `--z3-param=verbose=10` prints no `(aig` line after `(bit-blast` when the steps were skipped |
| `arena.config: effort=full\|fast drop-defs=0\|1 tactic=<t>` | `--solver=arena`, after the solve or the reach targets: the rewrite's effort (`--arena-effort`), drop-def, and the tactic of the last solve as given (`aig`, `postblast`, `bitblast`, `default`, an expression; `none` when no solve ran) |
| `arena.checks: <n>`, `arena.rewrite-time: <s>`, `arena.solve-time: <s>`, `arena.nodes-before: <n>`, `arena.nodes-after: <n>` | `--solver=arena`, after the solve or the reach targets: sums over the run's arena checks. rewrite-time: import, rewrite and export; solve-time: z3's check; nodes: the cones at import and after the rewrite. BRUNCH_STAT `arena.<key>` of each |
| `arena.rewrite: rewrites=<n> solve-eqs-fired=<n> dropped=<n> rewrite-timeouts=<n> bv-check-time=<s>` | `--solver=arena`: the rewrites done, solve-eqs firings, definitions dropped (`--arena-drop-defs`), rewrites that took the whole `--timeout`, and the time of the check of the bit-vector layer before the import |
| `solver-answer: sat\|unsat\|unknown` | the solver's answer, right after its check; not the verdict (a `sat` is settled by the replay) |
| `result: sat|unsat|unknown|none` | the verdict, one line per run that reached a solver: `sat` or `unsat` only with exit status 0 and a confirmed answer (a `sat` after its replay confirms it); every other ending prints `unknown`, and the error lines and the status say why. `none`: no verdict (`--vcgen-only`, `--split-candidates`, `--check-inb --vcgen-only`); `--reach` prints none |
| `solve-timeout: true`, `mem-limit: hit` | why the result is `unknown`: `--timeout` expired, or `--mem-limit` was hit. A solve stopped at a limit, `--timeout` or the solver's own (z3's resource limit, `--z3-param=rlimit=<n>`), is also warning `vc.solve-timeout` (instead of `vc.unknown`), once per solve: the backend and the limit, then the query's `dag-size` (as `--dag-stats`) and its mul / div / rem by operand kind with their widths (`nonconst` / `ite-sym` / `ite-num` / `numeral`, the census of `--arith-stats`, taken after the solve), then `try:` lines: `--agent=slow`; `--config=nla` with a `nonconst` operation under z3 without int-blasting; `--agent=split` with an `ite-*` one; `--ackermannize=off` when the Ackermann lowering is on. A part of `--check-inb` / `--split-asserts` counts it in `*.part-diags`. The limit is RLIMIT_AS (address space, not resident memory), so it can hit before the resident size reaches it: z3's memory-out; an allocation that fails (operator new: the VC, Bitwuzla's C++; LLVM containers: LLVM's bad-alloc handler; an unchecked `malloc` that faults, `mem-limit-fault:`) prints `result: unknown` and `mem-limit: hit` and exits 3; Bitwuzla: an unknown within the time under `--mem-limit`; Yices: its out-of-memory callback, `mem-limit-solver: yices` (without `--mem-limit` Yices exits on its own, status 16, "Out of memory"). These lines go where the statistics go: to stderr with `--smt2` and `--terms`, where stdout is the query (then empty or cut short). With `--vcgen-only` they are on stdout as usual, `result: unknown` too, though that run asks no solver: the limit ended it with status 3. Not detected: GMP aborts on a failed allocation (Yices, z3 and Bitwuzla use it) |
| `mem-limit-phase: <phase> [run=<n>]` | after `mem-limit: hit`: the phase that was running (the last `vc.phase` start; `none`: before the first phase, while reading the input; `solve` for the solver's own limit; `check-inb` / `split-asserts`: the job's own work in its process, the instrumentation and the split into parts, while a part's hit is its own `unknown` part) |
| `mem-limit-progress: time= blocks= blocks-total= ops= ops-total= nodes-made= [rss-mb= vm-mb=] peak-rss-mb= [slowest-op= slowest-op-time= slowest-op-at=] [biggest-op= biggest-op-nodes= biggest-op-at=]` | after a hit in `encode`: the counters of its last progress tick (the fields of the `vc.phase progress` event, [Logging](logging.md); every `--progress-interval` seconds, so up to that old); absent before the first tick |
| `mem-limit-fault: SIGSEGV` | after a hit: it was a fault, not a failed allocation that was caught: a SIGSEGV raised by the kernel (`si_code` > 0; not `kill` / `raise`) counts as the memory limit when (1) an `mmap` of 1 MiB fails with ENOMEM at the fault, or (2) the fault address is below 64 KiB (a write through a null `malloc` result plus a small offset) and the address space left, the `RLIMIT_AS` set less the process's size (`/proc/self/statm`), is below max(64 MiB, 5% of the limit). The sizes are not tuned. Causes: a `malloc` that returned null where its caller does not check (MLIR's own IR allocation writes through it), a stack that could not grow. Any other fault is a crash, with LLVM's crash report. Known misses and false hits: a real null-pointer bug that faults near the limit (rule 2) is reported as the memory limit, the `mem-limit-fault:` line showing it; a fault far from null after a failed allocation of more than 1 MiB is a crash; an `mmap` failing with ENOMEM for `vm.max_map_count` (too many mappings), not address space, also counts by rule 1 |
| `mem-limit-solver: yices` | after a hit: Yices ran out of memory (its out-of-memory callback, `yices_set_out_of_mem_callback`, registered under `--mem-limit`); Yices may be left corrupted, so the run ends there |
| `mem-limit-op: <op> ops=<n> at=<where>` | after a hit in `encode`: the operation being encoded (the `n`-th in encoding order) and its first source position (`file:line:col`), else location name, else `-` (bytes other than printable ASCII, `"`, `\` and space shown as `?`) |
| `budget: hit resource=nodes\|rss limit=<n> nodes-live=<n> nodes-made=<n> [rss-mb= vm-mb=] [peak-rss-mb=] phase=<p> [run=<n>] time=<s> [rw-cache=<n> rule-calls=<n>]` | after `result: unknown`: `--max-nodes` (live hash-consed Expr nodes) or `--max-rss` (MiB) was exceeded in encoding or solving, never after the solver's `sat` / `unsat` (exit status 8, error `vc.node-budget` / `vc.rss-budget`); the memory fields when the system reports them; `rw-cache`: entries of the rewriter's cache. The census of that moment follows ([Logging](logging.md), `vc.mem`) |
| `budget.op-in-progress: <op> nodes=<n> at=<where>` | a hit in `encode`: the operation being encoded and the terms it made so far |
| `budget.op: <operator> live=<n>` | the operators with the most live nodes (`--mem-top` of them, largest first) |
| `budget.rule: <rule> fired=<n> recent=<n>` | the rewrite rules by firings (`recent`: since the last `vc.mem` beat) |
| `budget.site: <op> nodes=<n> at=<where>` | the operations of `encode` that made the most nodes (SeaM's rewriting of their loads and stores included; the op in progress counted so far); then, with `--seam-stats`, the `seam.*` counters, and with `--brunch-stats` `BRUNCH_STAT` result unknown, `budget nodes\|rss` and status 8 |
| `hint: split: open-aliases=<n>[ ackermann-constraints=<m>]; rerun with --split-candidates ...` | an `unknown` of a `--seam` run (not a split) whose normalized query has $n > 0$ open alias questions, or none and $m > 0$ constraints of the Ackermann lowering (then shown): where to look next |
| `ite.values: kind=mem\|addr\|int values= over-guards= sites= listed= dropped= leaves-max= capped=` | `--ite-stats`, after the run's first encoding, before any solver (on stderr under `--smt2` in text; with or without `--vcgen-only` and `--seam`; not with a split): values of the kind whose term (as encoded) is an ite tree (`addr`: or `ptr-from-bits` of one). `mem`: memory values; `addr`: addresses; `int`: integers in the backward slice of an operand of mul / udiv / sdiv / urem / srem / umulo / smulo / sdivo, through integer and i1 ops and block arguments, not through memory; `over-guards`: values with a block guard among the atoms of their conditions; `sites`: distinct locations; `capped`: values whose leaf, condition or guard set reached the cap (256) |
| `ite.site: kind= values= leaves= conds= guard-atoms= capped= name= loc=` | `--ite-stats`: per location of a kind (most leaves first; at most `--ite-stats-max`, 40, 0: all): the most distinct leaves, distinct ite conditions and block guards among the conditions' atoms over its values; `name`: the first value (a `--split-leaves` selector); a block argument without a position has its block's first op's |
| `ite.loads: loads= dynamic= ite= ite-index= from-bits= symbolic= sites= listed= dropped=` | `--ite-stats`: loads the encoding met; `dynamic`: address term with a free constant (numerals and object bases are ground), by kind: `ite` (an ite tree, or `ptr-from-bits` of one), `from-bits` (a pointer read back from memory), `ite-index` (an ite below the top: an index chosen by a path or a select), `symbolic` (other) |
| `ite.load-site: kind= loads= loc=` | `--ite-stats`: dynamic loads per kind and location (most first; at most `--ite-stats-max`) |
| `split.candidates: open-aliases= leaves-candidates= bool-candidates= bool-listed= bool-dropped= bool-values= reads= same-object-open= memop-open= vc-time=` | `--split-candidates`: the census; `bool-dropped`: Boolean candidates beyond `--split-candidates-max`; `reads`: array reads (index not a numeral) of the query at the solver boundary, the reads Ackermann pairs; `open-aliases`: `IS_OVERLAP` questions only; `same-object-open`: one-object questions reduced to an offset compare and left open; `memop-open`: open in-tests of memset / memmove / memhavoc reads (neither attributed). `seam.alias.open.all` = `open-aliases` + `same-object-open`; `seam.alias.open-memop.all` = `memop-open` |
| `split.leaves-candidate: name= leaves= unknown-leaves= open-aliases= direct= own= reads= loc=` | `--split-candidates`: an ite-valued address (a `--split-leaves` selector); `direct`: open questions holding its term itself; `own`: open questions no other candidate is behind; `reads`: array reads whose index holds its term |
| `split.bool-candidate: name= target=value\|guard open-aliases= addrs= reads= cond-reads= covers= same= loc=` | `--split-candidates`: an i1 value or block guard (a `--split` selector) in the ite conditions behind open questions or in the index of an array read; `reads`: reads with it in an ite condition of the index; `cond-reads`: of those, with it as a whole condition; `covers`: other candidates in its Boolean structure; `same`: other values with the same term (`-`: none; a split replaces the named value only) |
| `split.assumed-candidate: name= assumed=1\|0 branches= selects= loc=` | `--split-candidates`: an i1 value an assume fixes (to `assumed`) that still guards branches or selects (`vc.assumed-branches`; a `--split` selector); not ranked, in program order |
| `split.arith-candidates: arith-nodes= int-values= candidates= listed= dropped=` | `--split-candidates`: `arith-nodes`: multiplication, division and remainder nodes (and the multiplication overflow predicates) of the query at the solver boundary; `int-values`: integer values whose term is an ite tree; `candidates`: integer, i1 and guard candidates that control one or more nodes; `dropped`: beyond `--split-candidates-max` |
| `split.arith-candidate: name= target=int\|value\|guard arith= mul= div= direct= feeds= cases= same= loc=` | `--split-candidates`: a value controlling arithmetic (heuristic). An int (a `--split-leaves` selector) counts a node with its term, or an ite over the atoms of its tree's conditions, in an operand; an i1 value or guard (a `--split` selector) one with it in an ite condition of an operand. `direct`: nodes with the int's term itself; `feeds`: other int values whose term holds it; `cases`: leaves (int; 0: more than `--split-max-paths`) or 2; `same`: other values with the same term. Ranked by `arith`, ints first, `feeds`, `direct`, `cases` (untuned) |
| `arith.total: ops= attributed= unattributed= locations= shared=` | `--arith-stats` (with `--smt2`, text: on stderr): the distinct `bvmul`, `bvudiv`, `bvsdiv`, `bvurem`, `bvsrem`, `bvsmod` and mul-overflow predicate nodes of the query the solver gets; `unattributed`: made or rewritten after the encoding (SeaM rules, the boundary's expansions such as `ptr.index` address arithmetic); `shared`: nodes made by ops at several locations, counted at each |
| `arith.op: op=<op> width=<w> operands=numeral\|ite-num\|ite-sym\|nonconst count=<n> unattributed=<n> [conds=<n> conds-max=<n>]` | `--arith-stats`, per operator, operand width and operand kind. The numeral operands are dropped first (the rewriter flattens products, e.g. `(bvmul y (ite ..) #x03)`); of the rest: `numeral` (at most one operand left: linear), else `ite-num` (an operand is path-merged: its value tree, through ite branches, concat parts, extract, sign / zero extension, bvneg and bvnot, holds an ite; and every leaf of it is a numeral), else `ite-sym` (an operand is path-merged), else `nonconst` (two or more non-constant operands, none path-merged); a value stored on two paths and loaded as bytes is a concat of ites; ite kinds: `conds` the distinct ite conditions of the group, `conds-max` the most of one node. A product by a path-merged value (`ite-*`) is cheap per path and can be expensive as one bit-blasted term |
| `arith.loc: op=<op> width=<w> operands=<kind> count=<n> [conds-max=<n>] loc=<file:line:col>[ inlined-at=..][ name=..]` | `--arith-stats`, per source location of the sea op (mul, div, rem, umulo, smulo, ptr.index) that made the node; `loc` is the last field |
| `nondet: site= [ctx=] callee= width= value=` | `sat`: an input from the model (`value` unsigned); `ctx=[3,0]` (jsonl `ctx`, a string): the context of an unrolled copy of the site ([Unroll.md](../design/Unroll.md)); `*` in it is the summary entry of a summarized loop (`ctx=[*]`, [PureLoops.md](../design/PureLoops.md), D6) |
| `memread: site= [ctx=] addr= width= value= [obj=&<id>[<off>]]` | `sat`: a memory cell from the model, with the placed object and offset it lies in |
| `unroll-cuts: unreachable\|reached\|unknown\|error cuts= reached= [folded=] [incomplete=] [uf-model=]` | `--unroll-check-cuts`, after an unsat (with `--check-inb`: after an unsat of every part, before `check-inb.discharges:`; with `--reach`: after `reach.summary:`, from the cut targets' answers, no rounds): the cut check's answer over its rounds (jsonl kind `unroll-cuts`, fields `status`, `cuts`, `reached`, `folded`, `incomplete`): `reached` cuts reported; `folded` (`--reach`, when nonzero): the cuts that are no reach target, erased by the lowering with their dead blocks, unreachable; `incomplete=unknown` or `error` when a round after the first reached cut stopped the check (`--reach`: another cut is unknown, or reach ended with an error), so other cuts may be reachable. Not printed after a `sat`: a finding wins ([Unroll.md](../design/Unroll.md), "Composition with a job"); `uf-model`, `--fp-math=uf`: the reached cuts marked `uf=model`; jsonl `uf_model` |
| `unroll-bound-reached: head= ctx= [uf=model]` | `--unroll-check-cuts`: a reachable cut, the head id of its loop and the context of the head copy the bound left out; one line per reached cut, ordered by head id (as text), then context, before `unroll-cuts:`; exit status 9; `uf=model`, `--fp-math=uf`: reached only with the model's tables; jsonl `uf` |
| `summarize: loops= refused=` | `--summarize-loops`: the `sea.loop`s replaced by their summary, and those with a summary the first slice refused (a `summarize.<why>` warning each; they stay loops) ([PureLoops.md](../design/PureLoops.md)) |
| `summary-cex: unconfirmed loops= [uf=model]` | a confirmed `sat` of a program `sea-summarize-loops` made (`loops=` summarized loops), or one whose `uf-cex:` is `unconfirmed`: not a run of the original program, since it reads fresh values at context `[*]` or fails a summary obligation (the failing assert's `name=sea.summary.init\|step\|exit`); then `result: unknown`, exit status 10. ` uf=model`: the sat depends on the model's table of an uninterpreted function (its `uf-cex:` line is `unconfirmed` or has `model-only=` or `table=`) |
| `vc.uf-model: defaulted= inconsistent=` | `--fp-math=uf`, every `sat` of the safety query (also when no application is left in the query; the models of `--reach` build and check the table but print no line): the model's table of each uninterpreted function (one value per argument the model gives an application): `defaulted` applications at an argument the query does not apply the function to (value 0; any value satisfies the query), `inconsistent` arguments with two values (a lowering bug: error `vc.uf-inconsistent`, status 2) ([UninterpretedFunctions.md](../design/UninterpretedFunctions.md), section 6) |
| `uf-cex: confirmed path=same\|diverged [table=<f,...>]` | `--fp-math=uf`, a `sat` whose replay with the model's values (run A, validated) applied an abstracted math op: run B, the same inputs with each op's model value where its declaration allows it (within its `ulp` bound; without one, the reference) and the reference elsewhere, no validation, fails an assert too: a run of the program, `result: sat`, status 0. `path=diverged`: run B entered other blocks than run A (then also `uf-cex: assert-at: <loc>`, the assert run B fails). ` table=<f,...>`: run B took values other than the reference of these bounded math functions (within their bounds): a counterexample for that table, marked as depending on it (no side taken); their `fnval:` lines (origin `model`) come before, and sea-run `--input-file` replays them ([FpMath.md](../design/FpMath.md), 7.3) |
| `uf.value: <op>(<arg>) = <model> real=<real> type=<t> [ulp=<n> [steps=<d>]] floats=<op>(<x>)=<m> real_floats=<r>` | `--fp-math=uf`, run B does not fail an assert: one line per function and argument (bits, unsigned) at which run A's model value is not one the op's declaration allows (`<op>` the short name, `exp`, `sqrt`, ...; `real` the correctly rounded reference; `ulp` the op's bound, `steps` the model value's distance from the reference when both have one sign and neither is a NaN; `floats` the argument and the model's value as floats, `real_floats` the reference as a float), before `uf-cex: unconfirmed` ([FpMath.md](../design/FpMath.md), 7.3) |
| `uf-cex: unconfirmed diffs=<n> status=<s>` | `--fp-math=uf`: run B ends with status `s` without failing an assert: a counterexample of the abstraction only, `result: unknown`, status 10; `diffs` the `uf.value:` lines; the warning `uf.cex-unconfirmed` says the counterexample needs values the ops' declarations do not allow and that axioms can rule them out. A premise assert run B fails is status 4 (premise.failed) |
| `fnval: fn=<f> arg=<a>[,<b>...] value=<v> origin=<o> [floats=<f>(<x>,...)=<y>]` | sea-vc, a `sat` whose replay (run A) took values of `sea.uf` functions from the model's table (origin `model`, or `default` where the model has no row), or a confirmed `sat` whose run B took values other than the reference of bounded math ops (`fn=sea.fp.<op>.<type>.<mode>.ulp<n>`), and sea-run, every run that took one (origin `input`, `zero`, `random`, `fuzz`): one line per function and argument tuple (bits, unsigned, comma-separated), before the `uf-cex:` line in sea-vc; `floats` when an argument or the result is a float: the same with the float components as values (`1.5`, `-0`, `inf`, `nan`, `snan`, as a print shows them) (jsonl kind `fnval`, fields `fn`, `arg`, `value`, `origin`, `floats`). sea-run `--input-file` reads the line as the row `fn.<f>@<args>=<v>` ([UninterpretedFunctions.md](../design/UninterpretedFunctions.md), section 7) |
| `uf-cex: model model-only=<f,...>` | a `sat` whose replay took values of `sea.uf` functions (functions the module does not define) and no exp: a counterexample for the model's functions, marked as depending on them (no side is taken on which function is meant), `result: sat`, status 0, no second run (jsonl kind `uf-cex`, `value` `model`, `model_only`). ` model-only=<f,...>` also ends `uf-cex: confirmed` / `unconfirmed` when the run took both |
| `assume.uf-function: funcs= calls= names=` | the VC applies `sea.uf` declarations: each trusted to be a deterministic, total, stateless function of its argument bits (the pairs of the Ackermann lowering rest on it); `funcs` the declarations, `calls` the encoded calls, `names` their symbols |
| `unroll: bound= copies= cuts= loops= [at=]` | `--unroll=k`: sea-unroll's bound (of loops without their own), the block copies, cut blocks and loops; `at=<head>:<k>,...` the per-loop bounds (`--unroll-at`, `--unroll-bounds`; [the loops file](loops-file.md)), only when there are any |
| `assume.unroll-bound: cuts=<m> bound=<k> [at=<head>:<k>,...]` | `m` > 0: `--unroll=k` left `m` cut blocks, counted as `sea-unroll` made them, before the lowering's folds: the answer holds only for executions in which every loop head runs at most its bound per context (`bound`, or the loop's own in `at=`, only when some loop has one: `--unroll-at` / `--unroll-bounds`); it may be vacuous when every execution reaches a cut. Read from the program's `sea.unroll` attribute, so a dumped unrolled program reports it too; every job prints it (`--check-inb` also in `under=`; `--smt2` / `--split-smt2` queries start with `; sea.assume unroll-bound cuts=<m> bound=<k>`). Discharged by `--unroll-check-cuts`, which then does not print it |
| `assume.pair-iteration: program=<p> asserts=<n>` | a pair program of `sea-summarize-loops` (`pair=`, attribute `sea.pair_iteration`): it assumes `n` asserts of the iteration program `<p>` (the manifest's `rests_on` `assumed`), so its `unsat` holds only when they hold, which `<p>`'s own run checks; which asserts depends on the rules of the run (pair alone: `sea.loop.rank`). One query: with the VC's `assume.*` lines; `--split-asserts` / `--check-inb`: a job line before `split-asserts.under:` / `check-inb.discharges:`, whose `under=` lists `pair-iteration` ([LoopWriteRules.md](../design/LoopWriteRules.md), section 6) |
| `assume.uf-axiom: lemmas=<n> instances=<i> scope=program` | the program has `i` axiom instances (assumes marked `sea.axiom`, counted before the lowering, after `--unroll`) of `n` axioms: the answer holds for every function that satisfies the axioms (an instance is `!R | !G | E` of the axiom's requires and guard `when`; a manual application also asserts its requires, `apply.<A>.<k>.requires`, checked as a theorem application's). Each axiom's line `uf.axiom: <A> instances=<n> check=none scope=program` (stat) comes before it: `check=none`, no check job discharges an axiom yet ([UninterpretedFunctions.md](../design/UninterpretedFunctions.md#as-implemented-axioms)) |
| `uf.instances: lemma=<A> n=<n> scope=module` | stat (`scope=module`: the count is over the whole module, not one program), an axiom marked `trigger` under `--uf-instantiate=unary` (default): its instances inserted after the applications of its function, before the lowering (and `--unroll`) ([UninterpretedFunctions.md](../design/UninterpretedFunctions.md#as-implemented-triggers)) |
| `uf.axioms-consistency: consistent\|vacuous-with-axioms\|vacuous\|unknown\|error time=<s>` | an `unsat` whose query has an axiom instance (over `sea.fp.exp` under `--fp-math=uf` or a `sea.uf` function) (`--uf-axioms-consistency`, default on), before `result:`: the query's facts without the negated property, on the program's own branch (every obligation selector of the lemma lowering false), are sat (`consistent`), unsat with the instances and sat without (`vacuous-with-axioms`: every execution falsifies an instance on its path, warning `uf.axioms-vacuous`; the unsat stands), unsat without them too (`vacuous`: the unsat does not rest on the axioms), or not decided. `skipped reason=split\|unroll-check-cuts\|check-mode` where it does not run (record `uf-axioms-consistency` with `value`, `time`; the skipped form is a stat line) |
| `assume.lemma-obligations: lemmas=<n>` | a program whose `n` lemmas' obligations this run does not check: `--reach` on a module with lemmas; `--check-inb`, `--check-align` or `--check-ptr-index` on one, which assume each application as requires => ensures, true wherever the lemma is valid ([Lemmas.md](../design/Lemmas.md#jobs-that-drop-the-programs-asserts)); or a lowered program (attribute `sea.lemmas`, e.g. an R_T of `--reach-programs` or a part of `sea-opt --sea-split-lemmas`) with no assert left of some obligation; `n` is then the number of lemmas it names with no assert left (a `lemma.<L>` part: the lemmas L applies, whose own parts prove them; [LemmaJobs.md](../design/LemmaJobs.md#3-soundness-of-the-split)). Under `--reach` no reach query checks an assert, so no obligation is checked, and an `unreachable` answer after an application (or in an obligation branch whose body applies a lemma) holds only if the lemmas' ensures do ([Lemmas.md](../design/Lemmas.md#sea-vc)). A `reachable` answer does not rest on it: its replay is an execution in which every assumed ensures held. Discharged by the program's own run, `sea-vc --lower` without `--reach`, which checks every obligation |
| `unroll-cuts.<line>` | `--unroll-check-cuts` (not with `--reach`, whose ledger is the run's own): a ledger line of the cut query's job (`assume.*`, `seam.premises`, `seam.out-of-object*`, `seam.ptrint*`, `seam.inb-violation*`, `premise.failed`, and `vc.goal-constant`: the lowering erased every cut, so none is reachable) or a line that explains its failure status (`seam-check*`, `narrow-check*`, `check-retried-run`, `budget*`), and under `--fp-math=uf` the lines of its two runs (`uf-cex*`, `uf.value`, `vc.uf-model`) and the `fnval` lines (`sea.uf` values, run B's values of bounded math ops other than the reference), relayed with this prefix, those of the last round only (the round whose answer ends the check; when every cut is reached, the last sat round) (jsonl: a `stat` record, key `unroll-cuts.<key>`; the `uf-cex`, `uf-cex-at`, `uf-value` and `fnval` records become kinds `unroll-cuts.uf-cex`, `unroll-cuts.uf-cex-at`, `unroll-cuts.uf-value`, `unroll-cuts.fnval`, their fields kept, their text prefixed); the cut check's answer rests on them |
| `replay: <status>` | the interpreter's status on the model's inputs, normally `assert-failed` (with `--ptr-companion=check` any status: the property is A-PTRINT, [Memory](../agents/sea-vc/memory.md)) |
| `replay: assert-at: <where>` | after `replay: assert-failed`: where the failing condition is computed ([below](#where-a-counterexample-fails); under `sea-merge-asserts`, the original assert's condition). Only the program can name the reach site of an `assert false`: an exporter that leaves the error branch and the assert unlocated leaves the last op before them, maybe inside an inlined callee |
| `at: <MLIR location>` | the whole MLIR location of the op that ended the replay (a failing assert: the original assert under `sea-merge-asserts`) |
| `replay: assert-op: <where>` | the `sea.assert` that failed (the original one under `sea-merge-asserts`); ` name=<n>` when its location has a name, e.g. `name=sea.shadow.start` for a check of `--check-shadow-start` (a range of a pointer-keyed shadow memory that starts before its object, [ShadowMemories.md](../design/ShadowMemories.md#ranges-that-start-before-their-object)) |
| `replay: assert-path: <where> <- <where> ...` | up to five distinct locations of executed branches, most recent first, each `<file:line:col>[ inlined-at=..]`; in a program with source locations an unlocated `sea.cond_br` is shown at its condition's location, else at the last op before it in its block, else left out, as an unlocated `sea.br` is ([below](#where-a-counterexample-fails)) |
| `replay: no-clobber-violated: <file:line:col> ...` | after the mismatches: a load of an earlier memory version whose value mismatches, or that a mismatch depends on (an `is_modified` appears as a load of its shadow memory, at the `is_modified`'s location): the in-place interpreter read a cell overwritten since the version; the program's Mem-SSA no-clobber claim ([Memory.md](../design/Memory.md)) fails there, not the VC; exit 2, `vc.replay-mismatch` names the claim. Also a memmove from an earlier version that a mismatch depends on: it may have copied such cells (not checked per cell); with only memmoves named, `vc.replay-mismatch` leaves a VC bug open |
| `print: <path> = <value>` | `sat`: a print operation of the program, run on the model's inputs, after the replay status ([notation](print.md)); also `print.object:`, `print.note:`, `print.truncated: <n>` |
| `validate: checked= mismatches= dontcare=` | values compared between the model and the replay; `dontcare`: values the model leaves unconstrained (its evaluation a term), not compared; a nondet or memory cell so left replays as 0 (origin default) |
| `premise.failed: <name> [size=<n> room=<r>] at=<where> [part=<i>]` | `sat`, after `validate`: the replayed run fails a premise assert, not a property assert: the answer is inconclusive (exit status 4, error `vc.premise-failed`; `replay: assert-op` names the allocation). `--symbolic-size=assert`: name `symbolic-size-bound`, at the allocation whose size `n` in the counterexample exceeds its room `r` (`?`: not found). A bound on the size in the harness passes it; so can a rerun with `--max-symbolic-size` >= `n`, if placement can give that much room (an unbounded nondet size can be far larger: `place.out-of-space`). `part=`: `--check-inb`, after a part with `result=premise-failed`; the job then exits 4, also with a `sat` part, and says `result: unknown` |
| `vc.ack-stride-promise-broken: <gep file:line:col> promise=P1\|P2\|P3 what=nusw\|nuw\|inbounds breaks=<n> via-memory=0\|1` | `--ack-stride` (default on with `--seam`): a model that puts two executed reads whose constraint the stride rule dropped at one index (`vc.ackermann-stride-broken` > 0), and a replay that fails and breaks a GEP promise at an access. The GEP of the first such access (`interp.ptr-index-promise`), the part of its promise broken, its flag, the number of (access, broken promise) pairs of the run, and whether the pointer went through memory. Exit status 4, error `vc.ack-stride-promise-broken`, also with `replay: no-clobber-violated` ([PtrIndex.md](../design/PtrIndex.md) section 5) |
| `vc.ack-stride-promise-broken-access: <op> <file:line:col>` | the access of that line: the first of the run whose address carries a broken promise; any such access counts, not only the colliding reads'. With no such access in the run, the other replay errors apply (`vc.replay-mismatch` / `vc.replay-no-failure` name the colliding pairs) |
| `interp.earlier-version-loads: <n>` | loads of an earlier memory version in the replay (Mem-SSA no-clobber claims); `validate` checks their values, so they are counted here instead of warning `interp.load-earlier-version` |
| `interp.earlier-version-memmoves: <n>` | memmoves of the replay whose source is an earlier memory version; counted here instead of warning `interp.memmove-earlier-version` |
| `mismatch: <value> <loc> interp=<v> model=<v\|none> [obj=&<o>[<off>]]` | one value where they differ, one line per mismatch (then exit status 2); `obj`: the placed object an address value lies in |
| `seam.rule.<rule>: <n>` | how often a SeaM rule fired (`--seam-stats`) |
| `seam-check: firings= checked= valid= invalid= unknown= unexpressible= covered= failed= [unknown-rlimit=] premise-false=` | `--seam-check`, after the verdict: each rule firing (or a sample) checked as `premise => lhs = rhs` ([SeaM.md](../design/SeaM.md#rule-trail-and-per-firing-check)); `checked` = `valid` + `invalid` + `unknown` + `failed`. `covered`: `row.mfill-expand` firings of a fill over 64 bytes, covered by the theorem `RangeExpr.eval_mfill_eq_fillStores`, not checked (never valid or unknown); `failed`: such a firing of at most 64 bytes the solver did not prove; `unexpressible`: the premise cannot be stated, e.g. a premise firing while an address is normalized, or one the boundary cannot translate (warning `seam.check-unexpressible`); `premise-false`: no assignment satisfies the premise (fail closed: a firing on a dead path too), so the firing holds only vacuously (warning `seam.check-premise-false`). Neither of the last two is counted valid; `invalid`, `failed` and `premise-false` give exit status 5. A memory-valued firing over a memory-operation term is compared at a fresh index `seam-check.cell` |
| `seam-check-premise-false: id=<n> rules=<r,...> premises=<p> op=<kind> loc=<loc>` | one premise-false firing, then its `seam-check-lhs:` and `seam-check-rhs:` lines. The rule is correct under its premise, but no assignment satisfies the premise (with the layout). Either the rules gave a pointer the wrong object (a SeaM bug), or the access leaves its object (an A-INB violation: the discharge job, `--check-inb`, finds it), or the firing is on a path no execution takes; the check does not tell these apart (fail closed). Warning and error `seam.check-premise-false` |
| `vc.sink-assumes: <n>` | assumes moved by `--sink-assumes` |
| `vc.expand-memmove: k=<K> expanded=<n> bytes=<n> kept-symbolic=<n> kept-over-k=<n> kept-word-layout=<n> kept-abstract=<n> kept-tracked=<n> kept-companion-mirror=<n> kept-ptr-companion=<n>` | `--expand-memmove`: memmoves expanded into copies (and their length in index units, `bytes`) and kept, by reason ([Short memmoves as copies](../design/SeaM-memops.md#short-memmoves-as-copies-expand-memmovek)) |
| `vc.range-fold: mode=<on\|check> <key>=<n> ...` | `--range-fold`: keys in alphabetical order: `bool`, `checks`, `depth-cap`, `empty`, `facts`, `facts-skipped`, `facts-used`, `icmp`, `no-facts`, `queries`, `select`, `wrap-flags` (folds whose range walk passed an `nsw` / `nuw` flag: an upper bound of the folds that used one; in check mode the folds are checked under the flags) ([Range folding](../design/RangeFold.md#counters)) |
| `vc.assume-fold: uses=<n> by-assume=<n> by-assert=<n> by-edge=<n> values=<n> branches=<n> selects=<n> asserts-held=<n> asserts-failed=<n> blocks=<n> int-uses=<n> int-values=<n> rounds=<n>` | `--lower` (on by default, exact; only when it folded a use; off: `--lower-disable=assume-fold`): `sea-assume-fold`, uses of i1 values that a dominating assume or assert (its condition, conjuncts, negations), or every edge into a dominating block (`cond_br %c`: 1 on the true edge, 0 on the false one), fixes replaced by constants (`by-assume` / `by-assert` / `by-edge`: by which kind of fact); `branches` / `selects`: ops whose condition became constant; `asserts-held` / `asserts-failed`: asserts whose condition became 1 (dropped) / 0 (a direct failure); `blocks`: blocks no path reaches after it, erased by canonicalize; `int-uses` / `int-values`: uses of an integer `x` replaced by `K` under a fact `x == K` (`icmp eq x, K` true or `icmp ne` false; same sources and regions; integers only, not pointers or addresses), distinct such `x`; `rounds`: rounds that replaced a use (a substitution can make a new fact: `icmp eq y, x` with `x` replaced is `y == K`) ([Assume folding](../design/AssumeFold.md#counters)) |
| `vc.prune-edges: edges=<n> by-args=<n> dead-target=<n> falsified=<n> cond-br=<n> unreachable=<n> blocks=<n> rounds=<n> fold-uses=<n>` | `--lower` (on by default, exact for the safety query; under `--reach` only with `--reach-fold-facts`; only when it pruned an edge; off: `--lower-disable=prune-edges`): `sea-prune-edges`, edges on which no execution reaches an assert or a halt removed (`by-args`: constant block arguments make the target's leading assume 0; `dead-target`: every path from the target blocks); `falsified`: edges whose arguments falsify an assume, counted where they are (the removed edge may be one before them); `cond-br`: branches made an assume and a br; `unreachable`: branches replaced by `sea.unreachable`; `blocks`: blocks cut off; `rounds`: rounds that pruned, with assume-fold, canonicalize and cse between them; `fold-uses`: uses folded by the assume-fold rewrite between rounds ([Edge pruning](../design/PruneEdges.md#counters)) |
| `vc.assumed-branches: branches=<n> selects=<n> values=<n>` | cond_br / select ops of the program the VC encodes whose condition is a value an assume fixes (any position; only when there is one): with `sea-assume-fold` on, those no check that fixes it dominates (with it off, all of them); each value is a `split.assumed-candidate` of `--split-candidates` ([Assume folding](../design/AssumeFold.md#what-it-leaves-vcassumed-branches-splitassumed-candidate)) |
| `vc.expand-mem-fill: expanded=<n> cells=<n> kept=<n> expanded-word-layout=<n> expanded-keyed=<n> expanded-other=<n>` | `--lower` of a program with `sea.mem.fill`: fills expanded into cell stores and the stores made (`cells`), fills kept as SeaM `mfill` terms (`--seam`: byte memories), and under `--seam` the fills expanded by kind of memory ([Constant data in memory](../design/MemFill.md#seam-the-mfill-term)) |
| `vc.widen-memory: bytes=<n> classes=<n> k=<K> other=<n> widened-2=<n> widened-4=<n> widened-8=<n>` | `--widen-memory=<K>`: memory classes, the classes widened to each word size (`widened-<k>` for every size from max(`K`, 8) down to 2), byte memories kept as bytes, and classes that are not byte memories (word, keyed or wider-cell memories) |
| `vc.box-all: dead=<n> empty=<n> expand-max=<K> expanded=<n> guarded=<n> lowered=<n> nondets=<n> [witness=<n>]` | `--lower` of a program with `sea.box.all`: box ops erased unused, constant empty boxes (true), `--box-all-expand`, boxes expanded at every index, boxes entered behind a non-empty test, ops lowered to one index (guarded ones included), index nondets made ([sea.box.all](../design/BoxAll.md)); `witness`: indices made in witness form (`--merge-witnesses`) |
| `vc.merge-witnesses: candidates=<n> merged=<n> refused=<n> [refused-<why>=<n>] reindexed=<n> shared=<n> unused=<n> witnesses=<n>`, or `cyclic=1 merged=0` | `--lower --merge-witnesses` (the plain safety job): `sea-merge-witnesses`' counters: nondets tried (marked `sea.witness`), those whose cone passed, those that reach no assert, those replaced by a shared nondet, the shared nondets, the members whose address reads the shared nondet directly (a member alone with its base, p = q, included), refusals by reason (`assume`, `branch`, `control`, `print`, `flags`, `effect`, `nested`: a nondet in a nested region); `cyclic=1`: a CFG cycle, nothing merged ([witness merging](../design/WitnessMerge.md#counters)) |
| `vc.ptr-load-unwritten: <n>` | `--lower` with `--ptr-meta-root=zero` (default): pointer loads from a memory no pointer store, memset or fill reaches (syntactic: memory operands, memmove sources, block arguments; roots and memhavoc do not count), each warned `fat.ptr-load-unwritten`. Such a pointer has no object (size 0) and is not dereferenceable, so an assume that it is blocks: a harness that means it as an arbitrary input pointer is vacuous there ([The A-INB discharge job](../design/CheckInb.md#stale-pointer-metadata)) |
| `vc.fold: assume-false=<n> assert-false=<n>` | the lowering folded an assume or assert of constant false (warnings `fold.assume-false`, a proved check or vacuity, not told apart, and `fold.assert-false`; `sea-merge-asserts` also warns `fold.assert-false` for an assert of constant 0, except the only assert right before the halt without a source location: SeaHorn's error marker `assert false; halt`; canonicalize warns it for a merged assert's branch whose condition a later lowering made 0; an assert that becomes constant only in canonicalize's own folders, such as `icmp ne x, x`, is not reported, though the verdict still shows it); only when one did. The counts are of every program in the file the lowering ran on, not only the selected one (`--program`) |
| `vc.goal-constant: true cause=folded\|no-assert` | the safety goal was decided before the solver, not by it (the line makes no claim that the answer is or is not the intended proof). `folded`: every assertion is true as encoded, by identity (`true`, `x = x` of one term, the connectives over them; after `--simplify` when it is on), whatever made it so: the lowering's folds, which may use the program's facts (`--range-fold` from an assume, load-store forwarding, `sea-assume-fold`), or a claim true by identity. `no-assert`: no assertion is left in a block a path reaches (vacuity, with `vc.statically-safe`). The line only reports (no warning, the status is the unsat's): check that the claim is the intended one. Not under `--reach`; match the key at the start of a line (the cut query's is relayed as `unroll-cuts.vc.goal-constant`); with `--brunch-stats`, `BRUNCH_STAT vc.goal-constant true` and `vc.goal-constant-cause <cause>`. The exit status is the unsat's |
| `vc.statically-safe: no reachable sea.halt ...` | no path reaches the assertion (every one is blocked, e.g. by a folded `assume` of false): it cannot fail; the solver still answers (`unsat`) |
| `seam.ptrint: assumed loads=<n>` | `--ptr-companion=assume`: split pointer loads that rest on A-PTRINT |
| `seam.ptrint: checked loads=<n>`, then `seam.ptrint: holds` or `seam.ptrint: not discharged` | `--ptr-companion=check`: the loads checked, and after the result the answer: `holds` for `unsat`, `not discharged` for `sat` (some split load may read bytes that are not the companion's pointer, e.g. a cell no pointer was stored to) |
| `seam.ptrint-violated: <loc> addr=<q> [obj=&<o>[<off>]] bits=<b> stored=<p>` | `--ptr-companion=check`, `sat`: a split pointer load of the replayed run whose A-PTRINT guard fails: the pointer last stored at `q` (its bits `p`) is not the loaded bits `b`; `loc`: the `sea.addr.from_bits`. The replay keeps the stored pointers as the VC's companion does |
| `seam.ptrint-unstored: <loc> addr=<q> [obj=&<o>[<off>]] bits=<b>` | `--ptr-companion=check`, `sat`: a split pointer load from a cell no pointer was stored to (A-PTRINT names none) |
| `seam.ptrint-replay: loads= holds= violated= unstored=` | `--ptr-companion=check`, `sat`: the split pointer loads the replay executed; the `sat` is confirmed (exit 0) if and only if one fails, else `vc.replay-no-failure`, exit 2 |
| `assume.a-sep: drop-fresh-memhavoc=<n>` | `--lower` of an abstract program dropped n memhavocs of fresh objects whose no-op rests on A-SEP: a run that executes the memhavoc may also access (read or write, through any pointer, in any order) the memory as it was before it, or the memhavoc's range is not provably in its object (also without `--seam` and with `--seam-premises=0`; the latter also warns `drop-fresh-memhavoc.range`, since the static out-of-object report does not see a dropped memhavoc); a separate memory-safety check discharges it |
| `assume.addr0-is-null: vc null-uses=<n>` | `--lower`: placement puts the null object at address 0, so the VC identifies null with address 0 (`n`: the uses of its segment); a fact about the target, discharged by no check. The replays' own uses are the `uses=<n>` lines |
| `assume.memhavoc-null-noop: vc sites=<n>` | `n` > 0: `--lower` of an abstract program guarded or dropped `n` memhavocs whose pointer may be null: guarded (`sea-guard-null-memhavoc`), so that the VC runs them only when it is not null, as the interpreter does; or of a fresh object and dropped (`sea-drop-fresh-memhavoc`); both rest on `--memhavoc-null=noop` (under `=error` neither happens, and the VC havocs from address 0) |
| `assume.ptrint-provenance: select=<n> mask=<n>` | `--ptr-int-idiom`: pointer selects written through integers that `sea-ptr-int-idiom` made pointer selects, by form; each result has the object of the pointer that went through the integer, which rests on the assumption that the round trip keeps it ([the pointer sort](../design/PtrSort.md#removing-the-ptr-int-idiom)); not discharged |
| `assume.ptr-meta-intact: unchecked=<n> loads=<n>` | the fat-pointer lowering: `unchecked` `sea.ptr.base` / `sea.ptr.dereferenceable` of pointers loaded from memory (of `loads` pointer loads) read the offset and size stored with the cell without checking that they belong to the loaded address; an integer store or a pointer store over part of a stored pointer leaves the old ones, and with `--ptr-meta-root=free` a cell no pointer was stored to has free ones (not printed with the default `--ptr-meta-root=zero` when the program has no integer write and no partial pointer write into a pointer-holding memory: `vc.ptr-meta-root: zero intact=syntax unchecked=<n> aligned-ptr-writes=<n>`, the last the pointer stores and memmoves whose trusted `align` says they cover whole pointer cells, which the rule relies on). `--ptr-meta-addr=check` checks it for the `--check-inb` bounds checks ([The A-INB discharge job](../design/CheckInb.md#stale-pointer-metadata)) |
| `assume.ptr-int-copy-inb: checked=<n> int-loads=<n> partial-ptr-writes=<n>` | `--ptr-meta-addr=check`: `checked` bounds checks of `--check-inb` compared a loaded pointer's address with the address its metadata belongs to; bytes of a pointer far outside its object can equal that address, so the checks rest on the assumption that pointer bytes reaching another pointer's cell other than whole come from pointers in their object or one past their end. Only when the program has `int-loads` integer loads from a pointer-holding memory and an integer write into one, or `partial-ptr-writes` pointer stores / memmoves into one that may cover part of a stored pointer (no `align` or one below the pointer's size, or a memmove length that is not a constant multiple of it) (syntactic); not discharged ([The A-INB discharge job](../design/CheckInb.md#stale-pointer-metadata)) |
| `assume.memhavoc-null-noop: uses=<n>` | after `replay.original:`, or with the run of the abstract program behind `seam.inb-violation` (and in `sea-run`), `n` > 0: memhavocs of the null pointer the run executed as no-ops, an open semantics decision (`--memhavoc-null`; `=error`: a memory-safety error); BRUNCH_STAT `assume.memhavoc-null-noop-uses` |
| `assume.fp-nan-bits: uses=<n>` | after `replay.original:`, or with the run of the abstract program behind `seam.inb-violation` (and in `sea-run`), `n` > 0: sea.fp ops the run executed with a NaN result, whose bits are the environment's canonical NaN (`nan = canonical`) where LLVM leaves sign and payload open ([floating point](../design/FloatingPoint.md), D11); not discharged yet (O16); BRUNCH_STAT `assume.fp-nan-bits-uses` |
| `assume.fp-to-int-in-range: uses=<n>` | after `replay.original:`, or with the run of the abstract program behind `seam.inb-violation` (and in `sea-run`), `n` > 0: `sea.fp.to_si` / `to_ui` without `saturating` that the run executed on a NaN, an infinity or a value out of the integer's range (poison in LLVM, undefined in C), whose value the environment over-defines by saturation (`fp_to_int = saturate`; warning `interp.fp-to-int-saturated`); not discharged yet (O6); BRUNCH_STAT `assume.fp-to-int-in-range-uses` |
| `assume.fp-nan-bits: vc ops=<n>` | `sea-vc` on a program with `sea.fp` arithmetic or conversions: the `n` encoded ops whose result can be a NaN (add, sub, mul, div, fma, convert, maximum, minimum, maximumnum, minimumnum), each giving the environment's canonical NaN bits (`nan = canonical`) where LLVM leaves sign and payload open ([floating point](../design/FloatingPoint.md), 7.3); not discharged yet (O16); BRUNCH_STAT `assume.fp-nan-bits` `vc` with `assume.fp-nan-bits-ops` |
| `assume.fp-to-int-in-range: vc ops=<n>` | `sea-vc`: the `n` encoded `sea.fp.to_si` / `to_ui` without `saturating`, whose value on a NaN, an infinity or an out-of-range input the environment over-defines by saturation (`fp_to_int = saturate`); not discharged yet (O6); BRUNCH_STAT `assume.fp-to-int-in-range` `vc` with `assume.fp-to-int-in-range-ops` |
| `fp.env: nan=<v> denormal=<v> fp_to_int=<v>` | `sea-vc` on a program with an op of the `sea.fp` family (compares and classes included): the module's `sea.fp_env`, the environment the VC encodes ([floating point](../design/FloatingPoint.md), 6); jsonl: a `stat` record. `sea-run` prints it too ([Floating point](#floating-point)) |
| `assume.addr0-is-null: uses=<n>` | after `replay.original:`, or with the run of the abstract program behind `seam.inb-violation` (and in `sea-run`), `n` > 0: steps of the run that rested on the assumption that address 0 is null (zero bytes loaded as a pointer, null's bytes as an integer, `ptr.to_int` of null); with `--addr0-is-null=false` they stop the run, which is then undetermined |
| `replay.original: status= at= match=yes\|no\|undetermined\|other-assert nondets= cells= defaulted= unmapped= [box-all-false=(<k>..)] [earlier-version-loads=] [earlier-version-memmoves=] [earlier-version-is-modified=]` | `--replay-original`, `sat` confirmed by the replay: the input program before any pass except sea-inline-calls (which sea-vc runs right after parsing), run on the model's inputs (with `--ptr-int-idiom`: the program after `sea-ptr-int-idiom`, since the input before it cannot run abstractly); `match=yes` if it fails the same assertion, `no` (exit 6, or 4 after a memory-safety violation), `undetermined` (warning `vc.replay-original-undetermined`, exit unchanged), `other-assert` (the original fails first another assertion, one over a `sea.box.all`; exit unchanged) ([below](#replay-on-the-original-program), with what the run reads and when it is undetermined); `at`: `file:line:col` or `-`; `box-all-false`: the first false index of the first false `sea.box.all` of that run (the lowered program's nondet `box.all.<tag>.<d>` is the trip number `t` of dimension `d`, `index = lo + step*t`); the `earlier-version-*` fields: loads, memmoves and `is_modified` ops of the run that read an earlier memory version. Not a match: `replay.original: expected: <loc> [assert=<id>]`, `got:` and `message:` lines follow; `replay.original: assert-ctx: [i,j]`: the failing assert's loop context, outermost loop first (no line outside loops); `replay.original: skipped (<reason>)`: no lowering ran, a check job, or `--ptr-companion=check` |

The [sea-vc reference](../agents/sea-vc/index.md) lists every line, including all counters.

### Reach

`sea-vc --reach[=<kinds>]` asks, for each target of the lowered program,
whether an execution reaches the top of it with every earlier assume
holding. It prints no `result:` line: it is not a safety verdict. The
kinds of targets are a comma list: `checks`, `blocks`, `failures`,
`covers`, or `all`; `--reach` alone is `checks,covers`.

| line | meaning |
|---|---|
| `reach.config: kind=<kinds> solver=incremental|separate rlimit=<n> splits=<n> model-runs=0|1 order=program|deepest [only=<n>/<m>]` | the run's settings; `kind`: the selected kinds (`covers` only when the program has a cover or it is the only kind, so `--reach` on a program without covers prints `kind=checks`); `splits`: blocks split so that each target has a block right before it; `only`: with `--reach-only`, the targets selected of all |
| `reach: <id> <status> op=<op> [reason=] [replay=] [run=real] [mismatches=] [witness=] [uf=real\|model] time=<s> at=<where>` | one target, in program order; `status` is `reachable`, `unreachable` or `unknown`; `uf` (`--fp-math=uf`, reachable targets): `real` when run B (the model's inputs, the values the ops' declarations allow: the model's where within the bound, else the reference; [FpMath.md](../design/FpMath.md), 7.3) reaches the target too (under `--seam` inside every object: its own A-INB check runs the abstract program with run B's values), or a concrete run did, `model` when only the run with the model's tables does ([UninterpretedFunctions.md](../design/UninterpretedFunctions.md), section 6). An `unreachable` answer holds for every function that agrees with the reference at the constant arguments the lowering folds (the folders, ops without ulp), so for the declared semantics. `run=real` (with `replay=memory-error`): run B on the model's inputs leaves an object before the target, under `--seam` (its own A-INB check): A-INB broken by a run of the program, status 4 |
| `reach.summary: targets= reachable= unreachable= unknown= queries= time= [model-runs=] [uf-model=]` | the totals; `uf-model` (`--fp-math=uf`): the reachable targets marked `uf=model` |

- Targets with `checks`: every `sea.assume`, `sea.assert` and
  `sea.unreachable` (where the lowering leaves an assume of constant
  false). With `blocks`: every block, at the location of its first located
  op. With `failures` (also `--reach-failures`): the failure of each tagged
  assert, below. With `covers`: every `sea.cover`, below. Several kinds
  list their targets in program order, per block the block first. Sites
  the lowering removed (an assume of true, the code after an
  assume of false) are not listed. With `--check-align`,
  `--check-ptr-index` or `--check-shadow-start`, the one merged assert of
  the job's checks is a target like any other.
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
  (`utils/cover-diff.py` in a source checkout). A check of the constant
  true also has `cond=true`, and `next=<k>`, the site of the next target in its block,
  if there is one: the check is reached iff that target is. Canonicalize
  (in `--lower`) erases such a check, and the site is not listed. With
  `--reach-keep-sites`, canonicalize replaces it (tagged) by a reach-site
  marker, `sea.print "<op>"` with the tag, which is a target too:
  `op=sea.print ... site=<k> of=<op> cond=true` (`of` the check it stands
  for; jsonl field `of`): an input assert whose marker has `cond=true`
  folded to true. The markers of the jobs that drop the program's asserts
  (`--check-inb`, `--check-align`, `--check-ptr-index`,
  `--check-shadow-start`, `--range-fold=check`) have no `cond=true`. With `--reach-failures`,
  the failure of each tagged assert is a target too: a marker `of=sea.assert.fail`
  with the assert's site and the id `<assert id>.fail`, alone in a block
  reached iff an execution reaches the assert with its condition false
  (`sea-split-assert-failures` before the targets are listed; for a merged
  assert, the landing block of `sea-merge-asserts`).
  `sea.cover %c` is a cover goal: a target `op=sea.cover`, reached iff an
  execution reaches the op with every earlier assume holding and `%c` = 1.
  Its id and site are those of a check at its position. After the
  lowering, `sea-split-covers` replaces it by a branch on `%c` to a block
  holding its reach-site marker (`sea.print "sea.cover"` with the site), so
  a run that reaches the cover with `%c` = 0 does not reach the target: a
  model's run, a corpus or fuzz run and the A-INB run under `--seam` all
  count only runs with `%c` = 1. A cover changes no verdict: without the
  kind `covers` (the safety query, `--check-inb`, `--split-asserts`,
  `--reach=checks`), sea-vc erases every cover before anything else and
  prints `covers: ignored=<n>` (only when n > 0). A cover the lowering
  erased (dead code after an assume of false; a fold of
  `--reach-fold-facts`) is no target and is the warning
  `vc.reach-cover-erased` at its location.
  The reach lowering leaves `sea-assume-fold` and `sea-prune-edges` out
  (they would erase the checks and blocks they make constant or dead, and
  their targets); `--reach-fold-facts` runs both, an opt-in for performance
  whose targets are a subset ([Assume folding](../design/AssumeFold.md#under---reach),
  [Edge pruning](../design/PruneEdges.md)).
- `--reach-only=<selector>` (repeatable) keeps the targets a selector
  matches; the others are neither queried nor reported (a model run still
  decides any selected target it passes). A selector is the syntax of
  `--split-asserts-only` with the fields of a `reach:` line: `name=`, `at=`
  and `inlined-at=` (the parts of `at=`), `site=`, `id=`; a lone word is a
  name. A selector that matches no target is the error
  `vc.reach-only-none`. Hard instances: run every target with
  `--reach-rlimit`, then rerun the `unknown` ones with
  `--reach-only=id=<id>` and other options, or write their R_T programs
  with `--reach-programs` and run those.
- The id is the target's `file:line:col`, then the call sites it was
  inlined at, each after `@`; a position in the `.mlir` file itself (an op
  the exporter left without a source position) is written with the file's
  basename, so copies of one program in different directories give the
  same ids; `unlocated#<k>` for a target without a position, and `#<n>` on
  the second and later targets with one id. Ids are stable for one input
  and one set of options, the kinds included (a block and a check at one
  position share the id's base).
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
  or dead code.
- Lemmas: the targets include each lemma's obligation branch; a target's
  name (`at=... name=`, jsonl `at_name`) is its location's,
  `lemma.<L>.<label>` in the branch of L and `apply.<L>.<k>.requires` /
  `apply.<L>.<k>.ensures` at application k of L (in program order, from
  0). Every `lemma.<L>.ensures`
  unreachable is a vacuous lemma (its requires is unsatisfiable, or no
  path of its body is feasible under it); an application followed by
  unreachable targets has an ensures that contradicts its context. A
  check that folds to true (often a lemma's ensures) is listed only with
  `--reach-keep-sites`. The unreachable answers rest on the obligations,
  `assume.lemma-obligations` ([Lemmas.md](../design/Lemmas.md#sea-vc)). The `seam.premises` and `assume.*` lines are the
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
| `reach: <id> reachable op=<op> via=model-run by=<id> [uf=real\|model] [inb=undetermined] [witness=<file>] time=0.000 at=<where>` | a target the model of target `by` reached; `witness`: that model's witness |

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
| `reach: <id> reachable op=<op> via=run by=seed:<file>\|trial:<n> [uf=real] [inb=undetermined] [witness=<file>] time=0.000 at=<where>` | a target a run decided (`uf=real` under `--fp-math=uf`: a concrete run computes the ops' reference values); `by`: the first run that reached it, a corpus file or a fuzz trial (1-based, corpus runs counted); `witness`: that corpus file, or with `--reach-witness` the trial's inputs as `<dir>/reach-<k>.txt` |
| `reach.runs: decided=<n> model-run=<n> solver=<n> cfg=<n> unknown=<n> trials=<n> seeds=<n> inb-violated=<n> time=<s>` | after `reach.summary`: the targets the runs decided, model runs decided, the solver decided, the CFG decided (no path), left unknown; the runs made and their time |

- `reach.config` has `corpus=<n> fuzz=<n>` at its end.
- `--reach-query=false`: no query at all; a target no run reached is
  `unknown reason=no-query` (exit status 3), and `reach.config` has
  `query=0`. `utils/cover-diff.py` (in a source checkout) runs a witness of one lowering so on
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
`utils/query-diff.py` (in a source checkout) builds its Skolem hints from them. A block a path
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
error), `fp.env:` (a run that executed an op whose value depends on the
module's `sea.fp_env`, [Floating point](#floating-point)), `deferred:` (with `--defer-memory-errors`, when the run went past a
memory-safety violation), `steps:` and `interp.shadow-outside: <n>` (only
when n > 0: accesses of pointer-indexed shadow memories with a cell outside
its object, which are not errors; see `sea.mem.const` in
[the dialect reference](dialect.md); a range from before its object,
`buf - 1`, is one of them: sea-vc warns `shadow.range-before-object` when
the start is a constant, and `sea-vc --check-shadow-start` finds any such
execution, [ShadowMemories.md](../design/ShadowMemories.md#ranges-that-start-before-their-object)). See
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
  box: the interpreter runs every index), or the run loaded an earlier memory version (or a memmove or
  `is_modified` read one), which the in-place
  interpreter reads right only if the program's Mem-SSA claim holds; or
  the run read an `unmapped` input; or the assert cannot be told apart;
- `match=other-assert`, exit status unchanged: the run fails another
  assertion first (`assert-failed`, no memory-safety violation before
  it), and that assertion's condition holds a `sea.box.all`. The lowered
  program checks each claim at one index (with `--merge-witnesses` one
  index shared by several claims); the original evaluates the claim whole
  and may fail it before the lowered program's failing assertion. Its
  run is a counterexample of the original as well, of the assertion
  `got:` names. Any other assertion is `match=no`
  ([witness merging](../design/WitnessMerge.md#which-assert-fails));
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
`--check-shadow-start`, `--ptr-companion=check`), whose assertions are not
the program's.

### The A-INB discharge job

`sea-vc --check-inb` ([design](../design/CheckInb.md)) prints, before its
`result:` line:

```text
check-inb: checks=<n> static=<n> left=<n> zero-length=<n>
check-inb.solver: <name> (<reason>) ro-arrays=<mode> (<reason>) [fp-parts=<n> fp-solver=z3 fp-ro-arrays=uf]
check-inb.range-fold: mode=<on|check> checks-folded=<n> icmp=<n> addr=<n> bool=<n> select=<n> assert-facts=<n> wrap-flags=<n> checks=<n>   (the job's range fold changed the program, or =check)
check-inb.split: folded=<n> parts=<n> trivial=<n> to-solve=<n> [wrap-flags=<n>]
check-inb.ptr-meta: addr=<off|check> checked=<n> unchecked=<n> aligned-ptr-writes=<n> [root=zero int-writes=<n> partial-ptr-writes=<n> intact=<syntax|assumed> unwritten-loads=<n>]   (--ptr-meta-addr=check, or unchecked queries with --ptr-meta-root=zero)
check-inb-dir: <path>                       (a kept directory only)
check-inb.manifest: <path> parts=<k>        (--vcgen-only only)
check-inb.part: <i> id=<check id> at=<loc> [inlined-at=<loc>,...] [ctx=[i,...]] result=<r> status=<exit> time=<s> [solve-time=<s>] [uf=model] [fail-at=<loc> [fail-at-inlined=<loc>,...]] [error=<kind>] [solver=z3]
check-inb.part: <i> id=<check id> at=<loc> [inlined-at=<loc>,...] [ctx=[i,...]] result=skipped reason=max-time   (a part not started, --check-inb-max-time)
premise.failed: <name> size=<n> room=<r> at=<loc> part=<i>   (a part that failed a premise assert)
check-inb.parts: total=<n> unsat=<n> sat=<n> unknown=<n> other=<n> skipped=<n> premise=<n> median-time=<s> max-time=<s> solve-time=<s> time=<s>
check-inb.part-diags: none | <kind>=<parts> ...
[unroll-cuts.<line> ... / unroll-bound-reached: ... / unroll-cuts: ...]   (--unroll-check-cuts, after an unsat of every part)
check-inb.discharges: a-inb a-sep a-null [a-nowrap] | none under=<name>,... | none
```

One `check-inb.part` line per part, as it ends (the parts run in part
order; `--split-asserts` runs the parts of lemma obligations first:
[Lemmas.md](../design/Lemmas.md); `--check-inb` has no such parts, it
checks no obligation); a part that
`--check-inb-max-time` did not start has one too, in its place, with
`result=skipped reason=max-time` and no status or time (counted in
`skipped=`). `at` and `fail-at` are
the innermost position of an inlined op (the callee's, as `assert-at`).
Only when the op was inlined, `inlined-at=` follows `at=` and
`fail-at-inlined=` follows `fail-at=`: its call sites, innermost caller
first, as on the replay lines, so the parts of one access in a helper
inlined at two lines tell apart. `ctx=` (jsonl `ctx`, the manifest's
part entry `ctx`) is the unroll context of the part's assert, only when
it has one: a copy `--unroll` made of an assert in a loop
([Unroll.md](../design/Unroll.md#names)); the bounds checks of
`--check-inb` are made after the unrolling and have none (`id=` tells
them apart). `a-nowrap` is listed only when every
placed object is smaller than 2^(w-1) units (warning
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
`lemma-obligations` is listed when no part checks the lemmas'
obligations: `--check-inb` on a module with lemmas (each application
assumed as requires => ensures) (`--split-asserts`, in
`split-asserts.under`: an input that lost its obligations).
`unroll-bound` is listed when the program has cuts, unless
`--unroll-check-cuts` answered `unroll-cuts: unreachable`; then
`under=` also has the cut query's `unroll-cuts.assume.*` names in
effect (but the premises the job discharges).
`check-inb.range-fold` is printed when the job's range fold
(`--check-inb-range-fold`, default on;
[Range fold](../design/CheckInb.md#range-fold)) folded something, or
with `=check`: `checks-folded`, the checks it settled (no part, no line,
not in `folded=` of `check-inb.split`; `left=` = `folded=` +
`checks-folded=` + `parts=` when the lowering adds no assert); its
folds by kind (`icmp`, `addr`: address
compares, a pointer's null test among them, `bool`, `select`);
`assert-facts`, the folds that used an earlier check as a fact;
`wrap-flags`, the folds whose range walk passed a trusted `nsw` / `nuw`
flag (an upper bound: whether or not the flag changed the result; the
answer rests on those flags; `range_fold.wrap_flags` in the
manifest);
`checks`, with `=check`, the asserts of the folds, which are then the
parts. With folds, `under=` names `range-fold`. With `=check` the parts
check the folds instead of the bounds, under the `nsw` / `nuw` flags
(assumed), and an unsat prints
`check-inb.discharges: range-fold under=...` (the parts' assumptions, the
premises not discharged by this run).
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
`check-inb.range-fold` (mode, checks_folded, icmp, addr, bool, select,
assert_facts, wrap_flags, checks),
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
its `check-inb.part` line: the tag of its first `diag` record of level
error, a multi-line error's too; `-` when that record has no tag (a tool,
usage or MLIR error) or the part has no error record (a crash). It also
gets a line `check-inb.part-error: <i> <first error>`, with all the lines
of the part's first error (jsonl `check-inb.part-error`: part and the
fields of the part's `diag` record: level, [tag], message, [loc], [notes];
[Diagnostics](#diagnostics)). A part without an error record (a crash)
gets its first stderr line that names an error, as `message`.

### Recovered assertions and the per-assert job

`sea-vc --recover-asserts` and `sea-vc --split-asserts`
([design](../design/RecoverAsserts.md#command-line)). The `split-asserts.*`
lines come before the `result:` line, in this order; they mean what the
`check-inb` lines of the same name mean, with the differences below. The
result and the exit status combine the parts as for `--check-inb`.

| line | meaning |
|---|---|
| `vc.recover-asserts: edge=<n> assume=<n> residual=<n> conjuncts=<n> trivial=<n> markers=<n> matched=<n>` | `--recover-asserts`, per recovered program, before the lowering (with ` program=<name>` at the end when it recovers several): the sites of each shape, the edges kept into the error block, the asserts made by splitting conjunctions, the sites that cannot fail, and (`--recover-asserts-markers`, mode B) the marker asserts and the sites they match; a `stat` record |
| `split-asserts.split: folded=<n> parts=<n> trivial=<n> to-solve=<n> [wrap-flags=<n>]` | `folded`: the asserts of the program as given, before the lowering's first fold, and the premise asserts the memory lowering made (`--symbolic-size=assert`), that the lowering removed or folded to true before the split (a literal true, `x == x`, a macro call returning true, an unrolled copy its context settles). With no part, `vc.goal-constant: true cause=folded\|no-assert` follows (and `vc.statically-safe:` when no path reaches the halt), as in the one query. `wrap-flags` (only when above 0, with `--range-fold=on`): the sum over the parts' lowerings (parts settled before the solver, `folded=part`, included) of the folds whose range walk passed an `nsw` / `nuw` flag, an upper bound of the folds that used one; a fold repeated in several parts (an earlier assert assumed in a later part) counts once per part; with `--split-asserts-only`, the selected part's only; `wrap_flags` in the jsonl record and in the manifest's `counters` |
| `split-asserts.only: part=<i> asserts=<n> unchecked=<n>` | `--split-asserts-only`: the one assert checked (`part`, its line's number), of `asserts` with a line; the `unchecked` others have no line and are not checked, and `split-asserts.under:` lists `earlier-asserts` when the checked one assumes some |
| `split-asserts-dir: <path>` | a kept job directory (`--split-asserts-dir`, `--vcgen-only`) |
| `split-asserts.manifest: <path> parts=<k>` | `--vcgen-only`: parts and manifest written, none run |
| `split-asserts.part: <i> at=<loc> [inlined-at=<loc>,...] [name=<name>] [conjunct=<i>/<n>] [ctx=[i,...]] assumed=<n> result=<r> status=<exit> time=<s> [solve-time=<s>] [uf=model] [fail-at=<loc> [fail-at-inlined=<loc>,...]] [error=<kind>] [solver=<engine>]` | one per part, as it ends, in the run order: the parts of lemma obligations (`name=lemma.<L>.<label>`) first, then the others, each group in part order (so the numbers `<i>` are not in order when the module has lemmas; [Lemmas.md](../design/Lemmas.md)): `at` is the part's assert (no check id), its innermost position when it was inlined, then ` inlined-at=` (only then) its call sites, innermost caller first: the parts of an assert in a helper inlined at two lines share `at`, not `inlined-at` (`fail-at-inlined=` alike for `fail-at`); `name` (only when the assert's location has one, `loc("<name>"(...))`; on an assert sea-recover-asserts made, the exporter's name of the condition's value) its name, as `name=` on `replay: assert-op:`; `conjunct` (only on a part whose assert sea-recover-asserts made of a split condition, an -O3 `or.cond`) is conjunct i of the site's n, from 1: the parts of one site can share `at` when a conjunct has no source position of its own; `ctx` (only on a copy `--unroll` made of an assert in a loop) the context of the copy, as `ctx=` of a `nondet:` line (`[3,0]`, outermost loop first; [Unroll.md](../design/Unroll.md#names)): the copies of one assert share `at`, `inlined-at` and `name`, and `name`, `at` and `ctx` stay the same when a bound changes, part numbers do not; `assumed` the number of asserts on a path to it that the part assumes (premise asserts the lowering made, `--symbolic-size=assert`, count too); a `sat` part's `at` is the assert that fails; ` solver=<engine>` (only then) a part of a lemma whose `engine` is not the job's solver, run with that engine ([LemmaJobs.md](../design/LemmaJobs.md#5-an-engine-per-lemma)); ` uf=model` (both jobs, jsonl `uf`): the part's sat depends on the model's table of an uninterpreted function (`model-only=` of `sea.uf` functions: a counterexample, or a bounds violation, for that function; or unconfirmed under `--fp-math=uf`) |
| `split-asserts.part: <i> at=<loc> [inlined-at=<loc>,...] [name=<name>] [conjunct=<i>/<n>] [ctx=[i,...]] [assumed=<n>] result=unsat status=0 folded=part\|split` | an assert settled before any solver, no time: `folded=part`, a part whose own optimize folded its assert to true (`trivial=` of the split line), in its place among the part lines; `folded=split`, an assert the lowering before the split removed or folded to true (`folded=` of the split line; every assert of the program as given has a line), numbered after the parts, after their lines, without `assumed` (when the job cannot name them, warning `vc.split-asserts-folded-unknown` and no such line). It holds under the asserts before it, as a part's assert; `split-asserts.parts:` does not count it |
| `nondet: ... part=<i>`, `memread: ... part=<i>`, `print: ... part=<i>` | after the line of a part (and its `split-asserts.assumed:` line) that printed model lines (a sat answer; a part whose replay is impossible may print them too): the part's model lines as the one query prints them ([Counterexamples](../agents/sea-vc/replay.md)), each with ` part=<i>` at the end; jsonl: the same records with field `part` |
| `split-asserts.part: <i> at=<loc> [inlined-at=<loc>,...] [name=<name>] [conjunct=<i>/<n>] [ctx=[i,...]] assumed=<n> result=skipped reason=max-time` | a part not started because `--split-asserts-max-time` ran out, in its place among the part lines: the fields of its line before `result=`, no status, no time; counted in `skipped=` of `split-asserts.parts:`, and the result is unknown |
| `split-asserts.assumed: <i> <loc> [inlined-at=<loc>,...] [name=<name>] [ctx=[i,...]] part=<j> ... \| none` | `--split-asserts-log`, after each part line: the asserts the part assumes (the `assumed=` of its line), each by its location, then ` inlined-at=` its call sites when it was inlined, ` name=` the name of its location when it has one, ` ctx=` its unroll context when it has one, and ` part=` the number of the part that checks it (its `split-asserts.part:` line; also with `--split-asserts-only`, which does not run that part). The part line keeps the count only: the list is as long as the asserts before it |
| `split-asserts.part-error: <i> <first error>` | a failed part: its first error, all its lines |
| `split-asserts.parts: total= unsat= sat= unknown= other= skipped= premise= median-time= max-time= solve-time= time=` | the summary: `total` the parts to solve, `skipped` those of them not started (`--split-asserts-max-time`, a `result=skipped` line each) |
| `split-asserts.part-diags: none \| <kind>=<parts> ...` | the diagnostic kinds of the parts (the tags of their `diag` records) |
| `split-asserts.under: <name>,... \| none` | the parts' `assume.*` names in effect and the `*-assume` warning kinds, and `wrap-flags` when the parts' folds met an `nsw` / `nuw` flag (`split-asserts.split` has the count); the job discharges nothing. With `--split-asserts-only`, `earlier-asserts` when the checked assert rests on asserts this run does not check (`assumed=` above 0, or `folded=split`; on a sat too, which is a counterexample whatever the assumed asserts), and `lemma.<L>` for each lemma whose obligation this run does not check whole (conservative: every lemma with an assert other than the checked one; [Lemmas.md](../design/Lemmas.md)) |

The job directory's `manifest.json` (`--split-asserts-dir`, `--vcgen-only`)
has the fields of the `--check-inb` manifest
([the design note](../design/CheckInb.md#the-manifest)) but `discharge`:
`format` `sea-vc-split-asserts`, `version`, `sea_vc_version`, `sea_vc`,
`cwd`, `config`, `source` (`path`, `sha256`), `program`, `args`,
`counters` (`asserts`: the asserts of the program as given plus the premise asserts the memory lowering made (`asserts = parts + folded`), `folded`,
`parts`, `trivial`), `abstract` (`abstract.mlir`, the program before the
lowering, which each part gets as `--abstract-in`; under `--seam` with
premises on an abstract program only) and `parts`, each with `index`, `at`,
`at_inlined` (an array of call sites, innermost caller first; only for an
inlined assert), `at_name` (its location's name; only for a named one),
`ctx` (its assert's unroll context; only for a copy `--unroll` made),
`assumed`, `assumed_at` (an array of locations),
`assumed_at_inlined` (an array per location, empty for one not inlined;
only when one was),
`conjunct` (as on
split-asserts.part, when set), `mlir`, `argv`, `stdout`
and `stderr` (no `check_id`). With `--split-asserts-only`, `only`
(`selector`, the option's value; `part`, the selected line's number) and
`parts` holds that part alone (empty when its assert needs no solver).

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
  program is loop-free: there `assert-ctx` is the context sea-unroll gave
  the copy of the failing assert (`sea.assert_ctx`, [Unroll.md](../design/Unroll.md#names);
  `replay: assert-ctx:` of `sea-vc --unroll`), none for an assert outside
  every loop. With `--replay-original`, `replay.original: assert-ctx` is
  the context of the failing assert in the original program, which still
  has its loops.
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

The position of a name-only location is the op's position in the text
file the tool read: sea-vc, sea-run and sea-opt read `loc("claim.x")` on
line 154 as `loc("claim.x"("p.mlir":154:3))` (also at the bottom of a chain
of names; a fused location without a position gets the position as an
element; `fillPositions`, `include/sea/Interp/ParseInput.h`). A file that
sea-opt writes with `--mlir-print-debuginfo` or as bytecode keeps that
position, so sea-vc reports an assert of it as it reports the assert in
sea-opt's input: the parts of `sea-split-lemmas` and of
`sea-split-asserts` name the module's file, not the part's. sea-opt gives
the positions before the first pass of its pipeline: diagnostics of the
parser and of the verifier after parsing show a name-only location
without a position. To an empty pipeline sea-opt adds the pass
`sea-input-positions`, which changes nothing itself: IR dumps and timings
show it as "sea-opt input step", reproducers as `sea-input-positions`.
Bytecode input has no text positions and is read as it is, and so is a
module parsed with `--mlir-very-unsafe-disable-verifier-on-parsing` when
no pass runs. sea-opt pairs the module with a second parse of the text;
a `distinct` attribute, a new one on every parse (a fused location's
distinct metadata), pairs with the other parse's by what it references,
one to one, and the module keeps its own. When the two parses do not pair (a
`dense_resource` blob gets a new name on the second parse), sea-opt warns
`opt.input-positions` and the module keeps its locations as parsed.
With `--split-input-file` each chunk gets the positions in the
whole file (the lines MLIR gives the chunk's other ops); with
`--verify-diagnostics` the same, so a diagnostic of a pass at a
name-only location is expected at the op's line.

An assert that `sea-summarize-loops` or `sea-instantiate-assumes` adds
for an op located only by a name and no position (bytecode written
without the fill), `loc("w0")`, has the position `w0:0:0`: the name as
the file, line 0 meaning no line; it is not a file on disk.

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
(`utils/cover-diff.py` in a source checkout, [Pass validation](../agents/gates.md#pass-validation)).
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

### Floating point

A module with float values states its environment, `sea.fp_env`
([floating point](../design/FloatingPoint.md), 6). What the tools print
about floats, and what they refuse:

| line or kind | tool | meaning |
|---|---|---|
| `fp.env: nan=<v> denormal=<v> fp_to_int=<v>` | sea-vc, sea-run | the environment: `sea-vc` on a program with an op of the `sea.fp` family (a `stat` record), `sea-run` for a run that executed an op whose value depends on it (an `fp.env` record) |
| `assume.fp-nan-bits: vc ops=<n>`, `uses=<n>` | sea-vc, sea-run | the NaN results given the canonical bits: encoded ops (`vc`), NaN results of a run (`uses`); table above |
| `assume.fp-to-int-in-range: vc ops=<n>`, `uses=<n>` | sea-vc, sea-run | `to_si` / `to_ui` without `saturating`: encoded ops, conversions of a run that saturated; table above. Neither name has a discharge job yet |
| warning `interp.fp-to-int-saturated` | sea-run, replays | a `to_si` / `to_ui` without `saturating` given a NaN, an infinity or a value out of the integer's range: the value saturates (NaN gives 0), where LLVM gives poison |
| error `fp.env-missing`, `fp.env-key`, `fp.env-unsupported` | every tool (verifier) | a float op without the module's environment, an unknown key, a value other than the supported one |
| error `link.fp-env-mismatch` | sea-vc, sea-run `--link` | a side file whose environment differs from the module's, or one without an environment that has float ops |
| error `vc.fp-solver` | sea-vc | `sea.fp` arithmetic or conversions (FP terms) under Yices, the arena backend or `--terms`, or a bf16 one under `--solver=bitwuzla` (Bitwuzla takes bf16 only when built with `--fpexp`); compares, classes, max / min and bitcasts need no FP term and run everywhere |
| error `vc.fp-logic` | sea-vc | FP terms under a `--z3-logic` without `FP` |
| error `vc.fp-op-unsupported` | sea-vc | a `sea.fp` op the VC does not encode, whatever the solver: without `--fp-math=uf`, the math ops with no exact encoding: `sea.fp.exp`, `sea.fp.log`, `sea.fp.rsqrt`, and `sea.fp.sqrt` / `sea.fp.reciprocal` with a declared bound (`ulp n`) |
| error `vc.uf-binder` | sea-vc | `--fp-math=uf` or `sea.uf` calls: the query has applications and a binder (`--mem=lambda`'s memories left as lambdas): an application under a binder is not lowered ([UninterpretedFunctions.md](../design/UninterpretedFunctions.md), section 5) |
| error `vc.reserved-name` | sea-vc | a VC constant with the prefix `fn.`, reserved for uninterpreted functions: the VC makes every constant name (`nd.<site>`, `obj.<name>`, SSA names), so a bug in the naming |
| error `vc.uf-arena` | sea-vc | `--fp-math=uf` or a `sea.uf` call with `--terms`, `--rewrite-log` or `--solver=arena`: the arena term format has no function applications |
| error `vc.uf-inconsistent` | sea-vc | `--fp-math=uf`, `sat`: the model gives an uninterpreted function two values at one argument (a lowering bug), status 2 |
| warning `vc.uf-pairs-large` | sea-vc | `--fp-math=uf`: more functional-consistency constraints than `--uf-pairs-warn` (default 10000, an untuned tripwire) |
| error `lemma.uf` | sea-vc, sea-opt (`sea-split-lemmas`) | `--fp-math=uf` on a module with a lemma that mentions a math op the VC abstracts, or any module with a lemma that mentions a call of a `sea.uf` declaration (in its regions or a macro they call): its obligation would be proved with the function uninterpreted; axioms are allowed ([UninterpretedFunctions.md](../design/UninterpretedFunctions.md), 9.1). Without `--fp-math=uf` sea-vc gives a lemma over such an op `vc.fp-op-unsupported`; `sea-split-lemmas`, which does not know the option, gives `lemma.uf` either way |
| error `vc.uf-name-clash` | sea-vc | two uninterpreted functions' fresh constants share a name (`ack.fn.<f>.<k>.arg.<i>` against a function named `<f>.<k>.arg`): rename a `sea.uf` declaration |
| error `link.uf-defined` / `link.uf-mismatch` | sea-vc, sea-run, sea-opt (`sea-link`) | a definition of a name declared `sea.uf`, or a `sea.uf` declaration of a defined name, without `--link-override-uf` (`sea-link{override-uf=true}`); two declarations of one name, one with `sea.uf` |
| warning `link.uf-overridden` | sea-vc, sea-run, sea-opt (`sea-link`) | `--link-override-uf`: a definition replaced the `sea.uf` declaration of its name (same signature; `sea.uf` dropped, `sea.uf_overridden` put on the definition): the function is its body from then on; axioms over it are proved as lemmas: `link.uf-axiom-proved` |
| error `interp.uf-value` | sea-run (and sea-vc's replays) | a call of a `sea.uf` function at an argument tuple without a row and `--missing=error`, or a source with no value of it: the run stops (`status: error`) |
| error `interp.input-fn` | sea-run | a row `fn.<name>@<args>=<v>` (`--input`, `--input-file`, a fuzz seed) naming no `sea.uf` declaration nor a definition that replaced one (`sea.uf_overridden`) (nor a bounded math op's function), of another arity, or with an argument wider than its type |
| warning `interp.fn-row-overridden-differs` | sea-run | `--link-override-uf`: a row `fn.<f>@<args>=<v>` of a function a definition replaced (`sea.uf_overridden`) differs from the body's value at that argument, which the run uses; the message names the function, the argument and both values (float forms for float types) |
| error `interp.fp-bound` | sea-run | a row `fn.sea.fp.<op>.<type>.<mode>.ulp<n>@<x>=<v>` whose value the op's declared bound does not allow: more than n steps from the reference, another sign, a NaN, or not the reference at a special input; the message gives the reference and the distance ([FpMath.md](../design/FpMath.md), 6.2) |
| error `interp.fp-exact` | sea-run | a row of a math op without `ulp` (`fn.sea.fp.exp.f32@...`): its only value is the reference |
| error `export.uf` | sea-seam-export | a call of a `sea.uf` declaration: the export's schema has no function application |
| verifier error `uf.attr` / `uf.body` / `uf.signature` / `uf.visibility` / `uf.reserved-name` / `uf.name`, `func.signature` / `func.result` / `func.visibility` | every tool | `sea.uf` not a unit attribute or not on a `sea.func`; on a `sea.func` with a body; a signature without arguments or with other than one result, or (`func.signature`, any `sea.func`) with a type that is not an integer or float; (`func.result`) a `sea.func` without a result; (`uf.visibility`, `func.visibility`) a declaration that is public; a symbol starting with `sea.`; a symbol of other characters than letters, digits, `_ . $ -` (the kind is in the message) |
| error `lemma.axiom-no-uf` | sea-vc, sea-opt (`sea-lower-lemmas`, `sea-split-lemmas`) | an axiom whose requires / when / ensures mention no uninterpreted function ([Lemmas.md](../design/Lemmas.md#axioms)) |
| warning `link.uf-axiom-proved` | sea-vc, sea-opt (`sea-lower-lemmas`) | an axiom over a `sea.uf` declaration that `--link-override-uf` / `override-uf=true` replaced by a definition: a claim about the body, proved as a lemma (requires R, ensures `!when \| E`; obligation `lemma.<A>`, in `sea.lemmas` and `assume.lemma-obligations`, not in `assume.uf-axiom`); sea-run checks it on the body ([UninterpretedFunctions.md](../design/UninterpretedFunctions.md), section 9, "Override") |
| error `link.uf-axiom-mixed` | sea-vc, sea-opt (`sea-lower-lemmas`) | such an axiom that also mentions an uninterpreted function (a `sea.uf` declaration or a math op without an exact encoding, in its regions or a macro they call, the linked body included): no obligation proves it; status 1 |
| error `split-lemmas.axiom-overridden` | sea-opt (`sea-split-lemmas`) | such an axiom: the split gives it no part (run sea-vc on the module) |
| error `uf.axiom-violated` | sea-vc | `--fp-math=uf`: run B (the values the ops' declarations allow, of a `sat` or a `--reach` model) finds an axiom instance false: the axiom is false for the functions that run computes (the math ops only: the module has no implementation of a `sea.uf`); status 4 |
| warning `uf.cex-unconfirmed` | sea-vc | `--fp-math=uf`, with `uf-cex: unconfirmed`: the counterexample needs values the ops' declarations do not allow; axioms can rule them out |
| warning `uf.axioms-vacuous` | sea-vc | after an `unsat`, the query's facts are unsat with the axiom instances and sat without them (the axioms contradict each other or the program's facts); the unsat stands |
| error `lemma.axiom-forged` | sea-vc | an input `sea.assume` with `sea.axiom` whose program does not list the axiom in `sea.axioms` (only sea-lower-lemmas makes instances) |
| error `lemma.obligation-forged` | sea-vc | an input `sea.assert` with `sea.lemma` whose program does not list the lemma in `sea.lemma_obligations`, or with `sea.lemma_engine` / `sea.lemma_z3_params` but no `sea.lemma` (only sea-lower-lemmas and sea-split-lemmas mark obligation asserts); status 1 |
| warning `uf.axioms-consistency-unknown` | sea-vc | the consistency query is unknown; the `unsat` stands |
| warning `uf.trigger-unused` | sea-vc | axioms marked `trigger` under `--uf-instantiate=none` |
| warning `uf.instances-large` | sea-vc, sea-opt (`sea-instantiate-axioms`) | more triggered instances than `--uf-instances-warn` / `max-instances` (untuned) |
| warning `uf.instance-size-large` | sea-vc, sea-opt (`sea-instantiate-axioms`) | a triggered axiom with more ops in requires / when / ensures than `--uf-instance-size-warn` / `max-size` (untuned) |
| error `uf-instantiate.region` | sea-vc, sea-opt (`sea-instantiate-axioms`) | an application of a trigger function outside a program block (a `sea.loop`, `sea.box.set` or `sea.box.all` body) |
| error `uf-instantiate.call` | sea-opt (`sea-instantiate-axioms`) | a `sea.call` whose macro applies a trigger function: inline first |
| error `split-lemmas.axiom` | sea-opt | `sea-split-lemmas which=lemma.<A>` of an axiom (no part) |
| error `fp.exp-rounding-mode` | every tool (verifier) | `sea.fp.exp` with a rounding mode other than `to_nearest_even` (correct rounding is implemented to nearest even only) |
| error `fp.log-rounding-mode`, `fp.rsqrt-rounding-mode` | every tool (verifier) | `sea.fp.log` / `sea.fp.rsqrt` with a rounding mode other than `to_nearest_even` ([FpMath.md](../design/FpMath.md), M6) |
| error `fp.ulp` | every tool (verifier) | a declared bound `ulp n` outside 1 <= n < 2^31 ([FpMath.md](../design/FpMath.md), M15) |

## Lines by area

The lines of `sea-vc` not in the tables above, by the area of the [sea-vc reference](../agents/sea-vc/index.md) page that lists them.

<a id="lines-of-ackermann"></a>

### The Ackermann lowering

| line | meaning |
|---|---|
| `vc.ackermann: on\|off` | with on: vc.ackermann-arrays / -kept / -reads / -pairs / -numeral-pairs / -offset-pairs / -residue-pairs / -leaf-pairs (ites leaf by leaf, layout values of the objects) / -decider-pairs (`--ack-decider`: ranges of the cancelled difference; of them -decider-residue / -interval / -congruence / -signed by class, -decider-layout (premise LAYOUT), -decider-split (leaf by leaf); -decider-always (kept), -decider-budget (undecided, a leaf budget hit)) / -stride-pairs (`--ack-stride`: trusted GEP promises; under `--seam-words` instead `vc.ackermann-stride: off-seam-words`: no read addresses, the rule does not run) / -own-reads / -own-pairs / -own-same-object / -own-not-eligible (`--ack-own`: reads in one known object, pairs of two objects dropped, pairs of one object and pairs with a read in no known object kept) / -arm-reads / -arm-interval-pairs / -arm-size0-pairs / -arm-cross-base-pairs (`--ack-arm`: reads with an ARM map; pairs dropped: one base, disjoint intervals (exact); disjoint once size-0 provenances are dropped (A-INB); different bases (A-INB + A-OWN)) / -constraints: arrays lowered and kept, distinct reads, read pairs, pairs of two different numerals, pairs S + c1, S + c2 with c1 != c2, and pairs whose symbolic difference is a multiple of 2^t while c2 - c1 is not (no constraint: never equal), constraints added; with vc-time, stderr with `--smt2` |
| `vc.ackermann-uf: <fn> apps= pairs= numeral-pairs= offset-pairs= residue-pairs= leaf-pairs= decider-pairs= constraints=` | `--fp-math=uf`, one line per uninterpreted function (`fn.sea.fp.exp.<type>`), whatever `--ackermannize` says: distinct applications, their pairs, the pairs the premise-free rules dropped (two numerals; S + c1, S + c2; residues; ites leaf by leaf; `--ack-decider`'s ranges, no layout value), the constraints `not(a_k = a_l) or u_k = u_l` added; stat records `vc.ackermann-uf` ([UninterpretedFunctions.md](../design/UninterpretedFunctions.md), section 5) |
| `vc.ack-own: on\|off-no-premises\|off-no-ackermann\|off-seam-words` | `--ack-own`: whether the ownership drop ran; on: vc.ack-own-indices / -boundary-indices: read indices in one known object, of them those with a select the boundary made (resting on a memory operation's or an expansion's A-INB); the pair counters are vc.ackermann-own-\* |
| `vc.ack-arm: on\|exact-only\|off-no-ackermann\|off-seam-words` | `--ack-arm`: whether ARM separation ran; exact-only: SeaM's premises off, only the exact class; the pair counters are vc.ackermann-arm-\* |
| `vc.cells-plan: on\|off-no-premises\|off-no-ackermann\|off-seam-words` | `--ack-cells-plan`; on: vc.cells-plan-reads / -reads-arm-interval / -reads-full-object / -reads-unknown / -reads-multi-base / -reads-a-inb / -reads-inb-gap / -reads-unusable (reads by ARM source; of the unknown ones, an address whose ARM provenance no A-INB condition names, an object of size \>= 2^63), -groups / -cells / -cells-marked / -groups-cells-bound / -arms / -decider-dropped / -unknown-constraints / -keep, -pairs / -arm-pairs-cross-base / -arm-pairs-size0 / -arm-pairs-interval (the constrained pairs, those ARM separates, by `--ack-arm`'s classes), by count: -converted / -reads-converted / -removed / -added / -other-object-pairs, by bits: -bits-converted / -bits-reads-converted / -bits-removed / -bits-keep / -bits-cost / -bits-other-object-pairs |
| `vc.narrow: on\|off-no-premises\|off-no-ackermann` | `--narrow-offsets`; on: vc.narrow-indices / -eligible / -skip-not-own / -skip-shared-boundary / -skip-no-object / -skip-shadow / -skip-size / -skip-many / -skip-shape / -reads / -objects / -k-max / -pairs / -pair-bits / -mixed: read indices seen, those whose every select is a program load's read at its own address into one object of known size, the others by reason (a select the boundary made, such as a memmove's read; an own read that is also such a select, one node; not one object, a shadow memory, size 0 or too large, more than 8 addresses, not base + offset after the boundary), reads narrowed, their objects, the largest k, constraints compared at k bits and the sum of their k, constraints with one narrowed read and another (64 bits); with vc-time, stderr with `--smt2`; vc.narrow-base-aligned / -unaligned: the narrowed indices whose object's base is / is not a multiple of 2^k, read from the placement, see `--place-slots` |
| `vc.ack-relax-rounds: <n>` | relaxed solves |
| `vc.ackermann-stride-broken: <n>`, `vc.ackermann-stride-idle: <n>` | sat, `--ack-stride` with stride pairs: pairs the rule dropped that the model puts at one index with different cells; broken: both reads execute (a GEP promise broken at an access the run performs; printed before the result, the answer is sat and the replay judges it: status 4 with vc.ack-stride-promise-broken if it fails; `--reach`: warning vc.ack-stride-reach-retry, run again without the rule); idle: a read of the pair does not execute (its block's guard is false; no promise there) |
| `vc.ackermann-stride-exec-unknown: 0\|1`, `vc.ackermann-stride-exec-overflow: <n>` | with stride-idle: 1 if a load's walk of its reads stopped at its node bound, so every read counts as executed; overflow: read indices with more than 16 execution conditions, counted as executed |
| `vc.ackermann-model: defaulted=<n> inconsistent=<n> [stride-broken=<n>] [own-broken=<n> own-excused=<n>]` | sat, lowering on: reads at indices the query does not read (cell 0; any value satisfies the query), and read pairs the model gives equal indices but different cells: a lowering bug, error vc.ackermann-inconsistent, status 2; own-broken, of them: pairs `--ack-own` (or `--ack-arm` across bases / size 0) dropped, the model breaks A-INB / A-OWN or a read that does not execute lands on another object, same error; own-excused: all of them, when inconsistent = own-broken and the replay fails the assertion with mismatches=0: sat, status 0, warning vc.ack-own-collision-excused; stride-broken (when the rule runs: not under `--seam-words`): pairs `--ack-stride` dropped at one index with different cells, also the line vc.ackermann-stride-broken: \<n\> before the result: the model breaks a GEP promise; if its replay fails, status 4 |

<a id="lines-of-checks"></a>

### Discharge jobs

| line | meaning |
|---|---|
| `check-inb: checks= static= left= zero-length=` | `--check-inb`: the bounds checks, those proved statically, those left, ranges of constant length 0 |
| `check-inb.solver: <name> (<reason>) ro-arrays=<mode> (<reason>) [fp-parts=<n> fp-solver=z3 fp-ro-arrays=<mode>]` | `--check-inb`: the parts' solver: `--solver=` wins; else z3 if a z3-only option is given (`--z3-tactic` ...: reason is the option); else yices if the binary has it (default), else z3 (no yices in this build). z3 gets `--ro-arrays=uf` unless given; with `--z3-logic` without UF, `--ro-arrays=array` (reason `--z3-logic`), or the job is refused when the logic has no arrays either (check-inb.z3-logic). The lowering follows it. `fp-parts=<n> fp-solver=z3 fp-ro-arrays=<mode>` (only when n > 0; jsonl `fp_parts`, `fp_solver`, `fp_ro_arrays`; the mode is `uf` unless `--ro-arrays=` is given): with Yices as the default, the parts whose program has `sea.fp` arithmetic or conversions (FP terms, which Yices does not take) run with z3 (and `--ro-arrays=uf` unless given); each says ` solver=z3` at the end of its `check-inb.part` line. An explicit `--solver=yices` is kept: such a part fails, `vc.fp-solver`. |
| `check-inb.range-fold: mode= checks-folded= icmp= addr= bool= select= assert-facts= wrap-flags= checks=` | the job's range fold before the split (when it folded something, or `=check`): the checks it settled, its folds by kind, those that used an earlier check, those that used a trusted wrap flag, and with `=check` the asserts of the folds (the parts) |
| `check-inb.split: folded= parts= trivial= to-solve= [wrap-flags=]` | checks the optimize stages removed before the split; parts; parts folded to true in their own optimize; parts run. `wrap-flags` (only when above 0, with `--range-fold=on`): the parts' lowering folds whose range walk passed an `nsw` / `nuw` flag, summed over the parts, an upper bound; `wrap-flags` in `under=`, `counters.wrap_flags` in the manifest |
| `check-inb.ptr-meta: addr=check checked= unchecked= aligned-ptr-writes=` | `--ptr-meta-addr=check`: the bounds checks of loaded pointers that check the metadata's address; the program's own sea.ptr.base / dereferenceable of loaded pointers, which do not: under= then names ptr-meta-intact; the pointer stores and memmoves of pointer memory whose align (trusted) says they cover whole pointer cells; under= names ptr-int-copy-inb as in assume.ptr-int-copy-inb. `--ptr-meta-root=zero` (default): followed by root=zero int-writes= partial-ptr-writes= intact=syntax\|assumed (syntax when both are 0: the unchecked queries need no ptr-meta-intact) unwritten-loads= (the pointer loads warned fat.ptr-load-unwritten: a discharge that needs an assume about such a pointer is vacuous there); also with addr=off when there are unchecked queries |
| `check-inb-dir: <path>` | a kept job directory: `--check-inb-dir`, `--check-inb-keep`, `--vcgen-only` |
| `check-inb.manifest: <path> parts=<k>` | `--check-inb` `--vcgen-only`: parts and manifest written, none run |
| `assume.a-inb: narrow-reads=<n> narrow-pairs=<m>` | `--narrow-offsets`, on: n reads whose index was narrowed rest on the A-INB of their access (each stays in its object), m pairs of them compared at k bits; a bounds check of the program discharges it |

<a id="lines-of-encode"></a>

### Shape of the VC

| line | meaning |
|---|---|
| `cases.<counter>: <total> scalar=<n> memory=<n> companion=<n>` | `--vc-join-cases`, experimental; stderr with `--smt2`: joins, arity.\<n\>, values, distinct-values, with-dup, redundant-values, all-equal, adjacent-equal-pairs, ite-folded-pairs, last-equal-default, nonadjacent-redundant, with-nonadjacent, default-not-most-frequent; with `--vc-cases-reorder` or `--vc-cases-drop-default` also reorder-joins (joins changed), reorder-merged-pairs, reorder-merged-adjacent, reorder-merge-negations, reorder-dropped-default, reorder-drop-negations, reorder-pairs (pairs left); include/sea/VC/JoinCases.h |
| `vc.fold-top-eqs-status: on\|off-flag\|off-reach\|off-ack-relax\| off-no-simplify` | `--vc-fold-top-eqs`: whether the fold ran: on by default where it applies, also under `--smt2` / `--split-smt2` (the written query is equisatisfiable with the VC); off by =false, under `--reach`, under `--ack-relax`, without the simplifier |
| `vc.fold-top-eqs: facts=<n> term=<n> split=<n> bool=<n> uses=<n> rounds=<n> concat-ite=<n> concat-ite-refused=<n> skipped-masked=<n> skipped-untyped=<n> skipped-base=<n> re-added=<n> re-added-const=<n>` | fold on: keys substituted, by kind (T = c, concat parts, Boolean constants); operand uses replaced; rounds that changed the query; concats of ites on one condition made ites (distinct nodes), top concats the `--vc-fold-concat-ite` mode refused (both summed over the rounds: a concat refused in one round and still in the query is counted again); facts not used: bvand(x, m) = c, a concat part of unknown width, a term or concat part that mentions an object outside a memory read (the objects' addresses are stated at the boundary; step 2 eliminates them after it); facts re-added after the last round (a fact replaced in a round in which no conjunct stated it, and stated by none at the end: kept so the query stays equivalent; normally 0), of them over a constant (step 2 moves those to the model trail); warning vc.fold-top-eqs-rounds: the round bound stopped it |
| `vc.model-trail: cells=<n> defs=<n> rounds=<n>` | fold on: constants eliminated after Ackermann into the model trail: Ackermann reads (cells) and other constants (defs) |
| `vc.defs: inline\|nest\|eq\|hidden` | `--vc-defs`; not inline: vc.defs-sums / -index-sums / -names / -atoms / -rewritten: distinct sums of the query, those at an index, names made (nest: shared sums), definition atoms asserted, bvadd nodes replaced; with vc-time, stderr with `--smt2` |
| `vc.solver-nary-sums: on` | `--solver-nary-sums`; with vc-time, stderr with `--smt2` |
| `vc.canonical-sums: on neg=bvnot\|sub neg-choice=flag\|auto eq=balance\|unshared\|keep inner=flatten\|shared-leaf` | `--vc-canonical-sums`; then vc.canonical-sums-sums / -changed / -leaves / -eqs-balanced / -eqs-changed / -eqs-kept-shared / -eqs-kept / -inner-shared: maximal sums emitted, of them changed, their leaves, balanced equalities, of them changed, equalities with a sum side not balanced (unshared: both sides shared; keep), shared inner sums kept as leaves; with vc-time, stderr with `--smt2` |

<a id="lines-of-memory"></a>

### Memory and pointer encodings

| line | meaning |
|---|---|
| `vc.ptr-companion: loads=<n> stores=<n> copies=<n> fresh=<n>` | `--ptr-companion`: split pointer loads read through the companion, pointer stores / memmoves it records, fresh companion arrays |
| `vc.ptr-companion-arrays: <n>` | companion arrays the query still reads |

<a id="lines-of-seam"></a>

### SeaM

| line | meaning |
|---|---|
| `words.<counter>: <n>` | `--seam-words`: candidates, eligible, chosen, translated, word-reads, aligned-proved, aligned-by-annotation, aligned-partial, masked-reads, masked-parts; with the SeaM counters |
| `words.array: name=<A> chosen=0\|1 selects=<n> wselects=<n> aligned-words=<n> other-bytes=<n> [reason=<why not>]` | `--seam-words`: one line per candidate array: whether it was chosen, its byte reads (select), its wide reads (wselect), the w-byte wide reads that are aligned (proved or annotated), the bytes of its other reads, and why it was not chosen (`reason=-` when none was recorded) |
| `words.check: ok\|failed\|unknown defs=<n> [reason=rlimit]` | `--words-check` |
| `words.model: decoded=<n> defaulted=<n>` | sat with words: bytes read back from words; defaulted: a word with no value, byte 0 |
| `seam.out-of-object-at: <file:line:col> <op>: <reason> lands=<class> [with=<file:line:col>]` | the first 8 of them: op load / store / memset / memmove / companion, reason the check that failed: numeral offset outside, range outside, object of size 0 or smaller than the access, ARM range outside; class object / shared / unknown / null / gap; with: for shared, the access of another provenance in the same cell, possibly one not listed here (an access with one address alternative outside its object); with `--smt2` on stderr |
| `seam.alias.open.<kind>: <n>` | `--seam-stats`: the alias questions the rewriter left to the solver, IS\_OVERLAP terms of the query; kind all, same-object, diff-object, one-unknown, both-unknown: what the views of the two pointers say, per leaf pair of an ite pointer, the least decided pair (in that order, diff-object first); many-leaves: more pairs than the decisions look at; same-object: also the offset compares one-object questions reduce to |
| `seam.alias.open-pairs.<kind>: <n>` | `--seam-stats`: the leaf pairs of the IS\_OVERLAP questions, by kind |
| `seam.alias.open-memop.<kind>: <n>` | `--seam-stats`: the open in-tests (idx - d) &lt;u n of reads over memset / memmove / memhavoc terms, one per leaf pair left open; kinds as above, of the read and destination pointers |
| `seam.alias.same-object-reduced: <n>` | `--seam-stats`: one-object alias questions asked, decided or not |
| `seam.ptr.from-bits-left.<kind>: <n>` | `--seam-stats`: loaded pointers no rule resolved, by what they hold |
| `seam.rewrite-time: <seconds>` | `--seam-stats`: the part of vc-time spent in the rewriter: the thesis' pre-processing |
| `seam.simplify-time: <seconds>` | `--seam-stats`: the final pass of the normalization over the side conditions and the query, also part of vc-time |
| `vc.<phase>-time: <seconds>` | `--seam-stats`: the parts of vc-time, in order: setup (factory, names, SeaOpSem), encode (genVc; of it vc.exec-time the ops and vc.join-time the block guards, edges and block arguments), simplify-sides, mkquery, simplify-query, solver-term (the boundary: store-maps expanded, memory-operation terms translated), unique-names, ackermannize |
| `seam-trace: id=<n> rules=<r,...> premises=<A-SEP,A-NULL,A-NOWRAP,LAYOUT,ALIGN,PTR-INDEX\|none> op=<kind> [loc=<file:line:col>] lhs=<node id> rhs=<node id>` | `--seam-trace`, stderr; then seam-trace-lhs: / -rhs: with the printed terms, cut at 400 characters |
| `seam-check-invalid: id=<n> rules=<r,...> premises=<p> op=<kind> loc=<loc>` | `--seam-check`: one invalid firing (the solver found an input where the rule's result differs from its input; exit 5), then its `seam-check-lhs:`, `seam-check-rhs:` and `seam-check-smt:` lines |
| `seam-check-lhs: <term>`, `seam-check-rhs: <term>` | the two sides of an invalid or premise-false firing |
| `seam-check-smt: <line>` | the SMT-LIB of the failed check: sat means the rule's result differs from its input |
| `seam-check-unknown: id=<n> rules=<r,...> [reason=rlimit]` | timeout, rlimit or solver unknown |
| `seam-check-unknown: id=<n> rules=<r,...> reason=premise-unknown [premise-reason=rlimit]` | the premise's satisfiability is undecided: the validity query is not run; counted unknown (failed for a fill expansion within the cap), never valid |
| `seam-check-covered: id=<n> rules=<r,...> bytes=<n> theorem=<name>` | `--seam-check`: a row.mfill-expand firing of a fill over 64 bytes, covered by the named theorem, not checked |
| `seam-check-failed: id=<n> rules=<r,...> bytes=<n> reason=unknown\|premise-unknown` | `--seam-check`: a fill expansion of at most 64 bytes the solver did not prove (unknown) or whose premise's satisfiability is undecided (premise-unknown); exit 5, as invalid |
| `seam-check-cost: id=<n> rlimit=<n>\|- time=<s>` | `--seam-check-cost`: per checked firing, valid or not, before its other lines; the query's z3 rlimit count, the unit of `--seam-check-rlimit`, `-` for another backend; the premise's satisfiability check is not counted; none for a reason=premise-unknown firing |
| `narrow-check: indices=<n> checked=<n> valid=<n> invalid=<n> unknown=<n> unexpressible=<n> not-narrowed=<n> syntactic=<n>` | `--seam-check` or `--narrow-check` with `--narrow-offsets`: per narrowed index i = base + S, the premise bound S &lt;u 2^k under the layout and inBounds(a, 1) of each read address a: syntactic when a premise conjunct is the bound (counted), else z3, rlimit `--narrow-check-rlimit`; proves A-INB =\> S \< 2^k, never A-INB. That i' = i then is the LowBits lemma (unit test, proved in seam-lean; not checked per run). invalid: exit 5, narrow-check-invalid: index=\<term\> k=\<k\>; narrow-check-unknown: index=\<term\> \[reason=rlimit\], narrow-check-unexpressible: index=\<term\> why=shape\|premise (`--narrow-check`: exit 7); narrow-check-not-narrowed: index=\<term\>, eligible but not narrowed by the lowering |
| `check-retried-run: begin (<reason>)`, `check-retried-run: end` | around the `seam-check*` and `narrow-check*` lines of a run that sea-vc made again in a weaker mode for `<reason>` (as in the `(fallback: ...)` note of `seam.premises: off`); only when that run has an invalid firing or index, which counts for the exit status (5). The lines of any other retried run are not printed: its open checks say nothing about the answer ([Exit status codes](../agents/sea-vc/status.md#after-a-retry)). The `eq-audit*` lines of a retried run are never printed. |
| `seam.<counter>: <n>` | `--seam-stats`, before `result:` (with `--smt2` on stderr): rule-calls, rules-fired, cache-hits, ..., and seam.rule.\<rule\>: the times each rule fired (row.store-hit, row.store-skip, cmp.diff-base \[A-SEP\], cmp.same-base, add.normalize, ...); every rule behind a decision is counted, not only the first; seam.rule.premise.a-sep / a-null / a-nowrap: the rewrites that depend on each (as assume.a-\*: seam=), seam.rule.arm.skip-diff-base: the ARM skips across two bases |

<a id="lines-of-slow"></a>

### Slow runs and blowups

| line | meaning |
|---|---|
| `vc.dag-size: <n>` | `--dag-stats`: distinct nodes of the query the solver gets; with `--smt2` on stderr |
| `vc.dag-op: <op> <n>` | `--dag-stats`: distinct nodes per operator |
| `rwbench.<key>: ...` | `--x-rewrite-bench=N`, hidden: the `--simplify` rules timed on the query before `--vc-canonical-sums`; docs/design/Arena.md |
| `arena.<key>: ...` | `--x-arena-compare`, hidden: the arena BV slice against the current rewriter at the same point; verdict `identical\|ac-order\|order-cascade\|differ`; `--x-arena-policy=port\|dag\|reject`; `--x-arena-no-revisit`, `--x-arena-no-fanout-revisit`, `--x-arena-no-lookahead`, `--x-arena-no-group-fixpoint`, `--x-arena-defer=0\|1\|2`, `--x-arena-ties=id\|term\|walk`: the dag scheduler switches; arena.rows: total= live= killed= edges=, the arena's table at the end; sea-rewrite-bench `--agent` lists the keys |

## JSONL

`--format=jsonl` prints every stdout line as one JSON object:

```json
{"kind":"<kind>", "<field>": "<value>", "text":"<the text line or lines>"}
```

`text` is the text rendering, so `jq -r .text` gives back the text output.
Integers are JSON numbers below $2^{53}$ and decimal strings above;
addresses (`base`, `addr`) are numbers too. Field order is stable.
Diagnostics are records on stdout too (below). `--agent` prints its guide
as text whatever the format.

```console
$ sea-vc double-bad.mlir --format=jsonl | jq -c 'select(.kind=="nondet" or .kind=="replay")'
{"kind":"nondet","site":0,"callee":"nondet_u32","width":32,"value":10,"text":"nondet: site=0 callee=nondet_u32 width=32 value=10"}
{"kind":"replay","status":"assert-failed","at":"double-bad.mlir:8:9","loc":"loc(\"double-bad.mlir\":9:3)","op":"double-bad.mlir:9:3","text":"replay: assert-failed\nreplay: assert-at: double-bad.mlir:8:9\nat: loc(\"double-bad.mlir\":9:3)\nreplay: assert-op: double-bad.mlir:9:3"}
```

The record kinds of `sea-vc`:

| kind | fields |
|---|---|
| `diag` | `level`, [`tag`], `message`, [`loc`], [`notes`], [`count`, `first`]: a diagnostic ([Diagnostics](#diagnostics)) |
| `stat` | `key`, `value` (a number when the text is one), and one field per `k=v` of the line: every `key: value [k=v ...]` line that has no kind of its own (`vc-time`, `seam.*`, `vc.ackermann-*`, `seam.premises: value=assumed accesses= conditions=`, `seam.out-of-object: accesses= object= ...`, `seam-check: firings= ...`, `vc.ptr-companion: loads= ...`); a field named `kind`, `text` or `value` twice gets a `_` suffix; `BRUNCH_STAT` lines have `"brunch": true` |
| `line` | `text` only: a line not of the form `key: ...` |
| `config`, `config.source`, `config.option`, `config.choice` | `--show-config` only, which prints no other record but `diag`: [Config files](../agents/sea-vc/config.md#output) |
| `lemmas` | `count`, `applies`, [`axioms`, `instances`, `scope` (`module`)] ([Lemmas.md](../design/Lemmas.md)) |
| `program` | `name` |
| `object` | `id` (the segment name, `<seg>`), `symbol` (the query constant, `obj.<id>`: the text's `name=`), `order`, `objkind`, `base`, `size`, `align` |
| `result` | `value` (`sat`\|`unsat`\|`unknown`\|`none`), [`reason`] (`unknown` only: `replay-impossible`, a `sat` whose model the interpreter cannot run or finish (step limit); `uf-unconfirmed`, `--fp-math=uf`: run B (the values the ops' declarations allow) does not fail the assert, status 10; `uf-axiom-violated`, status 4; the text line stays `result: unknown`) |
| `nondet` | `site`, [`ctx`] (a string, `[3,0]`), `callee`, `width`, `value`, [`part`] (`--split-asserts`: the part whose model it is) |
| `memread` | `site`, [`ctx`], `addr`, `width`, `value`, [`obj`, `off`] (the object id and the cell's offset in it; text `obj=&<obj>[<off>]`), [`part`] (as `nondet`) |
| `replay` | `status`, [`at`, `at_inlined`, `at_name`] (assert-at), [`loc`] (`at:`), [`op`, `op_inlined`, `op_name`] (assert-op), [`assert_ctx`] (a string, `[3,0]`: `assert-ctx:`, the unroll context of the failing assert's copy), [`path`] (an array, most recent first), [`path_inlined`], [`message`]; one record for the `replay:` / `at:` / `message:` lines (its `text` has several lines) |
| `validate` | `checked`, `mismatches`, `dontcare` |
| `premise` | `status` (`failed`), `name`, [`size`, `room`] (`null`: not found), `at`, [`at_inlined`, `at_name`] (`premise.failed`), [`part`] (`--check-inb`) |
| `reach` | `id`, `status`, `op`, [`via`, `by`] (decided by a run), [`reason`], [`replay`], [`run`] (`real`: run B's memory error, `--fp-math=uf`), [`inb`], [`mismatches`], [`witness`], [`uf`] (`real`\|`model`, `--fp-math=uf`), `time`, [`at`, `at_inlined`, `at_name`], [`site`, [`of`], [`cond`, `next`]] (`--reach`; `reach.config`, `reach.summary` and `reach.runs` are `stat` records) |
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
| `check-inb` | `checks`, `static`, `left`, `zero_length` (`--check-inb`) |
| `check-inb.solver` | `solver`, `reason` (`default`\|`--solver`\|`--z3-<option>`\|`no yices in this build`), `ro_arrays` (`uf`\|`array`), `ro_arrays_reason` (`default`\|`--ro-arrays`\|`--z3-logic`), [`fp_parts`, `fp_solver`] (the parts with FP terms that run with `fp_solver`, z3, instead of the default Yices; only when there are some) |
| `check-inb.range-fold` | `mode` (`on`\|`check`), `checks_folded`, `icmp`, `addr`, `bool`, `select`, `assert_facts`, `wrap_flags`, `checks` |
| `check-inb.split` | `folded` (checks the optimize stages removed before the split), `parts`, `trivial` (folded to true in their own optimize: not run), `to_solve` |
| `check-inb.ptr-meta` | `addr` (`off`\|`check`), `checked`, `unchecked`, `aligned_ptr_writes`, [`root`, `int_writes`, `partial_ptr_writes`, `intact`, `unwritten_loads`] (`--ptr-meta-addr=check`, or unchecked queries with `--ptr-meta-root=zero`) |
| `check-inb-dir` | `path` (a kept job directory: `--check-inb-dir`, `--check-inb-keep`, `--vcgen-only`) |
| `check-inb.manifest` | `path`, `parts` (`--check-inb --vcgen-only`: the parts and `manifest.json` written, none run; `result: none`) |
| `check-inb.part` | `part`, `id`, `at`, [`at_inlined`] (an array of call sites, innermost caller first: an inlined access only), [`ctx`] (a string, `[3,0]`: the unroll context of the part's assert, only when it has one), `result`, `status`, `time`, [`solve_time`], [`fail_at`], [`fail_at_inlined`] (as `at_inlined`), [`error`] (a failed part: its error kind, `-` without one), [`solver`] (a part with FP terms run with z3 instead of the default Yices); one per part, as it ends. A part not started (`--check-inb-max-time`): `result` `skipped`, `reason` `max-time`, no `status` or `time` |
| `check-inb.part-error` | `part`, and the fields of the failed part's first `diag` record of level error: `level`, [`tag`], `message`, [`loc`], [`notes`]; `message` only (its first stderr line naming an error) for a part without one |
| `check-inb.parts` | `total`, `unsat`, `sat`, `unknown`, `other`, `skipped`, `premise`, `median_time`, `max_time`, `solve_time` (summed over the parts), `time` |
| `check-inb.part-diags` | one field per diagnostic kind (tag) of the parts' `diag` records: the number of parts that reported it |
| `check-inb.discharges` | `premises` (`a-inb a-sep a-null[ a-nowrap]` or `none`; `a-nowrap` only when every object is below 2^(w-1) units), `under` (the assumptions the result rests on: the parts' `assume.*` names in effect but the discharged premises, `addr0-is-null` (the job's placement), the job's `*-assume` warning kinds, `memhavoc-null-noop` when a check passed for null or a memhavoc was guarded for it, `ptr-meta-intact` / `ptr-int-copy-inb` when a check rests on the loaded pointer metadata; comma-separated, or `none`) |
| `split-asserts.split`, `split-asserts-dir`, `split-asserts.manifest`, `split-asserts.part-error`, `split-asserts.parts`, `split-asserts.part-diags` | as the `check-inb` records of the same name (`--split-asserts`) |
| `split-asserts.part` | `part`, `at`, [`at_inlined`] (an array of call sites, innermost caller first: an inlined assert only), [`at_name`] (the location's name), [`conjunct`] (a string `i/n`), [`ctx`] (a string, `[3,0]`: the unroll context of an assert `--unroll` copied), `assumed` (not with `folded` `split`), `result`, `status`, `time` (not with `folded`), [`solve_time`], [`fail_at`], [`fail_at_inlined`] (as `at_inlined`), [`error`], [`folded`] (`part`\|`split`: settled before any solver), [`solver`] (a lemma's part run with its engine) (`--split-asserts`). A part not started (`--split-asserts-max-time`): `result` `skipped`, `reason` `max-time`, no `status` or `time` |
| `split-asserts.assumed` | `part`, `at` (an array of locations; `--split-asserts-log`), [`at_inlined`] (an array per location of its call sites, empty for one not inlined; only when one was, as `path_inlined`), [`at_name`] (an array of the locations' names, `""` for one without; only when one has a name), [`at_ctx`] (an array of the asserts' unroll contexts, `""` for one without; only when one has one), `parts` (an array: the number of the part that checks each) |
| `split-asserts.under` | `under` (comma-separated, or `none`) |
| `split-asserts.only` | `part`, `asserts`, `unchecked` (`--split-asserts-only`) |
| `terms` | `text`: the query as a term file (`--terms`); the statistics follow as records on stdout (text mode: stderr) |
| `unroll-cuts` | `status` (`unreachable`\|`reached`\|`unknown`\|`error`), `cuts`, `reached`, [`folded`] (`--reach`: cuts erased with their dead blocks, no target; unreachable), [`incomplete`] (`unknown`\|`error`: a later round stopped the check), [`uf_model`] (`--fp-math=uf`: reached cuts marked `uf=model`) (`--unroll-check-cuts`); after the `unroll-bound-reached` records; the jobs' ledger lines before them (the last round's; none under `--reach`): `stat` records, key `unroll-cuts.<key>` (text `unroll-cuts.<line>`) |
| `unroll-bound-reached` | `head`, `ctx`, [`uf`] (`model`: reached with the model's tables under `--fp-math=uf`, or of a `sea.uf` function) (a reachable cut; one per cut) |
| `summary-cex` | `value` (`unconfirmed`), `loops`, [`uf`] (`model`: the sat depends on the model's table of an uninterpreted function) (`--summarize-loops`: a confirmed `sat` of a summarized program, or one run B does not confirm; then `result: unknown`, status 10) |
| `uf-cex` | `value` (`confirmed`\|`unconfirmed`\|`model`); confirmed: `path` (`same`\|`diverged`), [`table`] (the bounded math functions whose non-reference values run B took, comma-separated); unconfirmed: `diffs`, `status` (run B's status) (`--fp-math=uf`); [`model_only`] (the `sea.uf` functions whose table values the run took, comma-separated); [`part`] |
| `fnval` | `fn` (the `sea.uf` symbol, or on a confirmed `sat` under `--fp-math=uf` a bounded math op's function `sea.fp.<op>.<type>.<mode>.ulp<n>` whose value run B took other than the reference), `arg` (a string: the argument bits, unsigned, comma-separated), `value` (bits, unsigned), `origin` (`model`\|`default`), [`floats`] (an argument or the result is a float), [`part`] (`--split-asserts`); relayed by `--unroll-check-cuts` as `unroll-cuts.fnval` |
| `uf-cex-at` | `at` (+ `at_inlined`, `at_name` as for other locations): the assert run B fails, `path=diverged` only |
| `uf-value` | `fn` (the op's short name: `exp`, `log`, `rsqrt`, `sqrt`, `reciprocal`), `type`, `arg`, `model`, `real` (bits, unsigned), `floats`, `real_floats` (the float forms), [`ulp`, [`steps`]] (a bounded op) (`--fp-math=uf`, before an unconfirmed `uf-cex`) |
| `uf-axioms-consistency` | `value` (`consistent`\|`vacuous-with-axioms`\|`vacuous`\|`unknown`\|`error`), `time` ([above](#text)) |
| `print` | `path` (`scope.tag[.leaf\|[i]]`), [`scope`], [`at`], [`at_inlined`], [`at_name`], [`depth`] (tree), and the value: `type` (`iN`\|`f32`\|`f16`\|`bf16`\|`ptr`\|`addr`), integers `fmt` + `value` (signed for `fmt` `s`), floats `fmt` (`auto`) + `value` (a string: `1.5`, `-0`, `inf`, `nan`) + `bits` (hex), pointers `obj` + `off` [+ `state` `end`\|`oob`\|`freed`], addresses `addr` [+ `obj`/`off` with provenance, else `near`/`near_off` for a `~obj[off]` hint], `repr` (the value's text: `100 : si64`, `&heap.3[0]`); `error` (`dangling`\|`stale`\|`pointer-bytes`\|`not-a-pointer`) + `ref`, `unknown` (`?`), `default` (model default) when they apply ([Counterexample notation](print.md), [Counterexamples](../agents/sea-vc/replay.md)); [`part`] (`--split-asserts`: the part whose model it is; also on `print.*` records) |
| `print.mem` | (hexdump header) `path`, `obj` + `lo` + `hi` (or `addr_lo`/`addr_hi` without provenance), `bytes` (hex, `00` where unknown), `unknown` / `default`: `[[lo,hi),...]` byte ranges, `repr` |
| `print.mem.row` | `path`, `row` (one hexdump row as text) |
| `print.scope` | `path`, `tag`, `depth` (`--print=tree`) |
| `print.object` | `id`, `objkind`, `size`, [`label`], [`at`], [`at_inlined`], [`at_name`], [`base`], [`freed`] |
| `print.note` | `message` |
| `print.truncated` | `count` |

An object has the same id in every record: its print name (`stack.1`,
`heap.3`, `global.g`) in `object.id`, `print.object.id`, and `obj` of
`print`, `print.mem`, `memread`, `mismatch` and `ptrint`. Join records on
it. The `*_inlined` fields are arrays of `file:line:col` strings, the
entry function's call last; `path_inlined` is parallel to `path`, with
`[]` for an entry that was not inlined. Each location field is present
only when it applies. An `i1` printed with `fmt` `auto` has a JSON
boolean as its `value`.

The record kinds of `sea-run` (the print kinds are those above):

| kind | fields |
|---|---|
| `program` | `name` |
| `nondet` | `site`, [`ctx`] (a string, `[3,0]`), `callee`, `width`, `value`, `origin` (`input`\|`zero`\|`random`) |
| `memread` | `site`, [`ctx`], `addr`, or `obj` + `off` for a cell of an abstract memory (no address), `width`, `value`, `origin`, [`obj` + `off`] (a placed cell in an object; text `obj=&<obj>[<off>]`) |
| `fnval` | `fn`, `arg` (a string, comma-separated bits), `value`, `origin` (`input`\|`zero`\|`random`\|`fuzz`), [`floats`]: a value of a `sea.uf` function the run took, or a value of a bounded math op other than the reference (`fn` its function, `sea.fp.<op>.<type>.<mode>.ulp<n>`; [FpMath.md](../design/FpMath.md), 6.2) |
| `fnrows` | `overridden` (functions, comma-separated), `agree`, `differ`, `unused`: with `--link-override-uf`, per run that was given rows `fn.<f>@<args>=<v>` of a function a definition replaced; each row is compared with the body's value at its argument when the run reaches it (`unused`: not reached); text `fnrows: overridden= agree= differ= unused=` |
| `fp.table` | `fn`, `rows` (distinct arguments), `input` (values from rows), `random` (drawn by `--missing=random`): per bounded math function the run executed (text `fp.table: fn= rows= input= random=`) |
| `fp.env` | `env` (`nan=canonical denormal=ieee fp_to_int=saturate`: the FP environment of a run that executed an op depending on it, [floating point](../design/FloatingPoint.md)) |
| `value` | (`--trace`) `def` (the op name, or `block-arg`), `loc`, `type`, [`value`], [`ptr`] (the pointer token) |
| `status` | `status`, [`loc`] (`at:`), [`at`, `at_inlined`, `at_name`] (assert-at), [`op`, `op_inlined`, `op_name`] (assert-op), [`assert_ctx`] (a string, `[3,0]`), [`path`] (an array) [`path_inlined`], [`box_all_false`, `box_all_op`, `box_all_op_inlined`, `box_all_op_name`], [`reached`, `reached_at`, `reached_at_inlined`, `reached_at_name`] (a `memory-error`), [`message`], [`deferred`, `deferred_kind`, `deferred_at`, `deferred_at_inlined`, `deferred_at_name`] (a run that went past a violation); one record for the `status:`, `at:`, `assert-*`, `reached:`, `message:` and `deferred:` lines (its `text` has several lines) |
| `cover` | `hits`, [`at`, `at_inlined`, `at_name`] (a `sea.cover` the run reached with its condition 1) |
| `reach` | (`--reach-targets`) `id`, `status` (`reached`\|`not-reached`), `op`, [`by`], [`witness`], [`at`, `at_inlined`, `at_name`]; `reach.summary` is a `stat` record |
| `stat` | `key`, `value`: `steps`, and the `fuzz.*` lines (their `k=v` fields too; `fuzz.blocked`: `sites` and `cond` as strings) |
| `diag` | as for `sea-vc` ([Diagnostics](#diagnostics)) |
| `response`, `error`, `summary` | `--fuzz-serve` ([Driving the fuzzer from Python](fuzzing.md#driving-the-fuzzer-from-python)) |

The `--agent` guide of `sea-run` is text whatever `--format` says.

### Diagnostics

Under `--format=jsonl` every diagnostic of `sea-vc` and `sea-run` is a
`diag` record on stdout: the warnings and errors (`Warning: ... [kind]`,
`Error: ... [kind]`), the summary of repeated warnings at exit, the
tool's own errors (`sea-vc: <message>`), the MLIR errors the default
handler prints (`<loc>: error: <message>`, parse and verifier errors),
the `--widen-memory-report` remarks, and the diagnostics of a job that
sea-vc runs and relays (`[unroll-cuts.<kind>]`). An agent finds the
errors of a run with
`jq -c 'select(.kind=="diag" and .level=="error")'`.

```json
{"kind":"diag","level":"error","tag":"vc.split-target","message":"<first line>","notes":["<line 2>","<line 3>"],"text":"Error: <first line>\n<line 2>\n<line 3> [vc.split-target]"}
```

| field | meaning |
|---|---|
| `level` | `error`, `warning` or `remark` |
| `tag` | the diagnostic's kind, as printed between `[` `]` (with a relayed job's prefix: `unroll-cuts.<kind>`); absent for a diagnostic without one (a tool error, an MLIR error). Not `kind`: that names the record |
| `message` | the first line of the message, without the `Warning: ` / `Error: ` / `<tool>: ` / `<loc>: error: ` prefix and without the ` at <loc>` and ` [<tag>]` suffixes |
| `loc` | the location printed after ` at ` (a `loc(...)` string), or the location of an MLIR error; absent without one |
| `notes` | the following lines of a multi-line message, as printed (indentation kept); absent for a one-line message |
| `count`, `first` | the summary of a warning that occurred more than once (`count`: how often; `first`: the location of the first, absent without one); its `message` is the summary text after `Warning: ` |
| `text` | the text format's rendering: the exact lines the text format prints on stderr, without the final newline |

Ordering: a diagnostic is written when it is reported, between the
records before and after it, so a record of stdout and the diagnostic it
caused stay in the order the run produced them (the text format flushes
stdout before each diagnostic for the same reason). The summary of
repeats comes last, at exit. A relayed job's diagnostics come where the
job's run ends, before the records built from its output.

`jq -r .text` of the records that are not `diag` gives the text format's
stdout; of the `diag` records, its diagnostics on stderr. The text
format is unchanged: diagnostics stay on stderr there.

The format holds from the start of a run. A tool reads `--format` from
its command line before it reads its `--config` files and parses the
options, so the error of a `--config` file (`vc.config-not-found`,
`vc.config-read`) and a usage error are records too. A `--format` in a
`--config` file applies once that file is read (to a later file's error
and to the usage errors); one on the command line wins over it. Of
several, the last wins: `--format=jsonl` and `--format jsonl` (one dash
or two) count alike; options after `--` are not read for it, nor, but by
`sea-vc`, those in a response file (`@file`). A `--format` taken as the
space-separated value of another option (`--log-file --format jsonl`) is
still read as `--format`.
A usage error (an unknown option, too many positional arguments, a
response file cl cannot expand (recursive)) is one record of level
`error` without a tag: `message` is cl's first line without `<tool>: `,
`notes` its other lines and the pointer to `--help` and `--agent`. When
one command line has both a usage error and an option value error, the
record names the first, and the value error stays on stderr.
Options that do not go together, or a value an option does not take, are
a record of level `error` for each broken rule, with a tag when the rule
has one; the input is not read.

What stays on stderr as text under jsonl: an option's value error, which
LLVM's command-line parser prints itself (`sea-vc: for the --print
option: Cannot find option named 'x'!`, `requires a value!`; a record
of level `error` follows, `message` `invalid command line: the option's
error is on stderr`); `--help`, `--version` and `--agent` guide errors;
log events (`--log`, `SEA_LOG`;
they have a jsonl form of their own, on stderr or `--log-file`,
[Logging](logging.md)); the `--mlir-timing` report; the debug lines of a
pass (`sea-dump-loops{format=wto}`); messages a solver library prints
itself; and a crash: an assertion failure, an LLVM fatal error, the
internal errors printed right before an abort, and a signal's stack dump.
A job's diagnostics are relayed first (records, or their text on stderr
in the text format), then the rest of its stderr (logs, a crash) as it
is: with logs on, a text run's stderr shows the job's diagnostics before
its log lines.

The parts of `--check-inb` and `--split-asserts` run with
`--format=jsonl` on their command line, so every diagnostic of a part is
a `diag` record, those of its `parts.cfg` included. The job reads them
from the records alone (`*.part-diags`: the tags of the parts' `diag`
records; `*.part-error`: a failed part's first `diag` record of level
`error`, whole); it does not scan a part's stderr for kinds. A part's
stderr keeps what stays text (above: logs, a crash). A part without an
error record (a crash) gets its first stderr line that names an error as
its first error.

## BRUNCH statistics

`--brunch-stats` adds `BRUNCH_STAT <key> <value>` lines for tools that
collect results into tables: the result, the times, the exit status, the
in-bounds assumption, the `--ack-relax` outcome (`vc.ack-relax-stop`,
`-rounds`, `-kept`, `-conflicts`), with `--solver=arena` `arena.checks`,
`arena.rewrite-time`, `arena.solve-time`, `arena.nodes-before` and
`arena.nodes-after`, and with `--seam-stats` every SeaM counter. The
other output is unchanged. The benchmark harness runs with it.

## Exit codes

The exit codes of `sea-vc`, with every condition, the precedence and the
statuses under `--reach` and a split, are on
[Exit status codes](../agents/sea-vc/status.md). The other tools:

| tool | exit codes |
|---|---|
| `sea-run` | 0: the run ended, with any status but `error` or `memory-error`; 4: `memory-error` (with `--defer-memory-errors`: a memory-safety violation on a run that reached the end or a failing assertion; like `sea-vc`'s 4 (A-INB), plus double free and bad free); 1: error (bad input, a missing input value, an unsupported operation). `--fuzz`: 0 when the trials ran, assertion failures included; 4 when they found a memory-safety finding (`fuzz.memory-safety`, with `--defer-memory-errors`); 1 on a bad option or corpus file, or a failure that does not replay |
| `sea-opt` | 0: ok; 1: a parse, verifier or pass failure |
| `sea-seam-export` | 0: exported; 1: error, nothing on stdout; 3: exported, but some rule firings cannot be expressed |
| `sea-reduce-test test` | 1: interesting; 0: not interesting |
