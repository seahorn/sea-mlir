# Proof controls

An `unsat` says that no run of the program fails its assertion. It does
not say that the program has the runs you meant to check. An assumption
that contradicts the others, a loop that the unroll bound cuts short, or
an inductive cut with an infeasible body can remove those runs, and the
proof then holds vacuously. A proof can also check a property too weak to
catch the bugs it is meant to exclude. Controls are further jobs made from
the same harness. Their expected answers test the proof, not the code.

## Judging an answer

- A `sat` counts only when its replay fails the assertion and agrees with
  the model: `replay: assert-failed` and `validate: ... mismatches=0`
  ([Counterexamples](counterexamples.md)).
- An `unsat` holds under the assumptions the run reports, such as
  `assume.a-sep: seam=<n>` and `seam.premises: assumed`, and any
  `seam.out-of-object:` line.
- An `unsat` with `vc.goal-constant: true` was decided before the
  solver, not by it. With `cause=folded` every assertion is true as
  encoded: the lowering's folds decided it, which may use the program's
  facts (an assume that bounds a value, a load of a stored value), or it
  is true by identity (a value compared with itself). Check that the claim
  is the intended one. With `cause=no-assert` no assertion is reachable:
  the proof is vacuous (`vc.statically-safe`). Match the key at the start
  of a line: the cut query's line is `unroll-cuts.vc.goal-constant`.
- `unknown`, a timeout or a memory-limit stop never counts, for a proof or
  for a control.

## One failure site per harness

A control that expects `sat` is judged by where the replay fails:
`replay: assert-at` names the condition that failed. A harness that routes
every check through one assertion function keeps that location exact.
With several separate failure calls, the compiler can drop the location
of the one that fails, and `assert-at` then names an earlier operation
([Known limitations](../reference/limitations.md)).

## Vacuity twins

A vacuity twin is the proof's program with the claims off and an
`assert(false)` at the point where every path of interest ends, for
example at the end of the step. The expected answer is `sat` with a
validated replay: some run reaches that point.

- `sat` with a validated replay: the end point is reachable.
- `unsat`: no run reaches it. The proof is vacuous.
- `unknown` or a timeout: inconclusive.

A program with an inductive cut (below) needs a second twin, with the
`assert(false)` at the end of the cut loop body. The first twin can be
`sat` through the loop exit alone, a path on which the body never ran.

## Reach analysis instead of a twin

`sea-vc --reach --reach-failures` answers, for every assume and assert
site of the job, whether some execution gets there with the earlier
assumes holding. A twin answers once per job; `--reach` answers once per
site, so the site that is dead shows up by its location. With
`--reach-failures` the failure of each assert is a target too
(`<id>.fail`): `unreachable` for a proof, `reachable` for an expected
`sat`. A site the lowering folds away is not listed;
`--reach-keep-sites` keeps it as a target with `of=sea.assert`, which
marks a claim that was folded before the query. See
[Reach](../reference/output-formats.md#reach) for the output.

```sh
sea-vc job.mlir --lower --seam --reach --reach-failures --reach-keep-sites
```

A site is reachable when an execution gets to the top of the assume, not
when it gets past it. Two cases need a cover goal, `sea.cover %c`, which
is a target reached when an execution gets to it with `%c` true. A cover
changes nothing in the program: it never blocks a run and never changes
the verdict, and the safety query ignores it (`covers: ignored=<n>`).
`--reach` alone has the cover targets; `--reach=covers` has only them.

- A nondet pick among facts inside one assume. The assume is reachable
  through the other facts, so a fact whose domain is empty is not seen.
  A cover of the pick right after the assume is: for
  `assume !(pick == 0) or dom0` with an empty `dom0`, the cover is
  `unreachable`.

  ```mlir
  sea.assume %facts loc("facts")
  sea.cover %pick0 loc("pick0")   // %pick0 = (pick == 0)
  ```

  ```text
  reach: job.c:12:3 unreachable op=sea.cover ... name=pick0 site=1
  ```

- A value that is always the trivial one, such as a tag check
  `tag == 0 or tag == mine` where the metadata read always returns 0.
  The check is reachable with that value. A cover of the non-trivial
  value, `sea.cover %tag_set` with `%tag_set = (tag != 0)`, is
  `unreachable` when the value is never there, so the checks that compare
  it never see the case they were written for.

A run that gets to a cover with `%c` false does not reach it: the model
runs, `--reach-corpus` and `--reach-fuzz` count a cover only with `%c`
true. `--reach-only=<selector>` asks about some targets only, by
`name=`, `at=`, `site=` or `id=`: `--reach-only=pick0`.

A hard job can leave targets `unknown`. Run every target with a budget
(`--reach-rlimit`), then rerun the unknown ones by id with other options
(`--reach-only=id=<id> --reach-incremental=false`), or write their
programs with `--reach-programs` and run each one as a job.

An empty `sea.box.all` range is seen: the lowering makes a block and an
assume for it, and these are unreachable (`--reach=blocks` lists the
block).

`--reach-incremental=false` can be much faster. The default
runs one solver and checks each target under assumptions; with `false`
each target gets a solver of its own. As an example, on a job built from a
sum of 16 terms read from a read-only memory
(`--lower --seam --reach --reach-failures`), the default did not finish
the second query in 60 s, and `--reach-incremental=false` finished both
in 2 s. Time both modes when the reach run is the slow part.

## Reach jobs

A reach job asks whether a condition that the proof should cover, such as
"an increment overflows the window", happens on some run. Write it as a
cover at the point of interest, `sea.cover %overflow`, and run the job
with `--reach` (or `--reach=covers`): `reachable` with `replay=reached`
shows a run in which the condition holds there, and the other checks of
the job need not be turned off, since a cover does not end a run. The
older form, a job that asserts the negation of the condition and expects
`sat`, counts only if `assert-at` names that assertion: if the replay
stops at another check, that check failed, and the job says nothing about
the condition.

## Mutants and reverts

A mutant is the code under test with a planted bug; a revert undoes a
historical fix. The expected answer is `sat`. A mutant that the proof
cannot catch at the export bound, because it behaves like the original
there, is recorded as expected `unsat`.

A mutant is judged against the obligation that should catch it. Its job
must check that obligation. If the job assumes it, or checks only other
properties, the `unsat` it gives says nothing about the mutant
([an example](../tutorials/txn-parse.md#a-constant-the-proof-explained)).

## Check classes

The checks of a harness fall into classes that can be switched on and off
separately:

- the claims, the properties the proof is about;
- safety checks, such as the code's own internal checks and log-and-abort
  paths;
- the inductive-cut checks, that the invariant holds on entry and after
  one iteration;
- contract checks, the preconditions of a contract that replaces code;
- model checks, that the harness's ghost state agrees with the code's
  state.

A job proves a named subset of the classes. Splitting a proof this way
keeps each query small, and a job may assume a class that another job
checks. A mutant runs against the job that checks the class it breaks.

## Inductive cuts

A loop whose iteration count has no small bound cannot be unrolled. A cut
replaces it by one iteration from an arbitrary state that satisfies an
invariant Inv. For a loop `while (c) body`:

```text
assert Inv        // Inv holds on entry
havoc x1 ... xn   // the variables the loop changes take arbitrary values
assume Inv
if (c) {
  body            // one iteration from any state that satisfies Inv
  assert Inv      // the iteration keeps Inv
  assume false    // the path ends here
}
                  // after the loop: any state with Inv and not c
```

With $s$ the loop state and $T$ one iteration, the cut program checks

$$
\mathit{Inv}(s_0), \qquad
\mathit{Inv}(s) \land c(s) \land T(s, s') \implies \mathit{Inv}(s'),
$$

and continues after the loop from any state with $\mathit{Inv}(s) \land
\lnot c(s)$. The proof then holds for any number of iterations. A
counterexample of a cut program is a run of the cut program: it may start
from a havocked loop state that the original program never reaches. It
shows that the invariant and the code disagree; whether the original
program fails is a separate question.

The same scheme proves a step of a protocol or a data structure: assume
the invariant of an arbitrary state, run one operation, and assert the
claims and the invariant. The base case, that the invariant holds
initially, is a separate check.
