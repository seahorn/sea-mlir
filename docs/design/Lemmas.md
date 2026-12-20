# Lemmas: guided proofs inside a program

`sea.lemma`, `sea.apply` and `sea.lemma.end` (ODS:
`include/sea/Dialect/Sea/SeaOps.td`; verifiers: `lib/Dialect/Sea/SeaOps.cpp`),
their interpreter semantics (`lib/Interp/Interpreter.cpp`, `execApply`) and
their VC lowering `sea-lower-lemmas` (`lib/Transforms/LowerLemmas.cpp`, run
by sea-vc right after parsing). Tests: `test/Dialect/Sea/lemma.mlir`,
`test/Dialect/Sea/lemma-invalid.mlir`, `test/Interp/lemma.mlir`,
`test/Transforms/lower-lemmas.mlir`,
`test/Transforms/lower-lemmas-implication.mlir`, `test/VC/lemma-*.mlir`,
axioms: `test/Dialect/Sea/lemma-axiom*.mlir`, `test/Interp/lemma-axiom.mlir`,
`test/Transforms/lower-lemmas-axiom*.mlir`, `test/VC/fp/exp-uf-axioms.test`,
`test/VC/fp/exp-uf-trigger.test`, `test/VC/uf-decl-axioms.test`
(`--reach`: `test/VC/lemma-reach.mlir`; the jobs that drop the program's
asserts: `test/VC/lemma-check-jobs.mlir`); the guided
proof at 64 bits, not run by the suite:
`test/VC/Inputs/lemma-straddle-64.mlir`; its generated form per (w, L),
`utils/gen-straddle-lemmas.py` (`test/VC/straddle-lemmas.test`).

Status: implemented (first cut). Pure lemmas over integers and floats
(`f64`, `f32`, `f16`, `bf16`: their bits, docs/design/FloatingPoint.md) only.

## Why

Some proofs are bit-vector arithmetic facts that a solver does not find
unguided at 64 bits but does find when the proof is cut into steps: a few
intermediate asserts and a case split, each step a query of its own, some
steps solved best by bit-blasting and others by z3's int-blasting. Written
as a stand-alone program, the guided proof is separate from the program that
needs the fact. A lemma keeps it in the program, as a lemma does in Dafny:
the fact is stated once, proved once (by its body), and used at each
application by instantiation.

## Syntax

```mlir
sea.lemma @shift3 z3_params ["sat.smt=true", "smt.bv.solver=2"]
requires {
^bb0(%t: i16, %j: i16):
  %s = sea.add %t, %j : i16
  %ok = sea.icmp uge, %s, %t : i16        // t + j does not wrap
  sea.yield %ok
} body {
^bb0(%t: i16, %j: i16):
  ...                                      // guiding asserts, case splits
  sea.assert %g loc("rem")
  sea.lemma.end
} ensures {
^bb0(%t: i16, %j: i16):
  ...
  sea.yield %eq
}

sea.program @main {
  ...
  sea.apply @shift3(%tau, %c4 : i16, i16)
  ...
}
```

- `sea.lemma @name`: a module-level symbol with three regions. The entry
  block of each region has the lemma's arguments (the same signless integer or float
  types in every region; none is allowed). No results.
- `requires` and `ensures`: one block of pure integer ops (the rule of a
  `sea.func` body: no effect, no control flow, no `nsw` / `nuw`; macro calls
  allowed) ending in `sea.yield` of an i1. They mention only the arguments.
- `requires` is optional. Left out, it is the constant true: the parser
  builds the region `%t = sea.const 1 : i1; sea.yield %t` over ensures'
  block arguments, so every lemma has a requires region and the passes
  see no difference. The printer leaves out a requires of exactly that
  form (a true requires with any other op in its block is printed).
- `body`: a loop-free CFG of pure integer ops, `sea.assert` (a guide),
  `sea.apply` of another lemma, `sea.br` / `sea.cond_br` (case splits) and
  `sea.lemma.end`, the end of a proof path. An empty proof is a body of one
  `sea.lemma.end`.
- `engine` (optional): `"z3"`, `"yices"` or `"bitwuzla"`, the solver
  that proves the lemma's obligation (below; docs/design/LemmaJobs.md,
  section 5). Without it, the run's solver. Another name is
  `lemma.engine`.
- `z3_params` (optional): z3 parameters, each `key=value`, for the parts
  of the lemma's obligation (below). Only with no `engine` or
  `engine "z3"`, else `lemma.engine-params`.
- `sea.apply @name(%a, ... : types)`: an application, in a block of a
  `sea.program` or of a lemma's body. Operand types are the lemma's
  argument types.
- `axiom` (unit): a lemma with no body and no obligation, a fact about
  uninterpreted functions (section "Axioms" below). `trigger` (unit, on
  an axiom only): instantiate it at every application of its trigger
  function (UninterpretedFunctions.md, 9.4).
- `when` (optional, axioms only, after `requires` and before `ensures`): the
  guard of an axiom's fact, a region of the form of requires. Absent, the
  guard is true. On a theorem it is `lemma.when-theorem`: a theorem's
  condition is its requires.

## Axioms

An axiom states what is known of a function the VC abstracts
(`sea.fp.exp` under `sea-vc --fp-math=uf`, or a `sea.uf` declaration, a
function the module does not define; docs/design/
UninterpretedFunctions.md, sections 7 and 9): requires R, an optional
guard `when` G and ensures E, no body; its regions must mention such a
function (in a region or a macro it calls; else `lemma.axiom-no-uf`: a
fact about the program's own operations is a lemma to prove). The fact
is `R(x) & G(x) -> E(x)` for every x. It is not proved: the VC cannot prove a
fact about a function it does not interpret. sea-run checks it on each
run: with the real exp, and with the values a run takes for a `sea.uf`
function (rows `fn.<f>@<args>=<v>`, `--missing`, the fuzzer). Which
function a `sea.uf` stands for is the user's: an axiom narrows the
functions an answer holds for, and the tools take no side.

```mlir
sea.lemma @exp_pos axiom when {           // requires left out: true
^bb0(%x: f32):
  %ok = sea.fp.cmp ord, %x, %x : f32     // x is not NaN
  sea.yield %ok
} ensures {
^bb0(%x: f32):
  %e = sea.fp.exp to_nearest_even %x : f32
  %z = sea.const 0.0 : f32
  %ok = sea.fp.cmp uge, %e, %z : f32
  sea.yield %ok
}
```

- `requires` means for an axiom what it means for a theorem, as in Dafny
  and Why3: the obligation of the call site of an explicit application;
  as for a Dafny `{:axiom}` lemma, the ensures is known only where the
  requires holds. The condition under which the fact is used without a
  call-site obligation is `when`. An axiom with requires R and guard G is
  the fact `R & G -> E`, and each explicit application must establish R.
- An application `sea.apply @A(t)` of an axiom, in a program only
  (`lemma.axiom-apply-place`), means `assert R(t); assume (R(t) & G(t)
  -> E(t))`. An instance may be applied where G is false, e.g. at a NaN:
  it is then true and says nothing.
- The lowering, mode `obligations`, makes it the `sea.assert` of R(t)
  named `apply.A.k.requires` (path-guarded, a program assert like a
  theorem application's; none when R is the constant true, a `sea.yield`
  of a `sea.const 1`), then one `sea.assume` of `!R(t) | !G(t) | E(t)`
  (a constant-true R and an absent G left out) named
  `apply.A.k.implication` with the attribute `sea.axiom = "A"`. Mode
  `assume-implication` (the jobs that drop the program's asserts) makes
  the assume only, as for a theorem (`!R | !G | E`): the program's own run
  checks R. The instance is a local assume at the application, encoded
  as any other, guarded by its block; the mark is bookkeeping (ledger,
  consistency query, run B). R is in the instance because the instance
  is the axiom's fact at t, whatever the call site checks. Instances are
  local and lemmas global: instantiation is sound, the program
  transformations preserve meaning, and the two compose, so no rewrite
  can make an instance wrong (a fold of its operands by a fact of its
  paths is exact for it, test/VC/uf-axiom-instance-local.test). An
  instance serves another use only where its application dominates the
  use; making it global means moving it to a dominating position, a
  program transformation of its own (design only). Program axioms are
  never VC-level global facts; theory axioms of the built-in Expr
  language are a separate level (UninterpretedFunctions.md, 9.2).
  `--sink-assumes` leaves the instances in place with their mark.
- Axioms get no obligation branch and are not in `sea.lemmas`, so not in
  `assume.lemma-obligations`; the answers rest on them instead:
  `assume.uf-axiom: lemmas=<n> instances=<n>` and one `uf.axiom: <A>
  instances=<n> check=none` per axiom (no check discharges an axiom yet).
- sea-run evaluates R at the application: false is `status:
  assert-failed`, as for a theorem. Then the instance with the real
  function: G true and E false is `status: lemma-violated`, message
  `axiom violated: @A`; a lowered instance that is false stops the run
  the same way (not assume-blocked). sea-vc's run with the real exp
  (run B) reports it as error `uf.axiom-violated`, status 4.
- After an unsat whose query has an instance, sea-vc checks whether the
  instances leave any execution (`uf.axioms-consistency:`; none left is
  `vacuous-with-axioms`, warning `uf.axioms-vacuous`, the unsat stands;
  `--uf-axioms-consistency=false` skips it). An instance is local, so it
  constrains only the executions through it: an obligation branch has
  none, and the split of `sea-split-lemmas` is exact (LemmaJobs.md,
  section 3, "Exactness").
- Only the lowering makes instances: an input `sea.assume` with
  `sea.axiom` is refused (`lemma.axiom-forged`) unless the program lists
  the axiom in `sea.axioms`, which sea-lower-lemmas sets on a program it
  instantiates (a program lowered before).
- sea-run evaluates an axiom marked `trigger` at each application of its
  function, as if `sea.apply` were there (status `lemma-violated`; its
  requires is true, so it has nothing to assert).
- No `engine` or `z3_params` (`lemma.axiom-engine`): there is nothing to
  prove.
- An axiom over a `sea.uf` declaration that `--link-override-uf` replaced
  by a definition is a claim about that body: sea-lower-lemmas proves it
  as a theorem with requires R and ensures `!G | E` (obligation `assume
  R; assert !G | E`, i.e. `R & G -> E`; application `assert R; assume
  !G | E`), in `sea.lemmas`, not in the axiom ledger; its triggers stay,
  as theorem applications (UninterpretedFunctions.md, section 9,
  "Override").
- `sea.lemma @A axiom trigger ...`: instantiated automatically. The
  trigger is the application in requires / when / ensures whose operands
  are the axiom's arguments in order (`lemma.trigger` if there is none);
  `sea-instantiate-axioms` puts `sea.apply @A(args)` after each
  application of its function in a program, one round, and sea-vc runs it
  before the lowering (`--uf-instantiate=unary`, the default; `none`:
  manual instances only). Counters `uf.instances: lemma=<A> n=<n>`;
  UninterpretedFunctions.md, "As implemented (triggers)".
- A trigger axiom's requires must be the constant true
  (`lemma.trigger-requires`): a trigger instance is made at every
  application of the function, where nothing establishes a requires.
  Its condition is `when`. So a triggered `sea.apply` lowers to its
  instance alone (no assert) by the rule above, and needs no mark: the
  pass inserts the op a user writes. A mark that made the lowering skip
  R would have to be guarded against a hand-written copy (as
  `sea.axiom` is, `lemma.axiom-forged`); with the refusal there is
  nothing to skip and nothing to forge.
- Not built, a design note: an explicit trigger block, `trigger { terms
  }`, naming the terms whose applications instantiate the axiom (for
  the nested and binary patterns of UninterpretedFunctions.md, 9.4),
  in place of the inferred unary trigger. The unit `trigger` stays as
  it is until a use shows how such a block should match and what it
  should instantiate.

## Semantics

A lemma L with requires R, body B and ensures E has one obligation, a
program of its own:

```
assume R(x); B(x); assert E(x) at every sea.lemma.end
```

for arbitrary x of the argument types. The obligation holds when no
execution fails an assert: every guide in B on its path, and E at the end
of every path, under R.

An application `sea.apply @L(t)` means

```
assert R(t); assume E(t)
```

an explicit instantiation, no quantifier.

This is the assume-guarantee rule. If every obligation holds, then at every
application whose `assert R(t)` passes, E(t) is true, so the `assume E(t)`
removes no execution: the program with its applications fails an assert iff
the program in which each application is replaced by `assert R(t)` alone
fails one. The argument is an induction over the applications ordered by the
apply graph (lemma A uses lemma B when A's body applies B); it needs that
graph to be acyclic. A cycle (a lemma that applies itself, directly or
through others) would let a lemma assume its own conclusion, so it is
refused (`lemma.cycle`).

A verdict counts only with every obligation checked. sea-vc checks them in
the same run as the program (below); a program that applies an unproved
lemma gets no `unsat`.

Unused lemmas are checked too: they are part of the program text, and a
false lemma in a file is an error whether or not it is applied yet.

## Lowering (`sea-lower-lemmas`)

A module pass, run by sea-vc right after parsing and `--link`, before
`sea-inline-calls` (so macro calls in lemma regions are inlined like the
program's). When the module has lemmas, for each `sea.program` P:

1. Each `sea.apply @L(t)` in P becomes R's ops on t, `sea.assert` of R's
   value (location named `apply.L.k.requires` at the application), E's ops
   on t, and `sea.assume` of E's value (named `apply.L.k.ensures`). k is
   the application's index among the applications of L in its scope, from
   0 in program order (blocks in region order, ops in block order: the
   order of the text): the program's own applications form one scope, the
   body of each lemma another. So each application's names are its own
   and do not change when another lemma is applied, or when L is applied
   in another lemma's body; an application of L added before it
   renumbers it. An application cannot be in a `sea.func` macro
   (`lemma.apply-place`), so inlining never copies one. A copy that
   `--unroll` makes of an application in a loop keeps its name (as any
   assert in an unrolled loop does) and gets the context of its copy:
   its parts have ` ctx=[i,...]` (Unroll.md, "Names"), and
   `--split-asserts-only='name=apply.L.k.requires ctx=[3]'` selects one
   copy. The name and the context hold for every bound above the
   iteration; part numbers do not.
2. For each lemma L of the module (in module order), an obligation branch
   is added to P: one `sea.nondet` per argument (callee `lemma.L.arg<i>`),
   `sea.assume` of R (named `lemma.L.requires`), a copy of B with its
   applications lowered as in step 1, and at each `sea.lemma.end` the ops of
   E, `sea.assert` of E (named `lemma.L.ensures`, at the end op) and
   `sea.halt`.
3. A new entry block chooses the branch: for each lemma an i1
   `sea.nondet "lemma.L"`, a `sea.cond_br` to L's branch, and finally the
   old entry, the program itself. Fresh sites follow the program's largest
   site.
4. The lemmas are erased.

Every assert of L's branch is named `lemma.L.<label>`: a guide keeps its own
name as the label (the verifier reserves the lowering's labels,
`lemma.label`) (`loc("rem")` becomes `lemma.L.rem`), an unnamed guide
gets `assert<i>` (its index among L's guides), the requires of an
application of K in the body is `apply.K.<j>.requires` (j its index
among the applications of K in L's body), the ensures is `ensures`. It
carries the discardable attributes `sea.lemma = "L"`, when L has an
`engine`, `sea.lemma_engine`, and, when L has `z3_params`,
`sea.lemma_z3_params`. Program asserts keep their
names; their application checks are `apply.L.k.requires`.

Only the lowering marks obligation asserts. P gets the program attribute
`sea.lemma_obligations`, the lemmas whose branch was added to it (every
theorem here; L alone in the part `lemma.<L>` of sea-split-lemmas,
LemmaJobs.md, section 4), and sea-vc refuses an input `sea.assert` whose
`sea.lemma` its program does not list (`lemma.obligation-forged`), and
one with `sea.lemma_engine` or `sea.lemma_z3_params` but no `sea.lemma`
(the same kind: they are part of the obligation's mark, and would give
an assert that is no obligation the lemma's solver or parameters under
`--split-asserts`). The mark decides `assume.lemma-obligations` (section
"sea-vc": a lemma with no marked assert left is counted as unchecked),
so a mark on another assert would hide an obligation the run does not
check. This is the same check as `lemma.axiom-forged` for `sea.axiom`
(section "Axioms").

The result is an ordinary program: one safety query, and P is safe iff P
with its applications is safe and every obligation holds (each branch is
one of them, and the branches are separate executions). A counterexample in
a branch replays like any other: the model's `lemma.L` nondet says which
obligation failed, the assert's name says where.

The pass prints nothing for a module without lemmas, and changes nothing.

The option `mode=assume-implication` lowers for the jobs that drop the
program's asserts (below): each application becomes one `sea.assume` of
`!R(t) | E(t)` (named `apply.L.k.implication`, k numbered as in step 1),
there is no obligation
branch and no new entry block, and P still gets `sea.lemmas`. An
application of an axiom becomes its instance alone, `!R(t) | !G(t) | E(t)`
(section "Axioms"). The default is `mode=obligations`, the lowering
above.

## sea-vc

- One run checks the program and every obligation. The line
  `lemmas: count=<n> applies=<k>` (jsonl kind `lemmas`) says how many
  lemmas the verdict includes.
- `--split-asserts`: each assert is a part. The parts of L's branch are
  named `lemma.L.<label>` on their `split-asserts.part` lines and in the
  manifest (`at_name`). Within the branch the guides before an assert are
  assumed in its part, as in any split: this is what makes a guided proof
  fast. The parts of the obligations (asserts with `sea.lemma`) run
  first, then the others, each group in part order: every other part's
  answer rests on the obligations, so a false lemma is the first `sat`,
  and `--split-asserts-max-time` skips the program's parts before any
  lemma's. The part numbers stay the order of the asserts in the lowered
  program (the obligation branches come after the program's own code),
  as do the manifest's `parts` and the selectors of
  `--split-asserts-only`; the part lines, printed as each part ends,
  follow the run order. There is no early stop: every part runs (or is
  skipped by the time limit), and a sat part makes the verdict `sat`.
  A part of a lemma with `z3_params` runs with the command line's z3
  parameters, each one whose key the lemma sets replaced by the
  lemma's value (keys compared as z3 reads them: case-insensitive, `-` as
  `_`), and the lemma's other parameters. When any part has lemma
  parameters, every part gets its z3 parameters as `--z3-param` tokens on
  its own command line (the manifest's `argv`), not in `parts.cfg`, so no
  part sees a key twice. The parts of the program's own asserts get the
  command line's parameters only.
- `--split-asserts-only` checks one part: the answer then rests on every
  lemma whose obligation the run did not check whole, and
  `split-asserts.under:` lists each as `lemma.<L>` (with
  `earlier-asserts` when the part assumes asserts before it). The list is
  conservative: every lemma of the module with an assert other than the
  selected one, applied on the part's path or not. A run of every part
  checks every obligation and lists none.
- Without `--split-asserts` there is one query with the command line's
  solver options; a lemma's `z3_params` are not used (warning
  `lemma.z3-params-unused`), except when every assert of the program
  belongs to that one lemma (the program's own code has none): the query
  is then the lemma's obligation, and its `z3_params` apply, merged with
  `--z3-param` as for a part (the lemma's keys win; the
  `solver.z3-param` lines show the result). With a solver other than z3
  they are not used either (warning `lemma.z3-params-ignored`).
- Engines (docs/design/LemmaJobs.md, section 5). An obligation assert's
  engine is its `sea.lemma_engine`, else the run's solver; the rules read
  the assert attributes, so they hold the same for a module, a file lowered
  by `sea-lower-lemmas` and a part; a fully lowered file (`--print-lowered`)
  merges the asserts, keeps no engine, and its answer rests on the
  obligations (`assume.lemma-obligations`). One query (no `--split-asserts`) with an obligation whose engine
  is not `--solver` is refused, `lemma.engine-mismatch`: no other solver
  stands in for the lemma's. Under `--split-asserts` each part of such a
  lemma runs its engine (`--solver=<engine>` on the part's `argv`,
  ` solver=<engine>` at the end of its `split-asserts.part` line, field
  `solver` in jsonl); the parts of the program's own asserts run the
  job's solver. The options of another solver (`--z3-*` and
  `--seam-check-rlimit` for z3, `--yices-*`, `--arena-*`) then leave
  `parts.cfg` for the `argv` of each part whose solver takes them, and
  the job warns once, `lemma.engine-option-ignored`, naming the options a
  lemma's part does not get. Each part's lowering tail follows its own
  solver: mul overflow is expanded in a Yices part and kept in a z3 or
  Bitwuzla part, whatever the job's solver. An engine this sea-vc was
  built without is refused before any query or part runs,
  `lemma.engine-unavailable`. An engine that refuses the lemma's content
  (bf16 terms under Bitwuzla, FP terms under Yices: `vc.fp-solver`)
  fails that part (`result=error`), so the job gets no unsat; nothing
  reruns it with another solver. `--reach` checks no assert and the jobs
  that drop the program's asserts have no obligation branch: neither
  refuses an engine.
- The three jobs whose property is not the program's asserts,
  `--check-inb`, `--check-align` and `--check-ptr-index`, lower the lemmas
  with `mode=assume-implication` and rest on the obligations (next
  section).
- `--reach` (the vacuity check) runs on the lowered program, so its
  targets include every obligation branch. A target's name is its
  location's (`at=... name=`, jsonl `at_name`): `lemma.L.<label>` in L's
  branch (`lemma.L.requires` is the assume of requires at its top),
  `apply.L.k.requires` / `apply.L.k.ensures` at an application. Every
  `lemma.L.ensures` unreachable is a vacuous lemma: its requires is
  unsatisfiable, or no path of its body is feasible under it (a guide
  false under requires, which the program's own run reports). Targets
  after an application unreachable while `apply.L.k.ensures` is reached:
  the ensures contradicts the context there (for a valid lemma whose
  requires holds, the program's own preconditions do). No line of its own
  reports a vacuous lemma: these are reach's `unreachable` lines, as for
  any other check. A check that folds to true, often a lemma's ensures,
  is erased by the lowering and listed only with `--reach-keep-sites`, as
  for the program's own checks.
  An `unreachable` answer rests on the obligations: no reach query checks
  an assert, and a target after an application is unreachable only given
  the ensures assumed there. The run reports it as
  `assume.lemma-obligations: lemmas=<n>` (the module's lemmas, a
  conservative count, as `split-asserts.under`), discharged by the
  program's own run (`sea-vc --lower`), which checks every obligation. A
  `reachable` answer rests on nothing: its replay is an execution in
  which every assumed ensures held, an execution of the program with its
  applications. A witness replays on the program after
  `sea-lower-lemmas` (its header says so).
- A lowered program keeps the lemmas' names (the program attribute
  `sea.lemmas`), also in a file: `sea-opt --sea-lower-lemmas`, the R_T
  programs of `--reach-programs`, the parts of `sea-split-lemmas`
  (LemmaJobs.md). sea-vc on such a program prints
  `assume.lemma-obligations: lemmas=<n>`, n the lemmas it names that have
  no assert of their obligation left (read before any pass, by the
  asserts' `sea.lemma` attribute; none: no line): an R_T keeps no assert,
  so its `unsat` rests on every obligation; a `lemma.<L>` part keeps L's,
  so its `unsat` rests on the lemmas L applies. A program lowered by `sea-lower-lemmas` alone keeps
  every obligation, and its own run checks them. The rule errs on the
  side of printing the line: a pass that erased an obligation's only
  assert (one true by its folds) prints it too. It misses an obligation
  that lost some of its asserts while another assert tagged with its
  lemma stays; no tool removes part of an obligation, a hand edit can.
  `--split-asserts` on such a program prints the line and lists
  `lemma-obligations` in `split-asserts.under`. `--recover-asserts`,
  `--check-inb`, `--check-align` and `--check-ptr-index` refuse such a
  program (`lemma.job`): its applications are `assert R; assume E` (or,
  from `mode=assume-implication`, assumes the job cannot tell from the
  program's own), and a job that drops the asserts would keep E assumed
  alone. They take the module with its lemmas. The parts of
  `--split-asserts` drop the attribute: the job accounts for the
  obligations itself (every part run, or `split-asserts.under`).
- `--recover-asserts` refuses lemmas (`lemma.job`): it
  reads SeaHorn's one error block, and the obligations are asserts of
  branches of their own. `--range-fold=check` and `--ptr-companion=check`
  run with the lowering above; next section, "The paranoid jobs".
- Without `--lower` a module with lemmas is error `lemma.lower`: each
  obligation is a branch with its own asserts and `sea.halt`, and only the
  lowering merges them into the BMC form.

## Jobs that drop the program's asserts

`--check-inb` (A-INB), `--check-align` (A-ALIGN) and `--check-ptr-index`
(the GEP no-wrap promises) check a premise, not the program's property:
they drop the program's asserts and keep its assumes. On a module with
lemmas sea-vc lowers each application `sea.apply @L(t)` as

```
assume (R(t) => E(t))
```

(`mode=assume-implication`), with no obligation branch, so no lemma
assert is in the job's query or in its parts.

Soundness, conditional on the lemmas. If the obligation of L holds, then
R(x) => E(x) for every x: every path of the body ends at a
`sea.lemma.end` (its blocks end in a branch or an end, and the body is
loop-free), the body has no assume, unreachable or nondet (`lemma.op`),
so no path is cut, and E is asserted at each end under R; an application
of K inside the body asserts R_K and assumes E_K, which removes no path
when K's obligation holds (the apply graph is acyclic: induction as in "Semantics"). If every
obligation holds, `R(t) => E(t)` is true on every execution, so the
assume removes none: the job's answer is the answer for the program
without its applications. The answer therefore rests on the obligations,
the named assumption `lemma-obligations`: the job prints
`assume.lemma-obligations: lemmas=<n>` (the module's lemmas, a
conservative count, as for `--reach`), and `--check-inb` lists
`lemma-obligations` in `check-inb.discharges: ... under=` and in the
manifest's `discharge.under`. The program's own run (`sea-vc --lower`, or
`--split-asserts`, whose parts `lemma.<L>.*` are the obligations)
discharges it. A false lemma can make such a job unsat wrongly; that run
then fails the lemma's obligation.

No circularity. The obligations are integer or float code only: requires,
ensures and body admit only effect-free ops over signless integers and
floats (the
rule of a `sea.func` body, `sea::macroBodyRefusal`: no load, store,
pointer, address or struct op, no `nsw` / `nuw`), asserts, applications
and branches; the arguments are integers or floats (`lemma.signature`). An
obligation has no memory access, alignment promise, GEP or wrap promise,
so no premise these jobs discharge (A-INB and the SeaM premises it
implies, A-ALIGN, the GEP promises) is used to prove it: under
`--split-asserts` an obligation's part is the branch alone, a query
without a memory or pointer term; in the one merged query its failure
condition has none either, so no rule that rests on a premise rewrites
it. The obligations' proofs do not rest on the jobs' answers. From the VC
encoding of `sea.fp` ops on, a float lemma obligation rests on the FP
over-definitions, counted as `assume.fp-nan-bits` and
`assume.fp-to-int-in-range`.

Why the implication and not `assert R(t); assume E(t)`: the jobs drop the
program's asserts, so the requires check would go and `assume E(t)` would
stay unconditional, an assumption no obligation justifies (a valid lemma
gives E only where R holds; `@guarded` of `test/VC/lemma-check-jobs.mlir`
is sat because of it). Its justification would be R at every
application, which only the program's own run checks: an argument over
the order of the checks (an execution that fails R fails the program's
run there, before anything the ensures justifies), to be made again for
each premise the job discharges. The implication needs no such argument
and no check at the application: it holds wherever the lemma is valid.
The job's checks are made per access or promise, before any fact of a
lemma is used, so the weaker assume removes none of them. Whether R holds at an
application is the program's own run's concern (`apply.L.k.requires`).

Rejected:
- Keeping `assert R(t)` as a checked part of the job: it mixes a property
  check into a premise job (`sea-check-inb` drops the program's asserts
  on purpose; `sea.premise` asserts are premises of the job's own
  lowering, whose failure is `premise.failed`, not a property), and the
  job would still assume E after it, for no gain over the implication.
- Dropping the applications: sound, but the job loses the facts its own
  proofs may need, so an answer may be unknown or a slow proof where the
  lemma was written to help: incompleteness, not unsoundness.

### The paranoid jobs: the lowering of the run they check

`--range-fold=check` and `--ptr-companion=check` drop the program's
asserts too, but they keep the lowering of the program's own run
(`assert R(t); assume E(t)` at each application, the obligation
branches), not the implication. Their checks are not syntactic: the
range-fold job checks the folds `sea-range-fold` decides on the program,
which use the facts of dominating assumes, an ensures among them; the
companion job checks the guards of the split pointer loads the encoding
makes, after the folds. So each must see the program of the run it checks
(RangeFold.md: the check job "covers exactly the folds a fold run
makes"). With the implication, a fold made from an ensures in the fold
run has no check in the job: `test/VC/lemma-range-fold-check.mlir`, where
the fold run folds a comparison by the ensures (`icmp=1`) and the job
checks it (`checks=2`), while on the implication form the job has
`checks=0`. `test/VC/lemma-ptr-companion-check.mlir` pins the companion
job: a valid lemma whose requires the program does not establish sends
every execution, under its ensures, to the arm that stores a pointer's
bytes, so the job is unsat; the property run fails the requires (step 1
below). The three jobs above insert their checks per access or
promise before any pass uses an assume (sea-check-inb on the abstract
program; sea-check-align and sea-check-ptr-index before sea-assume-fold
in the lowering), so the implication removes none of their checks.

Why the dropped requires is sound for these two jobs. An argument in
prose, not machine-checked:

1. Order. Let e be an execution of the program and f its first failing
   assert (or none). Before f, e passed R at every application, so if
   the lemmas are valid E held there: e meets every assume the job keeps
   on its path up to f. The job's unsat makes every fold (every split
   load's guard) before f valid on e, so the run's folded program behaves
   as e up to f and fails at f. A fold after f does not change the
   failure condition at f (a fold settles a value at its definition from
   assumes dominating it). So the run's verdict is the program's, given
   valid lemmas.
2. The lemmas. The run proves the obligations with the same folds. In
   L's branch the job keeps `assume R_L` and, at an application of K in
   L's body, `assume E_K` with R_K dropped. By induction over the apply
   graph (acyclic, `lemma.cycle`): a lemma that applies none has a branch
   whose kept assumes are its own requires only, so step 1 with no lemma
   assumed makes its run's verdict exact; a lemma whose applied lemmas
   are valid gets step 1 with them.

`--recover-asserts` stays refused: it is the property job (its asserts
are the program's), so its run is where obligations are checked, and it
reads SeaHorn's one error block, which a program with obligation
branches does not have.

## sea-run

The interpreter runs the program; lemma bodies are not run. At each
`sea.apply @L(t)` it evaluates R(t): 0 is an assertion failure at the
application (`status: assert-failed`, the apply's location), for a
theorem and an axiom alike. For an axiom it then evaluates the guard
G(t) (`when`): 0 makes the instance `R & G -> E` true (R holds there),
and the run goes on. Then it
evaluates E(t): 0 stops the run with `status: lemma-violated` and the
message `lemma ensures violated: @L`: the concrete values are a
counterexample to the lemma (R holds, E does not). `--fuzz` counts these as
failures (`fuzz.lemma-violated` lines), so fuzzing a program with lemmas
tests them on the values the program applies them to. To run an
obligation, lower first (`sea-opt --sea-lower-lemmas`) and run the program:
its `lemma.L` input selects the branch.

## Refusals

Verifier errors name their kind:

- `lemma.signature`: an argument that is not a signless integer or a float, or regions
  whose arguments differ.
- `lemma.region`: requires / when / ensures not one block ending in `sea.yield`
  of an i1; a body block not ending in `sea.br`, `sea.cond_br` or
  `sea.lemma.end`; an axiom with a body, a lemma without one.
- `lemma.axiom-engine`: an axiom with `engine` or `z3_params`.
- `lemma.trigger`: `trigger` on a lemma that is not an axiom, or on an
  axiom without a unary trigger (one function applied to its arguments
  in order).
- `lemma.trigger-requires`: `trigger` on an axiom whose requires is not
  the constant true (section "Axioms").
- `lemma.when-theorem`: `when` on a lemma that is not an axiom.
- `lemma.axiom-apply-place`: an application of an axiom in a lemma body.
- `lemma.axiom-no-uf` (sea-lower-lemmas, sea-split-lemmas): an axiom
  that mentions no uninterpreted function.
- `lemma.op`: an op that a region does not allow, with the reason. In the
  body: `sea.assume` and `sea.unreachable` (they would weaken the
  obligation), nondet, memory, pointer, print and halt ops.
- `lemma.body-cycle`: a CFG cycle in the body.
- `lemma.undefined`, `lemma.apply-types`: an application of an unknown
  symbol or with other operand types.
- `lemma.apply-place`: an application outside a program block or a lemma
  body (in requires / ensures, a `sea.loop`, a box body, a macro).
- `lemma.cycle`: an application that closes a cycle of the apply graph,
  self-application included.
- `lemma.label`: a guide labelled as the lowering labels its own checks:
  `ensures`, `requires`, `apply.<anything>`, or `assert<digits>` (an
  unnamed guide's label). A name says which check it is. Reported on the
  lemma (a guide's location is often its name alone).
- `lemma.job`, `lemma.lower`: sea-vc options that do not take lemmas
  (above): `--recover-asserts`, also on a program lowered before
  (`sea.lemmas`); `--check-inb`, `--check-align`, `--check-ptr-index` on a
  program lowered before; lemmas without `--lower`.
- `lemma.option`: `sea-lower-lemmas` with a `mode` other than
  `obligations` or `assume-implication`.
- `split-lemmas.*`: `sea-split-lemmas` options and inputs it does not
  take (LemmaJobs.md, "Refusals"), among them a program lowered before,
  `split-lemmas.lowered`.
- sea-seam-export refuses a module with lemmas: it exports one
  straight-line program.
- `lemma.z3-params`: an entry of `z3_params` that is not one `key=value`
  (a comma would split it on the parts' command line).
- `lemma.engine`: an `engine` other than `z3`, `yices` or `bitwuzla`.
- `lemma.engine-params`: `z3_params` on a lemma whose engine is not z3.
- sea-vc: `lemma.engine-mismatch`, `lemma.engine-unavailable` (above).

## Limits

- Pure integer or float lemmas only: no memory, pointers or structs as arguments, no
  results. A lemma about a memory would need a frame rule; none is built
  until there is a use.
- Facts that depend on constants stay specialized. The motivating fact,
  "(tau + jj) udiv w equals (tau + j) udiv w for some j in a small set",
  depends on w and on the bound L: with w a symbolic argument, `udiv` by a
  variable is nonlinear and the guided steps no longer solve fast. A
  generator or a pass emits one lemma per (w, L) it uses, named for them
  (`@straddle_3_5`). This is how the straddle fact of
  sea-instantiate-assumes is checked: `utils/gen-straddle-lemmas.py`
  writes the module for one (w, L), and `utils/check-straddle-lemmas.py`
  checks the table the pass relies on at 64 bits
  (docs/design/LoopWriteRules.md, 5.6). The fact depends on w and L
  only, not on a program, so it is checked once per table, not in each
  program's run.
- Explicit instantiation only: a lemma holds where it is applied, with the
  terms given. There are no quantifiers; an axiom may have a unary
  trigger (UninterpretedFunctions.md, 9.4).
- A theorem (a lemma with a body) that mentions an uninterpreted function
  is refused under `--fp-math=uf` (`lemma.uf`; without it sea-vc refuses
  the math op, `vc.fp-op-unsupported`, and `sea-split-lemmas` refuses
  `lemma.uf` either way): its obligation would be proved with the
  function abstract. The call-site tag that keeps it
  concrete there (UninterpretedFunctions.md, 9.1) is not built.
- `z3_params` apply to split parts, and to a query whose asserts are all
  one lemma's. An `engine` other than the run's solver needs
  `--split-asserts` or `sea-split-lemmas` (the obligations as separate
  jobs, docs/design/LemmaJobs.md).
- Each program of a module gets every lemma's obligation; sea-vc checks one
  program per run, so each run checks the lemmas again. `sea-opt
  --sea-split-lemmas` (LemmaJobs.md, section 4) makes the obligations
  separate programs, one per lemma for the module, and `main`, the
  programs without them; a driver runs the parts and closes each part's
  `rests_on`.
- An application in a `sea.loop` body is refused: lemma lowering runs
  before loops are inlined, and nothing needs it yet.
