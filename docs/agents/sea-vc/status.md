# sea-vc: Exit status codes

Every exit status of sea-vc, with every condition that gives it: the one
long-form reference. `sea-vc --agent=status` prints the table of codes,
meanings and next steps. No option belongs here: the options that make a
code possible are on the pages of their categories.
[sea-vc reference](index.md) lists the pages; the codes of the other
tools are in [Output formats](../../reference/output-formats.md#exit-codes).

<a id="status-codes"></a>

## The codes

| status | conditions |
|---|---|
| 0 | `unsat` (with `vc.goal-constant: true`, decided before the solver (folds or no reachable assertion), not by it), or `sat` confirmed by replay: the replayed run fails an assertion (with `sea.uf` calls: for the model's table of those functions, `uf-cex: model model-only=<f,...>`, a counterexample for that function, marked UF-dependent); with `--ptr-companion=check`, whose property is A-PTRINT and not the assertions, a split pointer load fails its guard (`seam.ptrint-violated` or `seam.ptrint-unstored`), whatever the run's status. Also 0 for an Ackermann inconsistency excused under `--ack-own` / `--ack-arm` (see 2) |
| 1 | error: bad input (e.g. `call.undefined`: a call of a sea.func declaration no `--link` side file defines; `input.top-level-op`: a top-level op other than sea.program / sea.func / sea.lemma / seaimp.proc; `lemma.job`: a module with lemmas and `--recover-asserts`, or a program whose lemmas were lowered before (`sea.lemmas`) and `--recover-asserts`, `--check-inb`, `--check-align` or `--check-ptr-index`; `lemma.lower`: lemmas without `--lower`; `lemma.axiom-no-uf`: an axiom that mentions no uninterpreted function; `lemma.trigger-requires`: a `trigger` axiom whose requires is not the constant true (its condition is `when`); `lemma.when-theorem`: `when` on a lemma that is no axiom; `lemma.engine-mismatch`: one query with a lemma whose `engine` is not `--solver` (run `--split-asserts`); `lemma.engine-unavailable`: a lemma's `engine` this sea-vc was built without; `link.side-op` / `link.symbol-clash` / `link.fp-env-mismatch` / `link.module-attr-mismatch` / `link.uf-defined` / `link.uf-mismatch`: a bad `--link` side file; `link.uf-axiom-mixed`: an axiom over a function `--link-override-uf` gave a body that also mentions an uninterpreted function; `vc.fp-solver` / `vc.fp-logic`: `sea.fp` arithmetic or conversions under a solver or `--z3-logic` that does not take FP terms; `vc.fp-op-unsupported`: without `--fp-math=uf`, `sea.fp.exp`, `sea.fp.log`, `sea.fp.rsqrt` and `sea.fp.sqrt` / `sea.fp.reciprocal` with a declared `ulp` bound, which only sea-run computes, [floating point](../../reference/output-formats.md#floating-point)), not in BMC form, unsupported operation, replay impossible: a `sat` of a program with a memory update without `inplace`, which the interpreter cannot run (error `vc.replay-impossible`, `result: unknown`, jsonl `reason` `replay-impossible`; the warning `vc.update-not-inplace` names such updates on every run, whatever the verdict), or a replay cut off by the interpreter step limit (same error and reason; e.g. a `sea.box.set` of many cells); a run that asks for a retry its mode does not allow (`vc.retry-unhandled`, a bug in sea-vc) |
| 2 | `sat`, but the replay disagrees with the model (a value differs, or the run shows no failure of the property: `vc.replay-no-failure`): a bug in the VC or the interpreter, or a load of an earlier memory version whose cell was clobbered (the in-place interpreter sees the new value, the VC the old one; counted as `interp.earlier-version-loads`). Also 2 when the model of the Ackermann lowering is not a function on an array (`vc.ackermann-inconsistent`), except under `--ack-own` or `--ack-arm` when every such pair is one the ownership drop (or ARM's premise classes: across bases, size 0) dropped and the replay fails the assertion with `mismatches=0`: then 0, with the warning `vc.ack-own-collision-excused`. Also 2 when the arrays rebuilt from the cells of `--simplify-ackermann` are not a function (`vc.ack-reduction-inconsistent`) |
| 3 | `unknown`, also a `--timeout` or a `--mem-limit`; a solve stopped at its time or resource limit is warning `vc.solve-timeout`, which names the limit, the query's size and mul / div / rem shape, and what to try |
| 4 | inconclusive: a `sat` whose replay breaks a premise. `--seam`: the replay leaves an object with the model's inputs: A-INB does not hold (A-SEP or A-NULL may: the check is of bounds, not of separation, so a run that only leaves into a gap is reported here as well, though it keeps A-NULL, and A-SEP unless another provenance reaches the same cell); the program has a memory-safety error (`seam.inb-violation: <message>`, `seam.inb-violation-at: <loc>`; the abstract program is run with the model's nondet values, and only a run that reads no nondet memory cell is the model's execution: otherwise `seam.inb-violation: undetermined (...)` and the replay's own status). `--replay-original`: the original program's run went past a memory-safety violation and did not fail the same assertion (`vc.replay-original-memory-error`). `--ack-stride`: the model puts executed reads whose constraint the stride rule dropped at one index, and the replayed run does not confirm the answer and breaks a GEP promise at an access, any access of the run (`vc.ack-stride-promise-broken`): the answer is that run; remove the promise (or all of them) and check again for a counterexample that keeps it; it takes precedence over 2 (`replay: no-clobber-violated`, a mismatch the Mem-SSA no-clobber claim explains, is printed too); as for A-INB, such a run can hide a VC bug. `--narrow-offsets`: the replay fails and a narrowed read's index differs from its narrowed index in the model (`seam.narrow-inb-violation`, `vc.narrow-inb-spurious`): a run that executes that load leaves its object. `--symbolic-size=assert`: the replayed run fails a premise assert, not the property (`premise.failed`, `vc.premise-failed`): an allocation's size exceeds its room; decided before `--replay-original` (the input program has no premise assert). Under `--check-inb` a part that fails one makes the job's status 4, its `premise.failed` line on the job's output. `--fp-math=uf` with axioms: the run with the real exp (run B, also of a `--reach` model) finds an axiom instance false (`uf.axiom-violated`: the answer rests on an axiom that is false for the function that run computes) |
| 5 | `--seam-check`: a rule firing is invalid (a rewriting bug) or premise-false: its SeaM premise is false on every execution (a provenance the rules got wrong, an access out of its object, which the A-INB job `--check-inb` finds, or a firing on a dead path). `--split-check`: a split level's cases are not exhaustive or the chosen case not exact. `--narrow-check`: a narrowed index whose obligation is invalid. The verdict is not to be trusted |
| 6 | `--replay-original`: `sat` confirmed on the lowered program, but the original program on the same inputs does not fail the same assertion (`vc.replay-original-mismatch`): the lowering changed what the program does, a bug in a pass, or a program whose behavior depends on placement (a pointer compare across objects). Not when the original fails, first, an assert whose condition holds a `sea.box.all` (it evaluates the claim whole, the lowered program at one index): `match=other-assert`, status unchanged |
| 7 | `--narrow-check`: a narrowed read index whose obligation is not proven (`narrow-check-unknown` / `-unexpressible` lines, `vc.narrow-check-unproven`): the narrowing is not discharged |
| 8 | `--max-nodes` or `--max-rss` exceeded in encoding or solving: `result: unknown`, then `budget: hit` with the census; the run stops there, also in a split or a `--reach` run. Not an answer of the solver (never after its `sat` / `unsat`) and not the `unknown` 3 of a timeout or memory limit ([Diagnosing a VC blowup](../blowups.md)) |
| 9 | `--unroll-check-cuts`: the query (with `--check-inb`: every part) is unsat within the unroll bound, or (`--reach`) a cut target is reachable, and some cut is reachable: one `unroll-bound-reached: head=<id> ctx=[...]` per cut, `result: unknown`; the bound was reached, not a bug, not unsafe (a path to the cut may still be blocked by an assume after it). The cut query's status 3 is 3 when no cut was reached before it, else 9 with `incomplete=unknown`; its other failures (1, 2, 4, ...) are the run's, in any round (error `unroll.cut-check`). Under `--fp-math=uf` a cut reached only with the model's tables is marked `uf=model` on its `unroll-bound-reached:` line (`unroll-cuts: ... uf-model=<n>`); status 9 also when every reached cut is `uf=model`: the bound is not discharged, whether run B (the values the ops' declarations allow) reaches the cut is open; with `sea.uf` calls a cut the job reaches with the model's table is `uf=model` too: reached for that function |
| 10 | `--summarize-loops`, or a program `sea-summarize-loops` made (not with `strip-markers`, whose output is a plain program), or one with a site at a context with `*`: a `sat` of the summarized program, confirmed on it, that is no run of the original: it reads the fresh values at `[*]`, fails a summary obligation, or fails elsewhere (not classified yet) (`summary-cex: unconfirmed`, `result: unknown`): the summary is wrong or too weak, or the program is unsafe; the `print: loop.<head>.*` lines show the values the failed obligation read; confirm by unrolling; `--fp-math=uf`: a `sat` whose replay with the model's values fails the assert, while run B (the values the ops' declarations allow) does not (`uf-cex: unconfirmed`, the `uf.value:` lines, `result: unknown`, jsonl `reason` `uf-unconfirmed`): the ops are abstract, the property may hold; with `--summarize-loops` also `summary-cex: unconfirmed loops=<n> uf=model` |
| 16 | Yices ran out of memory without `--mem-limit`: the library prints `Out of memory` on stderr and ends the process itself, so there is no `result:` line and the output may be incomplete. Not an answer. In a parts job (`--check-inb`, `--split-asserts`) the part has `status=16`; the job prints `result: unknown` and exits with 16. With `--mem-limit` it is status 3 (`mem-limit: hit`, `mem-limit-solver: yices`) |

## Precedence

5 takes precedence over 0, 2, 3 and 4, not over 1. 7 takes precedence
over 0 and 3. With `--ack-stride`, 4 takes precedence over 2.

<a id="after-a-retry"></a>

## After a retry

sea-vc runs again in a weaker mode after a `sat` under
`--ptr-companion=assume`, for a `--reach` model that breaks a GEP promise,
and under `--seam-out-of-object=fallback`. The checks of `--seam-check` and
`--narrow-check` count for the run that answers: a firing, fill expansion
(`seam-check-failed`) or index that a retried run left unknown,
unexpressible, not proven or premise-false gives no status; its warnings
(`seam.check-premise-false`, `seam.check-unexpressible`) are still printed.
An invalid one gives 5 whichever run found it: it is a bug. The parts of a
split add up.

<a id="with-reach"></a>

## With --reach

The status is not a safety verdict: 0 when every target is decided and
every reachable one replays to it; 3 when some target is `unknown`; 4
when a replay stops at a memory-safety violation before its target (the
answer rests on the premises); 2 for a replay that disagrees with the
model (`vc.reach-replay-mismatch`, `vc.reach-replay-not-reached`,
`vc.reach-inconsistent`: bugs); 1 for an error; 8 when a budget stops the
run (before the reach summary). Each takes precedence over the ones
before it in this list. With `--unroll-check-cuts`, a reachable cut
target makes 0 or 3 status 9 (9 over reach's 0 and 3, not over 1, 2 or
4).

## With a split

Under `--split*` the status is the verdict's (0 sat or unsat, 3
unknown); a part's status 1, 2, 4, 5 or 6 stops the split with that
status; 5 also for a failed `--split-check`.

## Which are bugs

Exit status 2 is a bug in sea-mlir, and so is a crash or a
`<pass>.postcondition` error. Exit status 5 means: do not trust the
verdict. With a `seam-check-invalid` (or `-failed`,
`narrow-check-invalid`) line it is a bug; with only
`seam-check-premise-false` lines it may also be an access that leaves its
object (the A-INB discharge job, `--check-inb`, finds it) or a firing on
a dead path. Exit status 6 is a bug in a pass of the lowering, unless
the program depends on where placement puts its objects. Reduce and
report them; do not interpret the verdict.
