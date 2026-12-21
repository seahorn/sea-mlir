# Uninterpreted functions (proposal)

Status: accepted. The first version (sections 5 and 6, the refusals of
9.8) is implemented as `sea-vc --fp-math=uf` (first `--fp-exp=uf`, for
`sea.fp.exp` only; docs/design/FpMath.md, M10, made it one switch for the
math ops without an exact encoding, one function per (op, type, mode,
n), with run B within the declared bounds, FpMath.md 7.3); "As implemented" at the end
of section 6 lists where it differs from the text. User declarations
(`sea.uf`) and n-ary functions (section 7) are implemented; "As
implemented" at the end of section 7. Axioms and their manual instances
(9.1, 9.2, 9.6, 9.7) and unary triggers (9.4, 9.5) are implemented for
the math ops under `--fp-math=uf` and `sea.uf` calls; "As implemented" at the end of section
9. Decisions **D1** to **D8**: section 11 (D4 revised there).

## 1. Goal

Model, in the VC, operators and external functions that sea-vc cannot
encode, such as `exp`, or that a client leaves open, such as a function
it supplies. The VC treats each one as an uninterpreted function (UF) of
its arguments. An unsat answer then holds for every function with that
signature. A sat answer is a counterexample for the function the model
gives: a real one for a program whose function is that one. The tools do
not take sides between the functions: a UF-dependent answer is marked
(`uf=model`, `model-only=`), not discounted. For a function with an
implementation sea-run can compute (exp), a second run with it says
whether the counterexample also holds for that implementation (section
6), as extra information.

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

A UF is an Expr function: `exp(x)` is the application
`FAPP(fdecl fn.sea.fp.exp.<type>, x)`, not an array read. The first
version handles one function, `sea.fp.exp`, which is 1-ary. The Ackermann
lowering learns a second kind of read, a UF application, next to
`select(A, i)`: a table per function, keyed by the argument list (one
argument first), with the premise-free pair deciders, the model table,
`--ack-dump-pairs` and the counters it has for arrays. Nothing on the way
(SeaM, ARM, the memory encodings) ever sees an array that is not a
memory. A sat is replayed twice: once with the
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
  `exp(+0)` may get different UF values: more functions are allowed, the
  unsat answer still holds for exp.
- **A body-less `sea.uf` declaration** (later): the front end claims a
  deterministic, total, stateless function of the argument bits (no
  rounding-mode or errno state). Trusted, as the LLVM flags are, and
  counted: `assume.uf-function: funcs=<n> calls=<n>`.
- **A macro with `sea.uf`** (later): bodies are total and pure
  (PureFunctions.md, the body rules), so treating it as a UF rests on no
  assumption.

## 5. The VC (first version: `sea.fp.exp`)

- **The switch.** `--fp-math=refuse|uf`, default `refuse` (today's
  `vc.fp-op-unsupported`). It was `--fp-exp`, op-specific as **D1**
  said; FpMath.md M10 replaced it by one switch for the math ops without
  an exact encoding (exp, log, rsqrt; sqrt / reciprocal with `ulp`).
- **OpSem.** `uf` encodes `sea.fp.exp` on `fT` as `FAPP(fn.sea.fp.exp.fT,
  x)`, a declaration `(_ BitVec w) -> (_ BitVec w)`, and records the
  application with its argument list (9.3). The declaration's name is
  reserved in the unique-name check (prefix `fn.`, **D6**).
- **The rewriter and SeaM** see an n-ary-shaped `FAPP` of a declaration
  whose arity is above 0: an atom, as FP nodes are. The places that take
  an arity-1 `FAPP` of a 0-ary declaration for a constant (section 7,
  audit list) keep doing so; a UF application has an argument, so it is
  never one. A test pins this for each rule set that runs under
  `--fp-math=uf`.
- **Always lowered.** UF applications are lowered eagerly regardless of
  `--ackermannize=auto`: with a store in the query, the memory arrays are
  kept (or lowered as today) and the UF applications lowered; with
  Bitwuzla too, whose marshal takes no n-ary application.
  `--ackermannize=off` does not apply to them (**D2**). After the
  lowering no `FAPP` of a UF is left: every solver gets plain bit-vectors.
- **Only premise-free pair deciders.** The memory drops rest on GEP
  promises or A-INB: the stride rule, `--ack-own`, `--ack-arm`,
  `--narrow-offsets`, the cells plan, and the difference decider's
  layout values. None applies to a UF (invariant, with a test):
  only numerals, linear forms, residues and the layout-free difference
  decider. For float arguments that is in practice only numerals.
- **Binders.** A UF application under a quantifier or lambda (a box body kept
  under `--mem=lambda`) is refused in the first version (`vc.uf-binder`):
  the lowering lowers nothing in a query with a binder.
- **Cost.** Pairs count distinct argument terms after `cse` and
  hash-consing, not call sites: a loop-invariant call costs nothing. A
  pair is one w-bit equality and one implication, a few hundred clauses,
  small next to one bit-blasted `fp.mul`. Hundreds of distinct calls are
  fine; one `exp` per element of a 1024-element tensor (about 500k pairs)
  is not, and nothing decides two FP-result arguments apart. Tripwire: a
  warning `vc.uf-pairs-large` above a pair count (value to set from a
  measurement), with the counters `vc.ackermann-*` per UF.
- **Why not the solver.** z3 bit-blasts UFs only through
  `ackermannize_bv` under a 1000-lemma limit (about 45 calls) and falls
  back to its SMT core above it; its QF_FP tactic does the same. Our
  lowering is the same for every solver.
- **The arena paths** (`--rewrite-log`, `--terms`, sea-terms) refuse UF
  applications, as they refuse FP terms (`vc.fp-solver` / a new `vc.uf-arena`).

## 6. Counterexamples: two runs

- **Run A, the model's function.** Replay as today. At `sea.fp.exp` the
  interpreter takes the value from the model's table at the argument
  bits, as a nondet keyed by argument values (a new `ModelSource` entry
  next to `get` / `getCell`), and every computed value is validated
  against the model. A disagreement is exit 2, a bug, as always. A
  failing assert confirms the sat for the model's function.
- **Run B, the real function.** Same nondet inputs, the real `exp`, no
  validation (`replayOriginal`'s shape). Its assert fails: exit 1, a
  counterexample of the program, with a line saying whether it took the
  model's path (`uf-cex: confirmed path=same|diverged`). It does not:
  `uf-cex: unconfirmed diffs=<n>`, exit 10, with the table values that
  differ from the real ones (`uf.value: exp(<x>) = <model> real=<v>`).
- **Premise outcomes** (exit 4, e.g. a broken stride promise) are judged
  on run B, the program's own run.
- **Functions known by their signature.** Run B exists only for a
  function with an implementation the interpreter can run (exp). Many
  functions have none in the module: a front end's operator known only
  by its signature, or a function the user supplies (a model, a table, a
  linked body). For them the answer for the model's table (`uf=model`, or
  a sat run A confirms) is the answer, marked UF-dependent: a user can
  define a function that fails the program, and the tools take no side
  on which function is meant. No run B, no exit 10.

As implemented (first version):

- A confirmed counterexample is `result: sat`, status 0, as every
  confirmed sat (sea-vc's status 1 is an error); `path=diverged` adds
  `uf-cex: assert-at: <loc>`. The path is the sequence of program blocks
  each run enters.
- The lowering (include/sea/Expr/UfAckermann.hh) runs before the array
  Ackermann step, so the arrays, their relaxation and the cells plan see
  no application, and the array lowering is unchanged. Besides the value
  constant `ack.fn.sea.fp.exp.<type>.<k>`, each distinct argument gets a
  constant `ack.fn.sea.fp.exp.<type>.<k>.arg` equal to it: the model's
  table is read from these, so an argument that is an FP term (which a
  solver's model may not evaluate after the fact) still has its bits.
- The table is built from the applications of the solver-facing query
  (after `--simplify` / SeaM and the boundary), not from OpSem: OpSem
  keeps no list of the applications it made (dropped until a use, such
  as the instantiation of 9.3, needs one). An application the rewriting
  removes has no row; run A then reads the default 0 at it (counted in
  `vc.uf-model: defaulted=`, printed on every sat under `--fp-math=uf`).
  So does an application whose result is unused, unless a live
  application of the query has the same argument value (then its row).
  Run A's validation evaluates it at its argument's model value (an FP
  argument the query lacks: Bitwuzla's model completes its bits,
  FloatingPoint.md, "Model read-back") and compares the table's value
  there, a row if any application of the query has that argument, else
  the default, with the run's. Every application's value is compared; none is a don't-care.
- `--ack-dump-pairs` lists the array reads and pairs only; the UF
  applications and pairs are counted in `vc.ackermann-uf` but not dumped.
- A constant of the VC whose name has the prefix `fn.` is the error
  `vc.reserved-name`.
- The pair deciders are the numeral, offset and residue tests, the ite
  leaf-by-leaf test without layout values, and `--ack-decider`'s
  difference decider without layout values (it follows `--ack-decider`).
- A premise assert run B fails is status 4; the replay checks of run A
  (stride, narrowing, A-INB under `--seam`) stay on run A.
- Run B under `--ptr-companion=check` never confirms (its runs do not
  fail the assert of the program); the answer is then unconfirmed.
- An array read whose execution condition mentions an application counts
  as executed in the array lowering's model check (the condition is not
  evaluated on the lowered model).
- `--reach`: an unreachable answer holds for every function that agrees
  with exp at the constant arguments the lowering folds
  (the folders, ops without ulp), so for exp; that is what a vacuity check needs. A
  reachable answer holds for the model's table (run A, validated as
  before; under `--seam` its A-INB check runs the abstract program with
  the same table). Run B runs per reachable target too: a target it
  reaches, under `--seam` with its own A-INB check (the abstract program
  with run B's values, its steps in the ledger) not violated (undetermined:
  `inb=undetermined`), or a concrete run of `--reach-corpus` /
  `--reach-fuzz` reaches, is `uf=real`; the others `uf=model`
  (`reach.summary` counts them, `uf-model=`). Run B is a run of the
  program: its check finding it leaving an object before the target
  breaks A-INB, `replay=memory-error run=real` (without `inb=`, which
  describes run A), status 4, as run A's would. Run B leaving an object
  only after it reached the target keeps `replay=reached uf=real`, the
  rule of run A: the reachable answer rests on A-INB only for the prefix
  up to the target, which is a real execution. With a function known
  by its signature only (a `sea.uf` declaration) there is no run B and no such check. The mark is fixed when
  the target's record is made: a later run B that reaches it does not
  change it.
- The cut check of `--unroll-check-cuts`, with or without `--reach`: a
  cut reached only with the model's table is reported reached and marked
  (`unroll-bound-reached: ... uf=model`, `unroll-cuts: ... uf-model=<n>`,
  and the loops file's `reached_uf_model`),
  status 9 (Unroll.md, "Composition with a job").
- Run B is the only place that computes the real function: the
  interpreter's `NondetSource::ufValue` default (compute it) and
  `evalPureOp` in the list of differing values. A function without an
  implementation (a `sea.uf` declaration, section 7) skips run B and its
  sat is the model's.
- Refused: `vc.uf-binder`, `vc.uf-arena` (`--terms`, `--rewrite-log`,
  `--solver=arena`), `lemma.uf` (a lemma that mentions `sea.fp.exp`, only
  under `--fp-math=uf`; without it the module is refused as before).
- The tripwire `vc.uf-pairs-large` fires above 10000 constraints, a value
  not set from a measurement (hidden `--uf-pairs-warn`).

## 7. Later: user declarations and n-ary functions

- **IR.** `sea.uf` (unit attribute) on a private `sea.func`: integer and
  float arguments, one result; pointers, memories and structs refused
  (`uf.signature`), i1 arguments as bv1. sea-inline-calls keeps the calls
  of a `sea.uf` function; `sea-refuse-calls` and `vc.call-uninlined` let
  them through. No new op.
- **sea-link.** A definition replacing a `sea.uf` declaration keeps the
  attribute (the VC still abstracts; run B gets the body). Linking a
  reference body is how a counterexample of an external function is
  confirmed. Without a body the function is known by its signature
  (section 6): a sat confirmed by run A is the answer for the model's
  table (no run B, no exit 10), with the table printed (**D4**; revised
  in "As implemented").
- **n-ary.** A tuple-shaped `Read` / `Constraint` in a small lowering
  class that reuses `LinearForms` and the deciders, rather than threading
  tuples through `Ackermannizer` or concatenating the arguments into one
  index (which the rewriter may normalize, losing the tuple that lemma
  triggers match on, 9.7); `query-diff` on the array corpus as its
  gate.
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

As implemented (user declarations):

- **IR.** `sea.uf` is a discardable unit attribute (`sea::kUfAttrName`,
  `include/sea/Dialect/Sea/SeaOps.h`), verified by the dialect: on a
  body-less `sea.func` only (`uf.body`: a macro with `sea.uf` is later
  work), at least one argument and exactly one result (`uf.signature`;
  a 0-ary function would be a constant), integers or floats (the
  `sea.func` verifier), the symbol not starting with `sea.`
  (`uf.reserved-name`: `fn.sea.fp.exp.<type>` is a built-in name) and of
  letters, digits, `_`, `.`, `$` and `-` only (`uf.name`,
  `sea::isUfSymbol`: the name goes into `key=value` output, `names=`,
  `model-only=`, `fnval: fn=`, BRUNCH_STAT keys, and the input rows
  `fn.<name>@<args>=<v>`, as is). The kinds are in the verifier's
  message.
- **One name per function.** `sea::ufNameOf(op)`: `sea.fp.exp.<type>` or
  the callee's symbol; the VC declaration is `fn.<name>`, the replays'
  tables and the output use the same name.
- **Passes.** sea-inline-calls keeps the calls of a sea.uf declaration (in
  the program and in the copies of macro bodies); `call.undefined`, the
  postcondition, sea-refuse-calls (`lower.call-op`) and VCGen
  (`vc.call-uninlined`) let exactly these through. The other passes
  between parsing and the VC treat the call as a pure op of integers:
  sea-unroll copies it per context, sea-split-asserts and sea-check-inb
  keep it in their parts, whose modules (`--split-asserts`, `--check-inb`,
  the cut query of `--unroll-check-cuts`) get the declarations
  (`sea::copyUfDecls`). A theorem (a lemma with a body) that mentions
  one is refused by sea-vc and sea-split-lemmas (`lemma.uf`,
  `sea::firstUfApplication`, include/sea/Dialect/Sea/Uf.h, with or
  without `--fp-math=uf`); an axiom over one reaches sea-lower-lemmas
  (section 9). sea-seam-export
  refuses a call (`export.uf`: its schema has no function application). The declarations sea-summarize-loops `generate=` makes
  have no `sea.uf`: left undefined they stay `call.undefined`.
- **The VC.** OpSem encodes the call as `FAPP(fn.<symbol>, args)`, each
  argument and the result a bit-vector of its type's width (i1 a bv1;
  f16 / bf16 / f32 / f64 their bits: no FP term, so Yices and the
  `--z3-logic` without FP take a function over floats; the way a client
  abstracts FP ops before the VC),
  always: `SeaOpSem::setUfCalls` is set when the program has such a call,
  and the lowering, the model's table and the replays run as under
  `--fp-math=uf` (`SeaOpSem::ufAny`). No option is needed; `--fp-math=uf`
  stays about exp.
- **n-ary.** `UfAckermann` keeps the argument tuple per application (no
  concatenation): sharing when every component has the same linear form;
  a pair dropped when a component is decided apart (numeral, offset,
  residue, leaf, difference decider; the counter of the first such
  component); the premise is the conjunction of the equalities of the
  components whose linear forms differ. Each argument gets its constant,
  `ack.<f>.<k>.arg` for a 1-ary function (unchanged), `ack.<f>.<k>.arg.<i>`
  for an n-ary one. A symbol such as `f.0.arg` can make two functions'
  fresh names meet: `vc.uf-name-clash`. `UfModel` keys a table by the
  argument tuple; `defaultCell(decl, idx)` takes an application of the
  declaration to numerals as `idx` for any arity.
- **Congruence per declaration.** The pairs are made per function
  (`UfAckermann::pairs`), so a declaration kind without congruence (a
  nondeterministic model: equal arguments, different results, an open
  question) would skip them for its declarations and keep the rest
  (each application its own constant, the table per call site). Not
  implemented: every sea.uf declaration is a function.
- **Ledger.** `assume.uf-function: funcs=<n> calls=<n> names=<list>`: the
  declarations the VC applies and the encoded calls (trusted, section 4).
  sea.fp.exp under `--fp-math=uf` adds nothing to it (exp is a function by
  its semantics).
- **No sides** (D4 revised). A sea.uf declaration stands for a function
  the module does not define: an external operator, or a function the
  user supplies. The tools do not prefer one function over another: a sat
  is a counterexample for the model's function, a real one for a program
  with that function, and marked as depending on it. Run A takes the
  values from the table (`ModelSource::ufValue`, validated as every
  replay) and prints them as sea-run does (`fnval: fn=<f> arg=<a>[,<b>...]
  value=<v> origin=model|default`, one line per function and argument
  tuple; float components also as values, `floats=<f>(1.5)=-0`; sea-run
  replays the counterexample from these lines), and the sat is
  `uf-cex: model model-only=<f,...>`, `result: sat`, status 0: no run B,
  no status 10. With sea.fp.exp under `--fp-math=uf` too, run B runs for
  exp and takes the sea.uf values from the table; its `uf-cex:` line ends
  with `model-only=`. The replay of the original program (summaries,
  `--replay-original`) takes them from the table too.
- **The mark `uf=model`** means UF-dependent: the answer holds for the
  values the run took for the uninterpreted functions (the model's table,
  or a concrete run's), not for every function. A target a run reaches
  after taking a sea.uf value is `uf=model`; one reached before any is
  `uf=real` (without `--fp-math=uf` run A is that run); a concrete run of
  `--reach-corpus` / `--reach-fuzz` alike: a target it reaches after
  taking a sea.uf value from its table is `uf=model`, one before any
  `uf=real` (`ReachHit::ufDependent`, `FuzzNondetSource::ufTaken`). A cut job whose sat depends on the table marks the cut
  `uf=model`: the cut is reached for that function (status 9 as before).
  A summarized program's sat that depends on the table ends its
  `summary-cex: unconfirmed` line with `uf=model`.
- **Parts.** A `--split-asserts` / `--check-inb` part line ends with
  `uf=model` when the part's sat depends on the table (`model-only=`, or
  unconfirmed under `--fp-math=uf`); `--split-asserts` relays the part's
  `fnval`, `uf-value` and `uf-cex` records with `part=`. A `--check-inb`
  part sat with `uf=model` is a bounds violation for the model's
  function, a real violation of a program with that function: the job
  is sat, as for any part, with the dependence marked.
- **sea-run** executes a call: its value is an input keyed by the
  function and the argument bits (`InputSource::ufValue`,
  `FuzzNondetSource::ufValue`), one per argument tuple in a run (the
  interpreter's table of the run: the source is asked once per tuple, so
  equal arguments give equal values, as the VC's congruence). Sources:
  rows `fn.<name>@<arg>[,<arg>...]=<value>` of `--input` / `--input-file`
  (argument bits unsigned decimal or 0x hex, no sign; a comma between the
  arguments of a row does not split `--input`'s list), else the
  missing-input policy (`--missing=error` stops the run,
  `interp.uf-value`; `zero`; `random`, seeded); the fuzzer draws, mutates
  and keeps them as it does nondet values (its dictionary, its corpus
  files). A row naming no sea.uf declaration (nor a definition that
  replaced one, `--link-override-uf`), of another arity, or with
  an argument wider than its type is `interp.input-fn`. The run prints
  `fnval:` per function and tuple (origin `input`, `zero`, `random`,
  `fuzz`), and `--input-file` reads the lines back, so a run, a fuzz
  finding or a sea-vc counterexample replays.
- **sea-link** refuses a definition of a sea.uf name (`link.uf-defined`)
  and a sea.uf and a plain declaration of one name (`link.uf-mismatch`).
  With `--link-override-uf` (sea-vc, sea-run; `sea-link{override-uf=true}`)
  a definition of the same signature replaces the declaration and the
  attribute goes with it (warning `link.uf-overridden` per function): the
  function is its body from then on, inlined by sea-vc and run by
  sea-run, so a user swaps a function for an implementation. sea-run
  accepts rows `fn.<f>@<args>=<v>` of the replaced function (the `fnval:`
  lines of a sea-vc counterexample) and compares each with the body's value
  when the run reaches that argument: a row that differs warns
  `interp.fn-row-overridden-differs`, and `fnrows: overridden= agree=
  differ= unused=` counts them. The text's
  "keeps the attribute" (the body as run B) is not implemented.

## 8. Not in the first version

- Lazy and native modes as user switches: `--ack-relax` may take UF pairs
  as candidates if that comes free; `--ro-arrays=uf` already measures the
  native case.
- Point refinement (`f(v) = real(v)` after run B, solve again): sound only
  with a real function, and it may not converge on floats (**D5**).
- Lemmas over UFs beyond what the first version must allow for:
  section 9.
- Special values of `exp` (NaN, infinities, zeros) as constraints at each
  read: closed without an encoding change. The program wraps
  the op in a `sea.func` that selects the exact value at the special
  inputs and applies the op otherwise (FpMath.md, O-M4;
  docs/agents/sea-vc/uf.md, "Special values and known cases: a
  wrapper").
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
version, but the first version must not close any of it off (9.8).

### 9.1 What a lemma over a UF is

Today a lemma is a theorem: `assume R; B; assert E` is an obligation
that sea-vc proves, and an application `assert R(t); assume E(t)` uses
it (Lemmas.md). Over a UF the obligation cannot be proved with f
abstract: it then says "for every function f", which is false for
`exp(x) > 0`. A lemma over a UF has one of two kinds:

- **axiom** (new; a unit attribute `axiom` on `sea.lemma`, no body): no
  obligation in the VC; its evidence and accounting are in 9.6. A
  built-in such as `sea.fp.exp` has no body, so lemmas about it are
  axioms. So are lemmas about a body-less external function.
- **theorem** (the existing lemma) about a function with a body: its
  obligation is proved with f concrete. `sea-lower-lemmas` copies R, B
  and E into the obligation branch before sea-inline-calls; it tags the
  `sea.call` copies it makes there (`sea.uf_concrete`), and
  sea-inline-calls inlines tagged calls of a `sea.uf` function. The
  program's branch keeps f abstract, the obligation's branch has it
  concrete, and the branches are separate executions, so one query
  still works; the `sea-split-lemmas` part `which=lemma.<L>` gets the same
  tag. The choice is per call site, not per function.

The unexpected effect this avoids: without the tag, the obligation lands
in the program's query with f uninterpreted, and a true lemma about the
body's f fails with a counterexample for another function.

### 9.2 What an instance is

An instance of an axiom with requires R and guard G (`when`; each true
when absent) is `R(t) & G(t) -> E(t)`, not `assume E(t)` alone:

- an automatic instance at every application cannot assume E outright
  (its condition is often "x is not NaN", false at some applications);
- the existing `mode=assume-implication` form is this, per module; an
  axiom gets it per lemma, with its name (`apply.L.k.implication`), so a
  false instance is reported as such in run B and never confused with a
  blocked assume.

As for a theorem (and in Dafny and Why3), an axiom's requires R is the
obligation of the call site of an explicit application, `assert R(t)`
before the instance; as for a Dafny `{:axiom}` lemma, the ensures is
known only where R holds, so R is in the instance too: the instance is
the axiom's fact at t, whatever the call site checks (mode
`assume-implication` drops the assert). The guard G is the condition of
the fact without a call-site obligation. A trigger fires where nothing
establishes R, so a trigger axiom's requires must be the constant true
(`lemma.trigger-requires`; Lemmas.md, "Axioms").

An instance is **local**: an assume at its application, encoded as any
other (`OpSemContext::addScopedSide`, guarded by its block). There are
two independent levels, and the axioms of a program belong to the first:

- **Programs.** The language is extensible by functions, UFs and
  axioms. An axiom is global (`forall x. R(x) & G(x) -> E(x)`); it is
  used by application, and an instance is a local
  `assume(!R(t) | !G(t) | E(t))` at the application point. Instantiation
  is sound, the program transformations preserve meaning (unsat), and the
  two compose, so no transformation can make an instance wrong: a fold
  of its operands by a fact of the paths through it (sea-assume-fold,
  sea-range-fold, sea-prune-edges) is exact for it as for any assume.
  An instance serves another use only when its application dominates the
  use. "Global" for an instance means moving it to a dominating position
  (its own context, under no path condition, where other rewrites become
  possible); that is a program transformation of its own, with a
  use-def problem for operands defined on paths. Design only, not built.
- **The VC.** The Expr language is built in (bit-vectors, arrays,
  SeaM). Theory axioms there are instantiated at the VC level, may be
  shared, and are global.

The two are not mixed: a program axiom is never encoded as a VC-level
global fact. The soundness argument would then rest on every program
transformation keeping every instance valid on every path, which none
of them maintains. Expr-level axioms (a theory of floats, or generic
theories with user-supplied functions and axioms) are possible future
work with no use yet; the user level is MLIR, not the Expr language.
Test: test/VC/uf-axiom-instance-local.test (path-fact folds of an
instance's operands; each gave a wrong unsat when the VC made the
instance a global conjunct).

A `sea.apply` needs its operands in scope: an instance over two calls in
sibling branches has no point both dominate. That limits manual
instances of binary axioms; such an instance has no place in the
program (an instance at the Expr level would be a global VC fact, which
the two-level rule above rules out for program axioms; 9.5).

### 9.3 One table of applications

The applications of a UF come from three sources: the program's calls,
the terms of manual instances (an instance of `to_int(from_int(x)) = x`
makes the application `to_int(from_int(x))`), and automatic instances.
All of them go into one table per function before the Ackermann pairs
are made. OpSem records each application's argument list where it
creates it, so the table never recovers arguments from a rewritten
index.

For manual instances this is a reason for eager Ackermann beyond cost:
with hash-consing only, an instance about `exp(x)` says nothing about
`exp(y)` where y = x holds but y and x are different terms (a value
loaded from memory, a sum written another way); the pair
`x = y -> exp(x) = exp(y)` carries the instance over. Automatic unary
instances do not need the pairs: every application gets its own.

### 9.4 Triggers

- **Unary** (direction 1): an axiom whose variables are covered by one
  application `f(x...)` is instantiated at every distinct application of
  f.
- **Nested patterns** (direction 2), such as `to_int(from_int(x)) = x`:
  the trigger is a minimal sub-application covering all variables,
  here `from_int(x)`; the instance creates the rest (`to_int(from_int(x))`)
  and the pairs connect it. Matching the whole pattern syntactically
  would miss `a = from_int(x)` stored, loaded as b and passed to
  `to_int(b)`: no application of `to_int` has an application as its
  argument. With the inner trigger, the instance's `to_int(from_int(x))`
  and the pair `from_int(x) = b -> to_int(from_int(x)) = to_int(b)` give
  `to_int(b) = x`.
- **Binary** (monotonicity, `x <= y -> f(x) <= f(y)`): one instance per
  ordered pair of applications, n(n-1). Only the pair enumerator of the
  Ackermann lowering is shared, not its deciders: they decide `x = y`
  impossible, while a monotonicity instance matters exactly when x and y
  differ.

Automatic instantiation runs one round: the applications an instance
creates join the table (for the pairs) but are not instantiated again.
Deeper rounds are an option when a use needs them. Counters per lemma
(`uf.instances: lemma=<L> n=<n>`) and a tripwire on instance count and
on instance term size (an axiom with arithmetic in E, such as
`exp(x + y) = exp(x) * exp(y)`, costs one `fp.mul` per ordered pair).

Later, model-based instantiation uses the same table: after a sat,
evaluate each axiom on the model's table and add the instances it
violates (the `--ack-relax` loop, with axiom instances as candidates
next to the pairs).

### 9.5 Where instantiation runs

- **By hand or by an agent**: `sea.apply @L(%x)` of an axiom in the
  program. The agent sees the IR and the model's table (`uf.value:`
  lines of an unconfirmed counterexample) and adds the instance that
  rules the table out. First to build; it needs no matching.
- **Unary triggers**: an IR pass that inserts `sea.apply @L(args)` after
  each UF op or call, before sea-lower-lemmas. Then OpSem, the rewriter,
  `solverTerm`, the unique-name check, Origins (callsite locations),
  `--smt2`, unrolled copies, sea-run and replay all apply unchanged;
  duplicate instances hash-cons away.
- **Binary and nested triggers**: at the Expr level, on the table,
  because two applications need not share a dominating point. This needs
  OpSem to execute a lemma region over placeholder arguments (a
  template), passed through `solverTerm` before substitution, with an
  Origin naming the lemma and the triggering applications. Built when a
  use needs it. Superseded for program axioms by 9.2: an Expr-level
  instance is a global VC fact. Open: binary instances at a point that
  dominates both applications (the move of 9.2), or Expr-level theory
  axioms.

### 9.6 Evidence and accounting

The checks on concrete runs find false axioms in counterexamples, not
in proofs:

- sea-run at a `sea.apply` of an axiom checks R(t) (assert-failed) and
  evaluates the instance with the real function (`lemma-violated` as
  today), so every run, fuzz run and replay tests the axioms it applies;
- run B (section 6) evaluates every axiom on every application it
  executes and reports a violation as an error: the axiom is false for
  the function that run computes.

An unsat has no run, so it rests on the axioms of its instances:

- `assume.uf-axiom: lemmas=<n> instances=<n>` whenever an instance is
  in the query, with each lemma's check state
  `check=exhaustive|sampled|none`. Only an exhaustive check over the real
  function discharges an axiom (16-bit floats; a single f32 argument is
  feasible); sampled and none leave it trusted.
- A consistency query: the side conditions, pairs and instances without
  the negated property, on the program's own branch. Unsat means every
  execution falsifies an instance on its path:
  contradictory axioms, or axioms the program's facts contradict (the two
  look the same). As implemented it is a vacuity warning, not a verdict
  (below).
- Later: which axioms an unsat needed (assumption literals, or a solve
  without them).
- Axioms are not obligations: they are left out of
  `assume.lemma-obligations`, get their own role in the `sea-split-lemmas`
  manifest, and the rule that unused lemmas are checked too means, for
  an axiom, its check job.

### 9.7 Effects on the rest

- `--split-asserts` parts: an instance is an assume, kept or dropped
  with its block: sea-split-asserts prunes a part to its assert's cone,
  and an instance outside it is on no path to the assert (exact).
- Lemma regions may mention a UF: `sea.fp.exp`, or a call of a `sea.uf`
  function, which sea-inline-calls keeps in the copies of R and E it
  inlines (untagged), so the instance's application is the program's UF.
- `--reach` and the jobs that drop the program's asserts: an axiom
  instance is a fact about functions, not about the program, so these
  jobs keep it.
- n-ary functions: the tuple-shaped table entry (section 7), not a
  concatenated index, which the rewriter may normalize and so lose the
  tuple that triggers match on.
- The arena paths refuse, as for UF reads.

### As implemented (axioms)

- **Syntax.** `axiom` is a unit attribute of `sea.lemma`; an axiom has no
  body region (printed without `body`), no `engine` / `z3_params`
  (`lemma.axiom-engine`), an optional guard region `when` (axioms only,
  `lemma.when-theorem`), and its requires / when / ensures must mention an
  uninterpreted function, in a region or a macro they call
  (`lemma.axiom-no-uf`, checked by sea-lower-lemmas and
  sea-split-lemmas). Which ops are applications of which function is one
  helper, `sea::ufApplication` (`include/sea/Dialect/Sea/Uf.h`):
  `sea.fp.exp` (function `sea.fp.exp.<type>`) and a `sea.call` of a
  `sea.uf` declaration (function: its symbol; n-ary), the names of
  `sea::ufNameOf`, the VC's `fn.` name less its prefix;
  `sea::firstUfApplication` finds one in a region or the macros it calls
  (lemma.uf, lemma.axiom-no-uf).
- **Theorems.** A lemma with a body that mentions a math op without an
  exact encoding (`sea.fp.exp`; sea-vc under `--fp-math=uf`,
  sea-split-lemmas always, since sea-vc refuses the op otherwise) or a
  `sea.uf` call stays refused (`lemma.uf`, sea-vc and sea-split-lemmas):
  the call-site tag of 9.1 is not built. An axiom is applied in a program only
  (`lemma.axiom-apply-place`): a theorem resting on an axiom has no use yet.
- **Instances.** sea-lower-lemmas lowers an application of an axiom to
  `sea.assert` of R(t) named `apply.<A>.<k>.requires` (mode
  `obligations` only, and only when R is not the constant true), then
  `sea.assume` of `!R(t) | !G(t) | E(t)` (a constant-true R and an
  absent G left out) named
  `apply.<A>.<k>.implication` with the discardable attribute
  `sea.axiom = "<A>"` (`kAxiomInstanceAttr`). OpSem encodes it as any
  assume, guarded by its block (9.2); the mark is bookkeeping (the
  ledger, the consistency query, run B's `uf.axiom-violated`).
  `--sink-assumes` leaves the instances in place with their mark and
  sinks the other assumes (exact: an instance is an assume of its
  block). The instance's applications are
  terms of the query, so they are in the one table the UF lowering builds
  from the solver-facing query, before the pairs (test: an instance at y
  and an assert at x, x = y assumed, needs the pair).
- **Ledger.** `assume.uf-axiom: lemmas=<n> instances=<n>` and per axiom
  `uf.axiom: <A> instances=<n> check=none`, counted on the program before
  the lowering (after `--unroll`: each copy counts), when the program has
  an instance; `--check-inb` / `--split-asserts` jobs print the line and
  list `uf-axiom` in `under=`. `check=none` always: the exhaustive and
  sampled check jobs are not built.
- **Evidence.** sea-run at an application: R false is `assert-failed`;
  G true and E false is `lemma-violated` (`axiom violated: @A`); G false
  is no failure. The
  interpreter stops on a false lowered instance (an assume with
  `sea.axiom`) with `lemma-violated`, not `assume-blocked`. Run B of a sat
  (and of a `--reach` model) that stops there is error
  `uf.axiom-violated`, status 4: a broken premise of the answer. Run B
  exists for exp only: a `sea.uf` has no implementation (a definition
  linked with `--link-override-uf` replaces the declaration, and the
  function is no longer uninterpreted). For a `sea.uf`, sea-run checks
  the axioms with the values the run takes (input rows, `--missing`, the
  fuzzer): a value that breaks one is `lemma-violated`, a statement about
  that function, not about which function is meant.
- **Override.** `--link-override-uf` replaces a `sea.uf` declaration by a
  definition: the use is to run the program with an implementation. sea-link
  marks the definition `sea.uf_overridden` (`kUfOverriddenAttrName`), and
  the axioms over the declaration keep their function: a call of the
  definition is an application for `sea::ufApplication` (their trigger,
  the verifier's `lemma.trigger`), not an uninterpreted function
  (`sea::ufCallee` is null: inlined, no `fn.` in the VC). sea-run checks
  them on the body's values: manual applies and the triggers at each call
  of that name. In the VC such an axiom is no longer a fact to trust: the
  function has a body, so the axiom is a claim about it, and
  sea-lower-lemmas proves it as a theorem (`sea::proveOverriddenAxioms`,
  warning `link.uf-axiom-proved`): a discharged premise with a ledger,
  never a trusted mark.
  - The theorem. Axiom A with requires R, guard G (`when`) and ensures E
    becomes the theorem with requires R and ensures `!G | E` (E when there
    is no guard), body one `sea.lemma.end`, no `trigger`. A theorem has
    no `when` (`lemma.when-theorem`), so G moves into the ensures; it
    cannot move into the requires, which an application asserts at the
    call site, where nothing establishes G.
  - Meaning kept. The axiom's fact is `R & G -> E`. The obligation is
    `assume R; assert !G | E`, which fails on exactly the arguments where
    `assume R & G; assert E` fails (R, G and not E): it proves `R & G ->
    E` on the body, a branch `lemma.<A>` of the run as for any theorem.
    An application is `assert R; assume !G | E`; the axiom's was `assert
    R; assume !R | !G | E`, the same assume on every execution that
    passes the assert. In mode assume-implication both are the assume of
    `!R | !G | E`.
  - Ledger. The applications rest on the obligation: the program's
    `sea.lemmas` names A, `--check-inb` and the other jobs that drop the
    asserts report it in `assume.lemma-obligations`, `--split-asserts`
    gives its obligation a part. It is no longer an axiom of the run:
    no instance, not in `sea.axioms`, `assume.uf-axiom` or the
    consistency query.
  - Triggers. A trigger axiom keeps its instances, now applications of
    the theorem, sound because the obligation is checked. sea-vc
    instantiates the triggers before the lowering of lemmas with the
    calls of a linked body kept only when its function is a trigger
    function (`sea::inlineCalls(module, keep)`), so each call of it is
    still an application, and inlines the body after the lowering. Every
    other macro, linked bodies of other functions included, is inlined
    before the instantiation, as without an override: a trigger function
    applied in such a body gets its instances (test: a linked body that
    calls a `sea.uf` with a trigger axiom). In sea-instantiate-axioms a
    call of a linked body of a function that is no trigger function is a
    macro call (`uf-instantiate.call` when it reaches a trigger
    application: inline first). A kept call whose body applies another
    trigger function with a linked body is refused (`uf-instantiate.call`):
    inlined after the instantiation, that application would get no
    instance, while sea-run checks the trigger there. One whose body
    applies a `sea.uf` or math op is `link.uf-axiom-mixed` below (the body
    is in the regions of the kept function's axiom).
  - Refused: such an axiom that also mentions a function the VC does not
    interpret (a `sea.uf` declaration or a math op without an exact
    encoding, in its regions or a macro they call, the linked body
    included), `link.uf-axiom-mixed`: no obligation proves a fact about
    it. sea-split-lemmas refuses such an axiom,
    `split-lemmas.axiom-overridden`, until there is a use for it: it would
    have to give the theorem a part and leave it out of the manifest's
    `axioms`, which changes what the oracle `utils/check-lemma-split.py`
    accepts (LemmaJobs.md, section 4).
- **Consistency query.** On by default (`--uf-axioms-consistency`, the
  cost is one more encoding and solve, only after an unsat whose encoded
  query has an instance; a sat already shows the facts consistent): the
  query's side conditions without the negated property, restricted to
  the program's own branch (every obligation selector of the lemma
  lowering false, `kLemmaSelectorAttr`: an obligation branch has no
  instance). Sat: `uf.axioms-consistency: consistent`. Unsat: solved
  again without the instances; sat there is `vacuous-with-axioms`:
  every execution of the program falsifies an instance on its path, so
  the unsat holds for every function satisfying the axioms
  and says nothing of the property. The check cannot tell contradictory
  axioms from a true axiom that a program assume contradicts, so it takes
  no side: warning `uf.axioms-vacuous`, `result: unsat`, as for a vacuous
  lemma. The instances are local, so the query is sat as soon as one
  execution passes every instance on its path: an execution an instance
  blocks is not reported when another one passes (as for an ordinary
  assume). Unsat there too is `vacuous` (the program's facts alone are
  unsat; the unsat does not rest on the axioms), `result: unsat`. Not
  built (open): replaying the model of the query without the instances
  with the real exp, which would tell a false instance there
  (`uf.axiom-violated`) from a program vacuous under the axioms. The runs
  take the premises of the run whose unsat they check (none after the
  `--seam-out-of-object=fallback` rerun). Unknown: warning `uf.axioms-consistency-unknown`, the unsat
  stands. The runs print nothing else (their output is discarded). Not run
  (`uf.axioms-consistency: skipped reason=split|unroll-check-cuts|
  check-mode`) under `--split`, `--unroll-check-cuts`, `--seam-check` /
  `--narrow-check` / `--eq-audit`, nor under `--reach`; each part of
  `--split-asserts` / `--check-inb` is a run of its own and checks itself.
- **Jobs.** `--reach`, `--check-inb` (mode assume-implication) and
  `--split-asserts` keep the instances. `--split-asserts` prunes a part
  to its assert's cone; an instance outside it is on no path to the
  assert. The `sea-split-lemmas` manifest gives axioms the role
  `axiom` and no part (LemmaJobs.md, "The manifest"); its `main` keeps
  the axioms and their applications, which the part's run instantiates
  and lowers as the module's run does, and a lemma part keeps none (no
  obligation has an instance; LemmaJobs.md, section 4).

### Example: monotonicity of exp

Monotonicity is a binary axiom, applied by hand at the two arguments;
x <= y is its guard:

```mlir
sea.lemma @exp_mono axiom requires {
^bb0(%x: f32, %y: f32):
  %t = sea.const 1 : i1
  sea.yield %t
} when {
^bb0(%x: f32, %y: f32):
  %le = sea.fp.cmp ole, %x, %y : f32
  sea.yield %le
} ensures {
^bb0(%x: f32, %y: f32):
  %ex = sea.fp.exp to_nearest_even %x : f32
  %ey = sea.fp.exp to_nearest_even %y : f32
  %ok = sea.fp.cmp ole, %ex, %ey : f32
  sea.yield %ok
}
// in a program, with %x and %y in scope:
sea.apply @exp_mono(%x, %y : f32, f32)
```

The instance is `!(x <= y) | exp(x) <= exp(y)`, an assume that holds
whatever the arguments are. The program does not assume `x <= y` for the
apply to be sound: a program that asserts `(x <= y) -> exp(x) <= exp(y)`
is proved by the apply alone, a program that assumes `x <= y` and
asserts `exp(x) <= exp(y)` is proved with it, and an apply where x > y
is possible fails nothing. Written as requires instead, `x <= y` is the
call site's obligation: the apply asserts it (`apply.<A>.0.requires`),
and a program that does not establish it fails there. Without the apply,
congruence does not give either (`uf-cex: unconfirmed`). A bounded exp
(`sea.fp.exp ... ulp 2`) is another function and needs its own axiom
over the bounded op; sea-run, which draws or reads its values within the
bound, reports `lemma-violated` for rows that are each within the bound
and out of order. The test is `test/VC/fp/exp-uf-mono.test`.

### As implemented (triggers)

- **Syntax.** `trigger` is a second unit attribute of an axiom
  (`sea.lemma @A axiom trigger`; `lemma.trigger` on a lemma that is no
  axiom): the author's opt-in to automatic instances. The trigger is
  inferred, not written: the application in requires / when / ensures
  whose operands are the axiom's arguments in order (`sea::triggerOf`);
  none, or applications of two functions that qualify, is
  `lemma.trigger`. A unary trigger only; nested and binary patterns are
  not built. The requires of a trigger axiom is the constant true
  (`lemma.trigger-requires`): its condition is `when`, so a triggered
  `sea.apply`, the plain op the pass inserts, lowers to the instance
  alone; no mark tells it from a manual apply, and none can be forged.
- **Not built: `trigger { terms }`.** A block naming the trigger terms
  explicitly (for nested and binary patterns, 9.4) instead of the
  inferred unary one. Design only: the unit `trigger` stays until a use
  shows how the block should match and what it instantiates.
- **The pass.** `sea-instantiate-axioms` (module pass,
  `lib/Transforms/InstantiateAxioms.cpp`): for each trigger axiom and each
  application of its function in a program block, `sea.apply @A(args)`
  right after the application, at its location. One round: it walks the
  programs only, so the applications in the axioms' regions (copied into
  the program later by sea-lower-lemmas) get none. Several axioms on one
  function each get an instance, in module order. Refused: an application
  in a `sea.loop` body or any non-program region
  (`uf-instantiate.region`: sea.apply is allowed in program blocks only)
  and a `sea.call` whose macro reaches an application of a trigger
  function (`uf-instantiate.call`: inline first). An application at
  another type is another function (`sea.fp.exp.f64` is not
  `sea.fp.exp.f32`).
- **In sea-vc.** `--uf-instantiate=unary` (default) runs sea-inline-calls,
  then the pass, before sea-lower-lemmas, when the module has a trigger
  axiom; `none` leaves only manual instances and warns
  `uf.trigger-unused`. The default acts only on axioms marked `trigger`,
  so a module without the attribute is unchanged; whether instantiation
  should be on for every axiom is open. The instances are lowered as
  manual ones; an unrolled loop has one instance per copy
  (`assume.uf-axiom` counts them after `--unroll`); replay runs the
  lowered program, so it sees them. Duplicates (two applications at one
  argument) hash-cons in the query.
- **sea-run.** On a module with trigger axioms, sea-run checks each at
  every application of its function it executes, as an implicit
  `sea.apply` (message `axiom violated: @A (trigger) ...`, status
  `lemma-violated`), with no pass: in program blocks, `sea.loop` bodies
  and macros, not inside a lemma's own requires / ensures (one round).
  After `sea-opt --sea-instantiate-axioms` the explicit apply checks it
  once more, with the same answer.
- **Counters and tripwires.** `uf.instances: lemma=<A> n=<n>` per trigger
  axiom (before the unrolling). Warnings `uf.instances-large` above
  `--uf-instances-warn` (default 1000) instances in all and
  `uf.instance-size-large` for an instantiated axiom with more than
  `--uf-instance-size-warn` (default 64) ops in requires / when /
  ensures. Both
  values are untuned.

### 9.8 What the first version must do now

- Refuse a lemma whose regions mention a UF (`lemma.uf`) until the axiom
  kind and the call-site tag exist: otherwise its obligation lands in
  the program with f abstract (9.1).
- Build the UF table in a step that can take applications from other
  sources than OpSem, and record each application's argument list where
  OpSem creates it (9.3).
- Name each UF once (`fn.sea.fp.exp.<type>`), so that a lemma's
  `sea.fp.exp` is the program's.
- Keep instances named and located (`apply.L.k.implication`) when they
  come, never plain assumes.
- Do not let OpSem assume that a lemma region runs inside a program
  block (no code now; it keeps the template path of 9.5 open).

## 10. Risks

- The quadratic case (section 5): many distinct FP-result arguments.
  Measure on kernels with `exp` in loops before any other default.
- `Ackermannizer` is keyed on `select(A, i)` and carries memory fields
  per read (`nodes`, `plain`, narrowed offsets): the UF kind of read
  must not reach the memory-premised code paths. A separate small table
  class sharing `LinearForms` and the deciders may be simpler; the
  implementer decides, with `query-diff` on the array corpus as the gate
  that arrays are unchanged.
- Model reads: a z3 model value with an FP subterm is not read back
  (`z3HasFpTerm`); with completion a ground FP term evaluates to a
  numeral, so this should not arise for table entries. Check it in a test.

## 11. Decisions

- **D1.** First version: `sea.fp.exp` only, behind `--fp-exp=uf`, as a
  UF application (`FAPP`) lowered by the Ackermann step; user
  declarations next, n-ary after a use. Accepted. (Now `--fp-math=uf`,
  FpMath.md M10.)
- **D2.** UF applications always lowered eagerly, whatever `--ackermannize`
  says; no lazy / native switch in the first version; counters and a
  pair-count warning. Accepted.
- **D3.** Exit 1 only from run B, with `path=same|diverged`; unconfirmed
  is exit 10. Accepted.
- **D4.** No `--uf-value` inputs: a body-less `sea.uf` is replay-only;
  a reference body comes through `--link`. Accepted. Revised for the
  implementation: no sides between functions; a body-less `sea.uf`
  function's sat is a counterexample for the model's function
  (`uf-cex: model`, status 0), marked UF-dependent; sea-run executes the
  calls with input rows, the missing-input policy or the fuzzer's
  values; `--link-override-uf` swaps in a body (section 7, "As
  implemented").
- **D5.** Point refinement out of the first version. Accepted.
- **D6.** The prefix `fn.` (free today; `uf.` is taken by
  `--ro-arrays=uf`), reserved in the unique-name check. Accepted.
- **D7.** No separate check of a `sea.uf` macro's body: run B runs the
  same body. Define the sea-link rule of section 7 instead. Accepted.
- **D8.** Lemmas over UFs (section 9): an `axiom` kind with no
  obligation in the VC; theorems about a function with a body proved
  with a call-site tag that keeps f concrete in the obligation; instances
  `R -> E` as named global conjuncts (revised: `R & G -> E` with the
  guard `when`, R also asserted at a manual application, Lemmas.md
  "Axioms"; revised again: an instance is a local assume at its
  application, never a VC-level global fact, 9.2); one table of
  applications shared
  with the Ackermann pairs; triggers on a minimal sub-application. Order:
  manual `sea.apply` of an axiom, then an IR pass for unary triggers,
  then binary and nested triggers (at the Expr level, which 9.2 now
  rules out for program axioms: open) with a use. An unsat
  that rests on axioms says so (`assume.uf-axiom`, check state per
  lemma), with a consistency query. Until then the first version refuses
  a lemma that mentions a UF (`lemma.uf`). Accepted.
