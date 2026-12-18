# Uninterpreted functions (proposal)

Status: proposal, not implemented. Open decisions are marked **D1** to
**D8** in section 11, each with a recommendation.

## 1. Goal

Model, in the VC, operators and external functions that sea-vc cannot
encode, such as `exp`. The VC abstracts each one as an uninterpreted
function (UF) of its arguments. An unsat answer then holds for every
function with that signature, and so for the real one. A sat answer is a
counterexample of the abstraction; it is one of the program only once a
run with the real function confirms it.

Uses, in the order proposed:

1. `sea.fp.exp`: sea-run computes it, sea-vc refuses it today
   (`vc.fp-op-unsupported`).
2. External pure functions of a front end (libm, a custom kernel
   operator) that have no definition in the module.
3. Defined functions that are expensive to encode, abstracted on purpose.

## 2. What exists

- **Declarations.** A body-less private `sea.func` is a declaration
  (PureFunctions.md, section 4). It is resolved by `--link`; left
  undefined, its call is refused: `call.undefined` in sea-inline-calls,
  `interp.call-undefined` in sea-run. `sea.call` is `Pure` because every
  callee is a total macro (PureFunctions.md, section 5), so `cse` merges
  two calls of one function on the same SSA operands.
- **Function terms.** Expr has `FDECL` / `FAPP` of any arity. z3
  (`ExprToZ.def`) and Yices (`MarshalYices.cpp`) marshal applications of
  any arity; Bitwuzla only 0-ary constants (`MarshalBitwuzla.cpp`).
- **Ackermann lowering.** `Ackermannizer` (Ackermann.md) lowers
  read-only arrays, which are 1-ary UFs: each distinct read becomes a
  fresh constant, pairs `i_k = i_l -> r_k = r_l` are added unless decided
  apart, reads with equal linear forms share one constant, and
  `AckermannModel` rebuilds each array as a finite table for replay.
  Under `--ackermannize=auto` (the default) it runs only on store-free
  queries with z3 or Yices.
- **Lazy pairs.** `--ack-relax=all`, a diagnosis mode: every pair
  omitted in the first solve, then the pairs a sat model breaks are
  added, with bounded rounds and a fallback to the whole query.
- **Native UFs.** `--ro-arrays=uf` passes read-only arrays to the solver
  as UFs (a measurement mode).
- **Replay of an abstraction.** `replayOriginal` (Replay.h) runs the
  original program on the inputs of a model of an abstraction; the
  summary counterexamples use it (`summary-cex: unconfirmed`, exit 10).

## 3. Proposal in one paragraph

A UF is a read-only array of its argument tuple. The first version
handles one function, `sea.fp.exp`, which is 1-ary: `exp(x)` is the read
`select(fn.sea.fp.exp.<type>, bits(x))` of an array constant that nothing
writes, and every existing mechanism for such reads applies unchanged:
the eager lowering with its premise-free pair deciders, the model table,
`--ack-dump-pairs`, the counters. A sat is replayed twice: once with the
model's table (validated as every replay, so exit 2 keeps its meaning),
and once with the real function (confirmation). User declarations
(`sea.uf` on a `sea.func`) and n-ary functions come after, on the same
path, once there is a use.

## 4. Soundness and the ledger

- **Unsat** is sound in every encoding: the eager lowering is
  equisatisfiable with "some function of these sorts"; leaving pairs out
  (lazy) or to the solver (native) only adds models.
- **Floats as bits.** `sea.fp.exp` is a function of its argument bits:
  its rounding mode is fixed (`to_nearest_even`), NaN results are
  canonical, the module's `sea.fp_env` fixes the rest. `exp(-0)` and
  `exp(+0)` may get different UF values: more abstraction, still sound.
- **A body-less `sea.uf` declaration** (later): the front end claims a
  deterministic, total, stateless function of the argument bits (no
  rounding-mode or errno state). Trusted, as the LLVM flags are, and
  counted: `assume.uf-function: funcs=<n> calls=<n>`.
- **A macro with `sea.uf`** (later): bodies are total and pure
  (PureFunctions.md, the body rules), so the abstraction rests on no
  assumption.

## 5. The VC (first version: `sea.fp.exp`)

- **The switch.** `--fp-exp=refuse|uf`, default `refuse` (today's
  `vc.fp-op-unsupported`). An op-specific switch, not a catch-all: each
  further op is added by name when there is a use (**D1**).
- **OpSem.** `uf` encodes `sea.fp.exp` on `fT` as `select(fn.sea.fp.exp.fT,
  x)` over `(Array (_ BitVec w) (_ BitVec w))`. The array constant is
  reserved in the unique-name check (prefix `fn.`, **D6**).
- **Always lowered.** UF arrays are lowered eagerly regardless of
  `--ackermannize=auto`: with a store in the query, the memory arrays are
  kept and the UF arrays lowered; with Bitwuzla too, since its marshal
  would otherwise get the array. `--ackermannize=off` does not apply to
  them (**D2**). Hypothesis to check in a spike before any code: SeaM,
  ARM and the solver boundary accept an array constant that is not a
  memory (the lowering only asks "read-only array constant").
- **Only premise-free pair deciders.** The memory drops rest on GEP
  promises or A-INB: the stride rule, `--ack-own`, `--ack-arm`,
  `--narrow-offsets`, the cells plan, and the difference decider's
  layout values. None applies to a UF array (invariant, with a test):
  only numerals, linear forms, residues and the layout-free difference
  decider. For float arguments that is in practice only numerals.
- **Binders.** A UF read under a quantifier or lambda (a box body kept
  under `--mem=lambda`) is refused in the first version (`vc.uf-binder`):
  the lowering lowers nothing in a query with a binder.
- **Cost.** Pairs count distinct argument terms after `cse` and
  hash-consing, not call sites: a loop-invariant call costs nothing. A
  pair is one w-bit equality and one implication, a few hundred clauses,
  small next to one bit-blasted `fp.mul`. Hundreds of distinct calls are
  fine; one `exp` per element of a 1024-element tensor (about 500k pairs)
  is not, and nothing decides two FP-result arguments apart. Tripwire: a
  warning `vc.uf-pairs-large` above a pair count (value to set from a
  measurement), with the counters `vc.ackermann-*` per UF array.
- **Why not the solver.** z3 bit-blasts UFs only through
  `ackermannize_bv` under a 1000-lemma limit (about 45 calls) and falls
  back to its SMT core above it; its QF_FP tactic does the same. Our
  lowering is the same for every solver.
- **The arena paths** (`--rewrite-log`, `--terms`, sea-terms) refuse UF
  arrays, as they refuse FP terms (`vc.fp-solver` / a new `vc.uf-arena`).

## 6. Counterexamples: two runs

- **Run A, the abstraction.** Replay as today. At `sea.fp.exp` the
  interpreter takes the value from the model's table at the argument
  bits, as a nondet keyed by argument values (a new `ModelSource` entry
  next to `get` / `getCell`), and every computed value is validated
  against the model. A disagreement is exit 2, a bug, as always. A
  failing assert confirms the sat for the abstraction.
- **Run B, the real function.** Same nondet inputs, the real `exp`, no
  validation (`replayOriginal`'s shape). Its assert fails: exit 1, a
  counterexample of the program, with a line saying whether it took the
  model's path (`uf-cex: confirmed path=same|diverged`). It does not:
  `uf-cex: unconfirmed diffs=<n>`, exit 10, with the table values that
  differ from the real ones (`uf.value: exp(<x>) = <model> real=<v>`).
- **Premise outcomes** (exit 4, e.g. a broken stride promise) are judged
  on run B, the program's own run.

## 7. Later: user declarations and n-ary functions

- **IR.** `sea.uf` (unit attribute) on a private `sea.func`: integer and
  float arguments, one result; pointers, memories and structs refused
  (`uf.signature`), i1 arguments as bv1. sea-inline-calls keeps the calls
  of a `sea.uf` function; `sea-refuse-calls` and `vc.call-uninlined` let
  them through. No new op.
- **sea-link.** A definition replacing a `sea.uf` declaration keeps the
  attribute (the VC still abstracts; run B gets the body). Linking a
  reference body is how a counterexample of an external function is
  confirmed. Without a body, every sat is unconfirmed (exit 10), with
  the table printed; sea-run alone refuses the call as today (**D4**).
- **n-ary.** The tuple as the index (a concatenation, or a tuple-shaped
  `Read` / `Constraint` in a small lowering class that reuses
  `LinearForms` and the deciders, rather than threading tuples through
  `Ackermannizer`); `query-diff` on the array corpus as its gate.
- **Audit list** (every place that sees calls after inlining, or treats
  an `FAPP` generically): `--split-asserts` / `--check-inb` parts and the
  forwarding of the new flags to their sub-processes; sea-summarize-loops,
  the loop rules, sea-lift-loops; sea-reduce patterns that drop the
  attribute or the body; Origins (the call's location, for
  `--ack-dump-pairs`); `EqAudit.h` (any FAPP a leaf); `LogicGuard.cpp`
  (an FDECL of arity above 0 needs a UF logic, so `--z3-logic=QF_BV`
  refuses native UFs); the arity-1 `FAPP` tests in `BvRules.hh`,
  `AddrRangeMap.hh`, `Ackermann.hh`, `ExprRewriteRules.hh`,
  `RewriteTrail.hh`, `MemOps.hh`, `LowBits.hh`, `BitwuzlaSolverImpl.cpp`,
  `ArenaBridge.cpp`, `sea-terms.cpp` (each already tests arity 1; the
  risk is a generic traversal of an n-ary application).

## 8. Not in the first version

- Lazy and native modes as user switches: `--ack-relax` may take UF pairs
  as candidates if that comes free; `--ro-arrays=uf` already measures the
  native case.
- Point refinement (`f(v) = real(v)` after run B, solve again): sound only
  with a real function, and it may not converge on floats (**D5**).
- Lemmas over UFs beyond what the first version must allow for:
  section 9.
- Special values of `exp` (NaN, infinities, zeros) as constraints at each
  read.
- Further pair reductions: drop components with equal linear forms from
  an n-ary premise; calls in mutually exclusive blocks (hypothesis, needs
  a proof, by analogy with the stride-idle argument); calls of a macro on
  constant arguments folded by running the body.

## 9. Lemmas over UFs: refining the abstraction

A UF knows nothing but congruence. Lemmas add what is known of the real
function (`exp(x) > 0` for a number x, monotonicity, special values,
`to_int(from_int(x)) = x` across two functions). Instantiation, by hand,
by an agent or by a heuristic, must be possible and cheap to add. This
section is the design that keeps it so; none of it is in the first
version, but the first version must not close any of it off (9.7).

### 9.1 What a lemma over a UF is

Today a lemma is a theorem: `assume R; B; assert E` is an obligation
that sea-vc proves, and an application `assert R(t); assume E(t)` uses
it (Lemmas.md). Over a UF the obligation cannot be proved in the same
VC: with f abstract it says "for every function f", which is false for
`exp(x) > 0`. A lemma over a UF therefore has one of two kinds:

- **axiom** (new; a unit attribute `axiom` on `sea.lemma`, no body):
  no obligation in the VC. Evidence instead: the interpreter evaluates
  it with the real function wherever it runs (9.5), and a separate
  check where one exists (exhaustive for 16-bit floats, sampled above,
  as `just fp-exhaustive`; a reference body). Counted:
  `assume.uf-axiom: lemmas=<n> instances=<n>`. For a body-less external
  function it is the front end's or the agent's claim, as the function
  itself is.
- **theorem** (the existing lemma) about a function that has a body:
  its obligation is a job of its own in which f is concrete (inlined),
  the `sea-split-lemmas` part `which=lemma.<L>`. In the program's VC it
  is applied with f abstract and rests on that part (`rests_on`).

The unexpected effect to avoid: `sea-lower-lemmas` puts every lemma's
obligation into every program, before inlining. With f abstract there,
a true lemma about f fails as a spurious counterexample. So the
abstraction is a choice per job, not only per function: a program job
abstracts f, the obligation part of a lemma about f does not.

### 9.2 What an instance is

An instance of an axiom over UFs is `R(t) -> E(t)`, not
`assert R(t); assume E(t)`:

- an automatic instance at every application cannot assert R (R is
  often "x is not NaN", false at some applications);
- the existing `mode=assume-implication` form is this, per module; an
  axiom gets it per lemma.

An instance is also **global**: a fact about the function's table, true
on every path. It is a conjunct of the query next to the Ackermann
constraints, not an `assume` in the block of the application. An assume
in a block constrains f only on executions through that block; the same
fact is just as true elsewhere, and the table is shared by all paths.
Placement in the IR then matters only for the dominance of the
operands.

### 9.3 One table of applications

The applications of a UF come from three sources: the program's calls,
the terms of instances (an instance of `to_int(from_int(x)) = x` makes
the application `to_int(from_int(x))`), and later automatic instances.
All of them go into one table per function before the Ackermann pairs
are made. The pairs connect an instance to the program's applications
whenever their arguments are equal, not only when they are the same
term.

This is a reason for eager Ackermann beyond cost: with hash-consing
only, an instance about `exp(x)` says nothing about `exp(y)` where y = x
holds but y and x are different terms (a value loaded from memory, a
sum written another way). With the pairs, `x = y -> exp(x) = exp(y)`
carries the instance over.

### 9.4 Who instantiates

One representation for all three:

1. **By hand or by an agent**: `sea.apply @L(%x)` of an axiom in the
   program, on SSA values. The agent sees the IR and the model's table
   (`uf.value:` lines of an unconfirmed counterexample) and adds the
   instance that rules the table out. This is the first way, and it
   needs no matching.
2. **Per-function triggers** (direction 1): an axiom with one argument
   tuple and one application `f(x...)` covering all its variables is
   instantiated at every distinct application of f in the table. This is
   E-matching with a single trigger, done on the table, after
   hash-consing and linear-form sharing. A binary axiom (monotonicity,
   `x <= y -> f(x) <= f(y)`) is instantiated per pair of applications,
   exactly as Ackermann instantiates congruence; the pair enumerator and
   its deciders are shared (a pair whose premise is decided false needs
   no instance).
3. **Patterns over several functions** (direction 2), such as
   `to_int(from_int(x))`: by hand first. A nested trigger (an
   application of `to_int` whose argument is an application of
   `from_int`) matches on the table syntactically; matching modulo
   equalities is not needed with eager pairs (9.3).

Automatic instantiation runs one round: the applications an instance
creates join the table (for the pairs) but are not instantiated again.
Deeper rounds are an option when a use needs them. Counters per lemma
(`uf.instances: lemma=<L> n=<n>`) and a tripwire warning on a large
count, as for the pairs.

Later, model-based instantiation fits the same table: after a sat,
evaluate each axiom on the model's table and add the instances it
violates (the `--ack-relax` loop, with axiom instances as candidates
next to the pairs).

### 9.5 Checking axioms against the real function

An axiom written by an agent can be false. Three checks, all cheap:

- sea-run at a `sea.apply` of an axiom evaluates `R(t) -> E(t)` with
  the real function (`lemma-violated` as today), so every run, fuzz run
  and replay tests the axioms it applies;
- run B (section 6) evaluates every axiom of the module on every
  application it executes, and reports a violation as an error: the
  axiom, not the program, is wrong;
- an axiom check job per lemma over the real function (exhaustive or
  sampled) where the function is computable.

### 9.6 Effects on the rest

- `--split-asserts` / `--check-inb` parts: global instances do not
  depend on asserts, so every part takes them.
- Lemma regions may mention a UF: `sea.fp.exp`, or a call of a `sea.uf`
  function, which sea-inline-calls keeps in the copies of R and E it
  inlines, so the instance's application is the program's UF.
- `--reach`, the paranoid jobs that drop the program's asserts: an axiom
  instance is a fact about functions, not about the program, so these
  jobs keep it.
- The arena paths refuse, as for UF reads.

### 9.7 What the first version must do now

- Refuse a lemma whose regions mention a UF (`lemma.uf`) until the axiom
  kind exists: otherwise its obligation lands in the program with f
  abstract (9.1).
- Build the UF table in a step that can take applications from other
  sources than OpSem (9.3), before the pairs.
- Name each UF once (`fn.sea.fp.exp.<type>`), so that a lemma's
  `sea.fp.exp` is the program's.

## 10. Risks

- The quadratic case (section 5): many distinct FP-result arguments.
  Measure on kernels with `exp` in loops before any other default.
- The spike of section 5 fails (SeaM or the boundary assume an array
  constant is a memory): then a UF array needs its own tag, still
  through `Ackermannizer`.
- Model reads: a z3 model value with an FP subterm is not read back
  (`z3HasFpTerm`); with completion a ground FP term evaluates to a
  numeral, so this should not arise for table entries. Check it in a test.

## 11. Decisions

- **D1.** First version: `sea.fp.exp` only, behind `--fp-exp=uf`, as a
  read-only array; user declarations next, n-ary after a use.
  Recommended.
- **D2.** UF arrays always lowered eagerly, whatever `--ackermannize`
  says; no lazy / native switch in the first version; counters and a
  pair-count warning. Recommended.
- **D3.** Exit 1 only from run B, with `path=same|diverged`; unconfirmed
  is exit 10. Recommended.
- **D4.** No `--uf-value` inputs: a body-less `sea.uf` is replay-only and
  always unconfirmed; a reference body comes through `--link`.
  Recommended.
- **D5.** Point refinement out of the first version. Recommended.
- **D6.** The prefix `fn.` (free today; `uf.` is taken by
  `--ro-arrays=uf`), reserved in the unique-name check. Recommended.
- **D7.** No separate check of a `sea.uf` macro's body: run B runs the
  same body. Define the sea-link rule of section 7 instead. Recommended.
- **D8.** Lemmas over UFs (section 9): an `axiom` kind with no
  obligation in the VC, instances `R -> E` as global conjuncts, one table
  of applications shared with the Ackermann pairs, and instantiation by
  hand first, per-function single triggers next. Until then the first
  version refuses a lemma that mentions a UF (`lemma.uf`). Recommended.
