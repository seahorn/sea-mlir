# sea-vc: Reachability of check sites

The details behind the `sea-vc --help` category `reach` and the workflow topics of `sea-vc --agent`, which point here. Sections: the reference text of the area, its commands with their notes, its output lines and jsonl records, and every option of the category with its full description (`--help` shows one line each). [sea-vc reference](index.md) lists the pages.

## Reference

<a id="reach"></a>REACH (--reach\[=checks\|blocks\]): the VC without the exit requirement and without the ban on sea.unreachable blocks; sea-split-at-checks gives each target a block right before it (no check site in it but its first op), and the query of a target is check-sat-assuming that block's guard (an assume before the target holds, one after it does not count). Not with --smt2, --vcgen-only, --sink-assumes, --ptr-companion=assume\|check. A model that breaks a promise of the stride rule (--ack-stride) reruns every query without it (warning vc.ack-stride-reach-retry; a counterexample does not rerun). The records are printed after the last query (--log=vc.reach:2 shows each as it is answered). Ids: file:line:col of the op (a block: of its first located op), call sites appended with @ (inlined-at), a position in the .mlir file by its basename, `unlocated#<k>` without a position, `#<n>` on a repeat; stable for one input and options. With --check-align / --check-ptr-index the merged assert of the promises is a target too. Under --seam each model also runs on the input program with its accesses checked (as for a counterexample): a run that leaves an object before the target is replay=memory-error (status 4); inb=undetermined: that run read a nondet memory cell and decided nothing. Witness headers say which program they replay on (lowered or input). Block ids: --reach also tags every block of the input (sea.block\_ids = \["\<n\>"\] on its terminator; the passes keep them: merged blocks hold both lists, a split tail is \<last\>.s\<k\>, a new block \<last\>.\<role\>\<k\>, an edge block \<a\>\>\<b\>); R\_T keeps them, and --smt2 on a program with them ends the query with `; sea.block-ids <guard> <id>,...` lines (query-diff's Skolem hints). A reachable block without ids: warning vc.block-ids-missing. Targets are those of the lowered program: a site the lowering removed (an assume of true, the code after an assume of false) is not listed; the folded assume of false is the sea.unreachable at its location. Reach sites: --reach tags every sea.assume / sea.assert of the input before any pass (sea.reach\_site = its position in program order; an input that has the attribute keeps its tags; a tag two checks share is error vc.reach-site). A target whose op carries one reports site=\<k\>: the input check it is (kept), or was (the sea.unreachable of a folded assume; the sea.assume sea-merge-asserts makes of an assert, reached once the assert holds). Checks the lowering made have none. Two lowerings of one input match targets by site (utils/cover-diff.py). With --reach-failures the failure of a tagged assert is a target too: a reach-site marker (op=sea.print of=sea.assert.fail site=\<k\>) in a block of its own, reached iff an execution reaches the assert with its condition false (sea-split-assert-failures; for a merged assert, sea-merge-asserts' landing block). A check of the constant true also has cond=true \[next=\<k\>\]: k is the site of the next target in its block, reached iff it is. Canonicalize (--lower) erases such a check; with --reach-keep-sites its marker (op=sea.print of=\<op\>) has cond=true (an input assert that folded to true); markers of jobs that drop the asserts (--check-inb, ...) have none.

```text
  reach.config: kind=checks|blocks solver=incremental|separate rlimit=<n>
                splits=<n> model-runs=0|1 order=program|deepest
                [query=0] [corpus=<n> fuzz=<n>]
  reach: <id> reachable|unreachable|unknown op=<sea.assume|sea.assert|
         sea.unreachable|block> [reason=cfg|rlimit|timeout|guard-free|
         no-query|...]
         [replay=reached|mismatch|memory-error|not-reached|error]
         [inb=undetermined]
         [mismatches=<n>] [witness=<file>] time=<s> at=<loc>
         [site=<k> [cond=true [next=<k>]]]
                                  (one per target, in program order;
                                  reason=cfg: no path from the entry;
                                  replay=reached: the model's run reaches
                                  the target, its values agree up to it)
  reach: <id> reachable op=<op> via=model-run by=<id> [inb=undetermined]
         [witness=<file>] time=0.000 at=<loc> [site=<k>]
                                  (no query: the replay of the model of
                                  target by= reached it; witness: that
                                  model's run)
  reach.summary: targets=<n> reachable=<n> unreachable=<n> unknown=<n>
                 queries=<n> time=<s> [model-runs=<n>]
```

<a id="model-runs"></a>MODEL RUNS (--reach-model-runs, default on): a sat model's replay is an execution; every target it reaches (about to execute the op) whose query is still to come is reachable via=model-run, under --seam only if the input program's run on the model reaches it inside every object (as for the model's own target). The cross-check stays: a clean run that reaches a target the solver answers unreachable is vc.reach-inconsistent. --reach-order=deepest (default) queries in reverse program order, so a deep target's model passes the targets before it; =program: in order. CONCRETE FIRST (--reach-corpus=\<dir\|file,...\>, --reach-fuzz=\<N\>): before any query the corpus files run, in order, then N fuzz trials (sea-run --fuzz mutations), on the program the targets are on (after the lowering and the splits), with the reach replays' interpreter options (sites by number: a nondet: line whose callee= is not the site's callee is warned interp.input-callee-mismatch, its value still used); the queries of the rest use a fresh solver each (--reach-incremental=false) unless --reach-incremental is given. A run that is about to execute a target's op reached it (its prefix is an execution with every earlier assume holding; what it does later does not matter):

```text
  reach: <id> reachable op=<op> via=run by=seed:<file>|trial:<n>
         [inb=undetermined] [witness=<file>] time=0.000 at=<loc> [site=<k>]
                                  (no query; by: the first run that reached
                                  it; witness: that corpus file, or with
                                  --reach-witness the trial's inputs)
  reach.runs: decided=<n> model-run=<n> solver=<n> cfg=<n> unknown=<n>
              trials=<n> seeds=<n> inb-violated=<n> time=<s>
                                  (after reach.summary; inb-violated: under
                                  --seam, reached only by runs that leave an
                                  object first, or leave one and reach the
                                  target by a location other ops share:
                                  left to the solver)
  The deciding runs' assumption uses are in the assume.* uses= lines.
```

R\_T (--reach-programs=\<dir\>; then exit, no query): per target T, the program the targets are on with every sea.assert dropped, T's block split before T and branching to `sea.assert false {sea.reach_target = "<id>"}; sea.halt`, every other sea.halt a sea.unreachable, unreachable blocks erased: BMC form when the input is (a target no path reaches: no assert, no halt left, statically safe). sea-vc on R\_T: sat iff T reachable; T's witness fails R\_T's assert in sea-run. Ids on R\_T: its assert has T's id (the sea.reach\_target attribute); R\_T's other targets are numbered on R\_T (#n, unlocated#k, and the sea.unreachable of each replaced halt is a target). R\_T of a --lower --seam run keeps symbolic-length memset / memmove: run sea-vc --seam on it.

```text
  reach.program: <id> op=<op> file=<dir>/reach-<k>.mlir at=<loc> [site=<k>]
  reach.programs: <n> dir=<dir>
  The seam.premises / assume.* lines are the assumptions the answers rest on, as
  for a verdict; the reach runs use the safety replays' interpreter options
  (--addr0-is-null, --memhavoc-null), and after reach.summary
  assume.addr0-is-null: uses=<n> / assume.memhavoc-null-noop: uses=<n>
  count their steps that rested on them. An unreachable check site is vacuity or dead
  code; a reachable one has satisfiable preconditions (on the premises
  under --seam). Errors: vc.reach-replay-mismatch, vc.reach-replay-not-reached,
  vc.reach-inconsistent (a replay that reached its own target, agrees
  with the model and stays in its objects reaches a target the VC answers
  unreachable): bugs, status 2; warning vc.reach-replay-memory-error.
  Status: 0 every target decided and every reachable one replayed to it;
  3 some unknown; 4 a replay stops at a memory-safety error before its
  target (the answer rests on the premises); 2 a bug as above; 1 error. Not a
  safety verdict.
```

## Commands

```text
  sea-vc p.mlir --lower --reach  # REACH: per check site (sea.assume,
                                 #   sea.assert, sea.unreachable = a folded
                                 #   assume of false) after the lowering, is
                                 #   its top reached by an execution on which
                                 #   every earlier assume holds? One query
                                 #   per target, each reachable one replayed
                                 #   (vacuity evidence; not the safety
                                 #   query: no result: line)
  sea-vc p.mlir --lower --reach=blocks  # the same per block
  sea-vc p.mlir --reach --reach-rlimit=300000000  # z3 resource limit per
                                 #   query (deterministic; over it: unknown
                                 #   reason=rlimit); --timeout bounds each
                                 #   query too
  sea-vc p.mlir --reach --reach-witness=<dir>  # each reachable target's
                                 #   inputs to <dir>/reach-<k>.txt (k = the
                                 #   target's position): sea-run <lowered
                                 #   program> --input-file=<file> reaches it
  sea-vc p.mlir --lower --reach --reach-corpus=<dir> --reach-fuzz=1000
                                 # CONCRETE FIRST: run the corpus files (e.g.
                                 #   an earlier --reach-witness dir) and 1000
                                 #   fuzz trials on the program the targets
                                 #   are on; targets a run reaches are
                                 #   reachable via=run, not queried; the
                                 #   solver answers the rest (--reach-seed:
                                 #   the trials' seed)
  sea-vc p.mlir --lower --reach --reach-programs=<dir>  # R_T per target T
                                 #   (every assert dropped, assert(false) at
                                 #   T) to <dir>/reach-<k>.mlir, then exit:
                                 #   sea-vc <dir>/reach-<k>.mlir is sat iff T
                                 #   is reachable (sea-opt
                                 #   --sea-reach-target="id=<id>": one R_T)
  sea-vc p.mlir --reach --reach-incremental=false  # a new solver per target
                                 #   with the guard asserted, a plain check
                                 #   (default: one solver, check-sat-assuming
                                 #   the guard; z3 answers that with its
                                 #   incremental core: cheaper sat answers,
                                 #   an unsat one can be much slower; with
                                 #   --reach-corpus / --reach-fuzz the
                                 #   default is =false, =true still applies)
  sea-vc p.mlir --reach --reach-model-runs=false  # every target queried
                                 #   (default: a model's replay decides the
                                 #   targets it reaches whose query is still
                                 #   to come, via=model-run)
  sea-vc p.mlir --lower --reach --reach-query=false --reach-corpus=<f>
                                 #   runs only: what the corpus reaches,
                                 #   every other target unknown
                                 #   reason=no-query (a witness of another
                                 #   lowering, utils/cover-diff.py)
  sea-vc p.mlir --reach --reach-order=program  # query in program order
                                 #   (default deepest: reverse program order,
                                 #   a deep target's model run passes the
                                 #   targets before it)
  sea-vc p.mlir --lower --reach --reach-failures  # also each tagged
                                 #   assert's failure (reached with its
                                 #   condition false): op=sea.print
                                 #   of=sea.assert.fail id=<id>.fail
  sea-vc p.mlir --lower --reach --reach-keep-sites  # canonicalize keeps a
                                 #   tagged check of true as a reach-site
                                 #   marker (sea.print, op=sea.print
                                 #   of=<op>), a target, instead of
                                 #   erasing it
  sea-vc p.mlir --lower --reach --reach-fold-facts  # also run
                                 #   sea-assume-fold and sea-prune-edges
                                 #   (off under --reach: they erase the
                                 #   checks they make constant and the
                                 #   blocks they make dead, and remove
                                 #   prefixes that block later, so targets
                                 #   disappear and reach sites change;
                                 #   exact for the safety query only);
                                 #   sea-opt --sea-vc-lower='reach=true
                                 #   reach-fold-facts=true' is its lowering
```

## jsonl records

The records of this area (`--format=jsonl`): `reach`, `reach.program`. Their fields: [Output formats and exit codes](../../reference/output-formats.md#jsonl).

## Options

The full descriptions; `sea-vc --help` shows one line each.

- `--reach=<value>`: Decide, per target, whether an execution reaches it with every earlier assume holding (one query per target; not the safety query, no `result:` line)
    - `=off`: the safety query (default)
    - `=checks`: every sea.assume, sea.assert and sea.unreachable after the lowering (--reach alone)
    - `=blocks`: every block after the lowering

    Details: instead of the safety query: for each check site (`sea.assume`, `sea.assert`, `sea.unreachable`) or each block of the lowered program, whether an execution reaches it with every earlier assume holding; one `reach:` line per target ([Output formats](../../reference/output-formats.md#reach))

- `--reach-rlimit=<n>`: z3's resource limit per reach query (0: none; deterministic, unlike --timeout); a query over it is `unknown reason=rlimit`

    Details: with `--reach`: z3's resource limit per query (deterministic); a query over it is `unknown reason=rlimit`; 64-bit, z3 enforces at most 4294967295 per query (a larger value is clamped, `vc.limit-clamped`)

- `--reach-witness=<dir>`: Write the inputs of each reachable target's replayed run to \<dir\>/reach-\<k\>.txt (sea-run --input-file syntax)
- `--reach-corpus=<dir|file>`: Before any reach query, run these corpus files (or every file of these directories; sea-run --input-file syntax, e.g. an earlier --reach-witness directory) on the program the targets are on; a target a run reaches is reachable via=run, not queried

    Details: with `--reach`: before any query, run these corpus files (an earlier `--reach-witness` directory, `sea-run --fuzz-out` files) on the program the targets are on; a target a run reaches is `reachable via=run`, not queried ([Concrete runs first](../../reference/output-formats.md#concrete-runs-first))

- `--reach-fuzz=<N>`: After the --reach-corpus runs, N fuzz trials (sea-run --fuzz mutations) before any reach query; targets they reach are not queried
- `--reach-seed=<n>`: The seed of --reach-fuzz (default 0)
- `--reach-programs=<dir>`: Write R\_T, the program with every assert dropped and an assert(false) at T (sea-opt --sea-reach-target), for each reach target T to \<dir\>/reach-\<k\>.mlir and exit: no query

    Details: with `--reach`: write R_T, the program with every assert dropped and an `assert(false)` at T, for each target T to `<dir>/reach-<k>.mlir`, and exit; `sea-vc` on R_T answers `sat` iff T is reachable ([R_T programs](../../reference/output-formats.md#r_t-programs))

- `--reach-incremental`: One solver for every reach query, check-sat-assuming the target's guard (default without --reach-corpus / --reach-fuzz); =false: a new solver per target, the guard asserted (default with them: the queries left are mostly unreachable targets)

    Details: with `--reach`: `false`, a new solver per target, with the target's guard asserted; `true`, one solver that checks each guard as an assumption. z3 answers an assumption with its incremental core, which finds a reachable target faster and can prove an unreachable one much more slowly. Default `true`, and `false` with `--reach-corpus` or `--reach-fuzz` (the queries left are mostly unreachable targets)

- `--reach-model-runs`: The replay of a reachable target's model decides every target it reaches whose query is still to come (via=model-run; default on)

    Details: with `--reach`: query every target. By default the replay of a reachable target's model decides every target it reaches whose query is still to come (`via=model-run`)

- `--reach-keep-sites`: With --reach: the lowering's canonicalize replaces a tagged assume / assert of the constant true by a reach-site marker (sea.print with its sea.reach\_site; inert in the VC) instead of erasing it, so the site stays a target (utils/cover-diff.py)

    Details: with `--reach`: the lowering's canonicalize replaces a tagged assume or assert of the constant true by a reach-site marker (`sea.print "<op>"` with the `sea.reach_site`; prints are inert in the VC) instead of erasing it; the marker is a target (`op=sea.print of=<op>`)

- `--reach-fold-facts`: With --reach and --lower: run sea-assume-fold and sea-prune-edges (off under --reach by default: everything stays visible). Exact for the safety query only: they can make checks constant (canonicalize erases them with their reach sites) and blocks dead (erased with their checks), and remove prefixes of executions that block later, so targets disappear and reach sites change; an opt-in for performance (docs/design/AssumeFold.md, docs/design/PruneEdges.md)

    Details: with `--reach` and `--lower`: run the fact folds `sea-assume-fold` and `sea-prune-edges`, which `--reach` leaves out by default (every target stays visible). They are exact for the safety query only: checks they make constant are erased with their sites, blocks they make dead with their checks, an assert made true loses its failure target, prefixes of executions that block later are removed so the reach sites change; an opt-in for performance ([Assume folding](../../design/AssumeFold.md#under---reach), [Edge pruning](../../design/PruneEdges.md))

- `--reach-failures`: With --reach: the failure of every tagged assert is a target too (op=sea.print of=sea.assert.fail, id \<assert id\>.fail): reached iff an execution reaches the assert with its condition false (utils/cover-diff.py)
- `--reach-query`: =false: no reach query; the --reach-corpus / --reach-fuzz runs decide what they reach, every other target is `unknown reason=no-query` (a witness of one lowering replayed on another, utils/cover-diff.py)
- `--reach-order=<value>`: The order of the reach queries
    - `=program`: program order
    - `=deepest`: reverse program order (default): a model's run passes through the targets before its own
- `--x-reach-plant=<string>`: Test only: plant a fault in --reach (skip-assumes, block-last, mismatch)
