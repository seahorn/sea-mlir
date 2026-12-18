# Uninterpreted functions (proposal)

Status: proposal, not implemented. Open decisions are marked **D1** to
**D7** in section 10, each with a recommendation.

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
- Axioms as lemmas over a UF. Not free: sea-lower-lemmas runs before
  sea-inline-calls and puts every obligation into every program, so a
  lemma's obligation would need f's body while its application needs f
  abstract. It needs a per-job abstraction choice (the split-lemmas
  parts). Later, with a use.
- Special values of `exp` (NaN, infinities, zeros) as constraints at each
  read.
- Further pair reductions: drop components with equal linear forms from
  an n-ary premise; calls in mutually exclusive blocks (hypothesis, needs
  a proof, by analogy with the stride-idle argument); calls of a macro on
  constant arguments folded by running the body.

## 9. Risks

- The quadratic case (section 5): many distinct FP-result arguments.
  Measure on kernels with `exp` in loops before any other default.
- The spike of section 5 fails (SeaM or the boundary assume an array
  constant is a memory): then a UF array needs its own tag, still
  through `Ackermannizer`.
- Model reads: a z3 model value with an FP subterm is not read back
  (`z3HasFpTerm`); with completion a ground FP term evaluates to a
  numeral, so this should not arise for table entries. Check it in a test.

## 10. Decisions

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
