# Lemma jobs: split by lemma, an engine per lemma

Status: the split by lemma (section 4: `sea-split-lemmas` and its
manifest) is implemented, with the ledger count of section 3, and so is
an engine per lemma (section 5), D10 included; `split-asserts.lemma` is
a refusal of `sea-split-asserts` (section 4); and so is the oracle
(section 7, `utils/check-lemma-split.py`); the user docs are
docs/guide/lemmas.md ("An engine per lemma", "Lemmas as separate
jobs"). Builds on docs/design/Lemmas.md (the
lemma ops, their lowering and the `assume.lemma-obligations` ledger name)
and answers FloatingPoint.md O19 (an engine per lemma). O20 (Lean as an
engine) uses the same split and keeps its own design.

Two features:

1. **An engine per lemma**: a `sea.lemma` names the solver that proves its
   obligation (Bitwuzla for an FP lemma while the program's queries run
   under z3 or Yices).
2. **Split by lemma**: a pass `sea-split-lemmas` turns a module into
   separate programs, one for the program's own check (`main`) and one per
   lemma (`lemma.<L>`), with a manifest that says what each part is, which
   engine proves it, and which lemmas it rests on. An external driver runs
   the parts, keeps their results and checks that every part is closed.

sea-mlir provides exact, checkable splits and per-part facts. Scheduling,
caching, retries and tracking which part ran where stay in the driver.

## 1. Primer

A **lemma** L has a requires R, a body B (guiding asserts and case splits)
and an ensures E over integer or float arguments x. Its **obligation** is
the program `assume R(x); B(x); assert E(x)`. An **application**
`sea.apply @L(t)` means `assert R(t); assume E(t)`. If every obligation
holds, the assumed ensures remove no execution, so the program's answer
is the answer of the program with each application replaced by
`assert R(t)` (Lemmas.md, "Semantics": induction over the apply graph,
which the verifier keeps acyclic, `lemma.cycle`).

Today one `sea-vc --lower` run checks both: `sea-lower-lemmas` adds one
branch per obligation to each program, chosen by an i1 nondet `lemma.<L>`
at a new entry block. The one query is sat iff the program branch or some
obligation branch fails. `--split-asserts` makes one process per assert
of that program, the obligation's asserts first, but still inside one
sea-vc job, with one solver (a lemma's `z3_params` only tune z3).

Two things do not fit in that job:

- A lemma whose prover is not the program's: an FP fact that Bitwuzla
  proves and z3 does not; later a nonlinear fact proved in Lean (O20).
- Reuse and distribution: a lemma checked once for all programs of a
  module and kept while the program changes; obligations run on other
  machines. Each sea-vc run today proves every lemma again.

The answer to both is to make each obligation a job of its own and to
leave running the jobs to a driver. That is sound only if the split is
**exact** (section 3) and every assumption a part's answer rests on is
named, so that the driver can see which part discharges it. The project's
rule of conditional soundness (CLAUDE.md) asks exactly this: `main`'s
answer rests on `lemma-obligations`, and the lemma parts are the separate
checks that discharge it.

**Engine** here means the solver process that answers a part:
`--solver=z3|yices|bitwuzla` of sea-vc. An engine is "built" when the
sea-vc binary was configured with it (Yices and Bitwuzla are optional).

## 2. Decisions

Recommendations in bold. The options are the ones considered; the reason
column says why the others lost. Every recommendation is decided as
recommended; D2, D4, D10 and D11 were reviewed one by one. Also decided:
a part's bytes may change with source positions (section 9, first item):
a driver that caches by hash reruns such a part, and printing without
positions is not designed.

| # | Decision | Options | Decided | Reason |
| --- | --- | --- | --- | --- |
| D1 | Where a lemma's engine is named | (A) an attribute on `sea.lemma`; (B) a sea-vc option `--lemma-engine=<L>=<engine>`; (C) a side file | **A** | The lemma's author knows which prover its guides were written for, and the attribute travels with the lemma into every part. B can be added later as an override when a use appears; C is a format without a use |
| D2 | Engine parameters | (A) `engine` only; `z3_params` stays as it is and is valid only for z3; (B) `engine` plus one generic `params` list replacing `z3_params` (O19's sketch); (C) per-engine lists (`z3_params`, `yices_params`, `bitwuzla_params`) | **A** | sea-vc has no Bitwuzla parameter option, and no lemma needs Yices parameters: a generic list would be a mechanism without a use. A keeps every existing file and `utils/gen-straddle-lemmas.py` valid. B is a rename once another engine's parameters have a use; C makes a lemma carry settings for engines it does not use |
| D3 | A lemma without `engine` | (A) the run's solver, as today; (B) z3 | **A** | No change for existing lemmas or their verdicts |
| D4 | A run that is not split (one query) meets an obligation whose engine differs from `--solver` | (A) refuse, `lemma.engine-mismatch`, naming `--split-asserts` and `sea-split-lemmas`; (B) sea-vc runs that obligation as a separate process with its engine and the rest as one query; (C) ignore the engine with a warning | **A** | C is the fallback O19 excludes: the lemma would be proved by a solver its author did not choose, or not at all. B makes the shape of a run (one query or several processes) depend on the file's content, and it is a second job runner next to `--split-asserts`, which already runs each obligation assert as a process of its own. A is a refusal that a later B can replace without changing any answer |
| D5 | How the split is exposed | (A) a pass `sea-split-lemmas{which=list\|main\|lemma.<L>}`, one part per sea-opt run, `which=list` writing a JSON manifest; (B) one sea-opt run writing every part and the manifest into a directory; (C) a sea-vc job `--split-lemmas` that runs the parts, as `--check-inb` does | **A** | A part is the bytes sea-opt prints for one argv: a driver can hash it, store it and make it again. B saves parsing the module once per part; it is an addition to A when that cost shows (Limits). C puts running and tracking into sea-mlir, which is the driver's work; inside one sea-vc run `--split-asserts` already exists |
| D6 | The form of `main` | (A) the program branch of today's lowering: applications `assert R; assume E`, no obligation branch; (B) applications as `assume (R => E)` (the check jobs' form) | **A** | A is the program branch exactly, so the split is exact (section 3). B drops the requires checks, which are part of the program's property |
| D7 | What a lemma part holds | (A) L's obligation branch alone, its applications of other lemmas lowered as applications; (B) L's obligation and the obligations of every lemma it uses | **A** | A is one branch of today's query; the lemmas L uses are parts of their own, named in L's `rests_on`. B proves shared lemmas many times, the cost the split exists to avoid |
| D8 | Which lemmas a part names (`sea.lemmas`, `rests_on`) | (A) the lemmas it applies directly; (B) the transitive closure; (C) every lemma of the module (today's conservative count) | **A** | Exact and small. The closure is a walk over the `rests_on` graph, which the driver has. C would make `main` rest on lemmas it never applies |
| D9 | Lemma parts per program or per module | (A) one part per lemma for the module; (B) one per (program, lemma) | **A** | An obligation reads no program state (Lemmas.md, "No circularity"): it is the same for every program, so it is checked once |
| D10 | A lemma's `z3_params` in the run of its own part, without `--split-asserts` | (A) applied when every obligation assert of the query belongs to one lemma; (B) the manifest lists them and the driver passes them as `--z3-param`, sea-vc warns `lemma.z3-params-unused`; (C) applied only under `--split-asserts`, as today | **A** | A lemma part then runs with the settings its author wrote, whatever the driver passes, and no warning fires on a correct run. B duplicates the lemma's data in the driver and warns on every run. C is today's rule and stays where several lemmas share a query |
| D11 | The list's format | (A) a JSON manifest, `manifest=<file>`, as `sea-summarize-loops{manifest=}`; (B) text lines `split-lemmas.child: role=... rests_on=...` on stderr | **A** | One format with the other pass manifests: versioned, fields only added, keys in alphabetical order. Parameters such as `z3_params` entries do not fit a `key=value` line without quoting |
| D12 | A module without lemmas | (A) one part, `main`, the module unchanged; (B) refuse | **A** | Uniform for a driver; the split is trivially exact |

Deviation from FloatingPoint.md O19: O19 sketched engine parameters "in
place of `z3_params`"; D2 keeps `z3_params` and adds no parameters for the
other engines until a use asks for them.

## 3. Soundness of the split

Let M be a module, P one of its programs, and P' the program
`sea-lower-lemmas` makes of P: a new entry block that chooses, by i1
nondets `lemma.<L_1>`, ..., `lemma.<L_n>`, one of the branches B_{L_1},
..., B_{L_n} (the obligations) or B_P (the program, its applications
lowered to `assert R; assume E`). Each branch ends in `sea.halt` and no
branch jumps into another.

The parts are:

- `main`: for each program P, the program B_P (the branch as a program,
  entered at its first block);
- `lemma.<L>`: the program B_L (the same ops, its nondet sites numbered
  from 0).

**Exactness.** Every execution of P' is the selector choices followed by
an execution of exactly one branch, and every execution of a branch,
prefixed by the choices that select it, is an execution of P'. A
selector is a nondet with no other use, so every branch is selectable.
So P' fails an assert iff `main`'s program P fails one or some `lemma.<L>`
fails one, with the same assert (same name and attributes) and the same
values of the branch's nondets. In words: `sea-vc --lower` on M (program
P) is sat iff some part is sat, and unsat iff every part is unsat. This
needs no assumption about the lemmas: it is a fact about the branches.
A counterexample of a part is a counterexample of M (choose the
selectors) and replays on the part.

One exception, axioms (UninterpretedFunctions.md, 9.2): an instance is a
global conjunct of the query, not guarded by its branch, so the
instances P's branch makes also constrain the obligation branches of P'.
When the instances hold for some function (every axiom true of the real
one, or at least consistent with each other and with P's facts) they
cut no execution of a branch and the split is exact. When they leave no
execution, P' is unsat whatever its asserts: the module run reports it
(`uf.axioms-consistency: vacuous-with-axioms`, warning
`uf.axioms-vacuous`; the unsat stands, as Lemmas.md decides, and says
nothing of the property), while a lemma part, which has no instance, may
be sat. Such a sat is a real counterexample to the lemma (a theorem
cannot mention an uninterpreted function, `lemma.uf`): the split is the
more precise side. `main` keeps the instances and is vacuous like the
module. The oracle reports this case as VACUOUS-AXIOMS (section 7).

**Meaning of the answers.** The split changes how the answer is computed,
not what it means; what it means is Lemmas.md's:

- A sat of `main` is an execution of P with its applications in which
  every assumed ensures held: a real failure of a program assert or of a
  requires at an application, whatever the lemmas. It rests on nothing.
- An unsat of `main` rests on the obligations of the lemmas P applies
  (`assume.lemma-obligations`, below). A sat of `lemma.<L>` is a
  counterexample to L (requires holds, a guide or the ensures fails), or a
  failed requires of a lemma L applies.
- An unsat of `lemma.<L>` rests on the obligations of the lemmas L
  applies, and on nothing else (an obligation has no memory, pointer or
  promise: Lemmas.md, "No circularity").

**Closure.** If every part is unsat, every obligation holds by induction
over the apply graph, and `main`'s unsat is the program's answer. The
graph is acyclic (`lemma.cycle`), so the `rests_on` edges of the parts
form a DAG, and the induction is the one of Lemmas.md. The order in which
the parts run does not matter for soundness: every part must be closed.
The order matters only for when a driver can first report something (a
false lemma's sat, or `main`'s answer once its lemmas are closed).

Two questions with two answers:

- **The module's answer** (what `sea-vc --lower` on M says, and what
  Lemmas.md calls the verdict): `main` and every `lemma.<L>`, applied or
  not ("Unused lemmas are checked too").
- **The program's property** (P fails no assert and no requires): `main`
  and the lemmas reachable from `main` over `rests_on`. An unused false
  lemma does not change it. A driver may report this one; it is a weaker
  question, and the driver names which it answers.

**Lemmas used by lemmas.** In `lemma.<L>`, an application of K in L's
body is lowered as in `main`: `assert R_K` (named
`lemma.L.apply.K.<j>.requires`, an assert of L's obligation, carrying
`sea.lemma = "L"`) and `assume E_K`. So L's part checks that L establishes
K's requires; K's own part proves K. L's part names K in its `sea.lemmas`
and its `rests_on`.

**The ledger.** Both parts reuse the existing rule for lowered programs
(Lemmas.md, "sea-vc": a program attribute `sea.lemmas`, and sea-vc prints
`assume.lemma-obligations: lemmas=<n>`, n the named lemmas that have no
assert of their obligation left; until the split, n counted every named
lemma once one was missing; the line is printed on the same inputs as
before, and n differs only where some but not all obligations have
asserts left (e.g. a `sea-split-asserts` part of a lowered program)):

- `main`: `sea.lemmas` on each program = the lemmas it applies (D8). It
  has no obligation assert, so its run prints
  `assume.lemma-obligations: lemmas=<n>` with n the lemmas it applies. A
  program that applies none gets no attribute and no line.
- `lemma.<L>`: `sea.lemmas` = L, then the lemmas L applies (module
  order). L's asserts are there, so only the applied ones are counted; a
  lemma that applies none prints no line.

With `--split-asserts` on a part, the existing rule lists
`lemma-obligations` in `split-asserts.under`.

**What the split does not change.** The jobs that drop the program's
asserts (`--check-inb`, `--check-align`, `--check-ptr-index`) and the
paranoid jobs (`--range-fold=check`, `--ptr-companion=check`) run on the
module, not on a part: they lower the lemmas themselves (Lemmas.md, "Jobs
that drop the program's asserts"). The check jobs refuse a lowered
program (`lemma.job`), a program of `main` that applies a lemma included;
one that applies none has no `sea.lemmas` and no lemma to rest on. Their
answers rest on `lemma-obligations`, which the lemma parts discharge as
they do for `main`. `--reach` runs on `main` like on any lowered program,
and so do the paranoid jobs, which keep the program's asserts.

## 4. The pass `sea-split-lemmas`

A module pass in `lib/Transforms/LowerLemmas.cpp`, next to the lowering
whose pieces it reuses (the application lowering and the obligation
branch builder of `sea-lower-lemmas`, called as they are). Standalone in
sea-opt; sea-vc does not run it.

Options:

- `which=list|main|lemma.<L>` (required):
  - `list`: write the manifest (`manifest=` is then required), leave the
    module unchanged.
  - `main`: every program lowered as B_P (D6), each with `sea.lemmas` as
    in section 3; every theorem erased; the rest of the module (macros,
    module attributes) unchanged. The axioms (`sea.lemma @A axiom`,
    UninterpretedFunctions.md, section 9) stay, and so do the programs'
    applications of them: the run of `main` instantiates the triggers
    (`--uf-instantiate`) and lowers each application to the assert of its
    requires (`apply.A.k.requires`, an assert of the program, none when
    the requires is the constant true) and its instance as the module's
    run does, so the asserts, the instances, their names
    (`apply.A.k.implication`: k counts A's applications only), the program
    attribute `sea.axioms` and the ledger (`uf.instances:`, `uf.axiom:`,
    `assume.uf-axiom:`) are the module run's. A part without them would
    answer another question: an unsat that rests on a trigger instance
    turns sat. Rejected: instantiating before the cut. It would inline the
    macros of `main` (the pass refuses a call that reaches a trigger
    function, `uf-instantiate.call`), fix `--uf-instantiate` at split
    time, and leave the part's run without the module's `uf.instances:`
    lines. The run of `main` needs `--lower` when an axiom is left
    (`lemma.lower`), as the module's does.
  - `lemma.<L>`: a module with the module attributes of the input
    (`sea.fp_env` among them), the `sea.func` ops reachable from L's
    regions and from the requires and ensures of the lemmas L applies
    (through every symbol reference to a `sea.func`, transitively;
    declarations too), in module order, and one program `@lemma.<L>`, B_L as
    `sea-lower-lemmas` builds the branch: nondets `lemma.L.arg<i>` (sites
    from 0), `assume R` (`lemma.L.requires`), the body with its guides
    named `lemma.L.<label>`, its applications lowered, `assert E`
    (`lemma.L.ensures`) and `sea.halt` at each end. Every assert carries
    `sea.lemma`, and `sea.lemma_engine` / `sea.lemma_z3_params` when L has
    them (section 5). The program carries `sea.lemmas` (section 3) and
    no other attribute. No axiom is kept: no obligation has an instance of
    its own (an axiom is applied in a program only,
    `lemma.axiom-apply-place`; the triggers walk the programs before the
    lowering builds the branches; the module's instances reach an
    obligation only as global conjuncts, section 3, "Exactness"), and a
    theorem that mentions an uninterpreted function is refused
    (`lemma.uf`, under Refusals).
- `manifest=<file>`: with `which=list` only; `-` is stdout (give sea-opt
  `-o`). A file that cannot be written is `split-lemmas.manifest-out`.

Each part is what sea-opt prints. Assert names are locations, so a part
printed as text must carry them: `--mlir-print-debuginfo`, or bytecode
(`--emit-bytecode`). `which=main|lemma.<L>` with text output and no debug
info is refused, `split-lemmas.no-debuginfo`, read through the printing
flags query `sea-summarize-loops` uses (`setBytecodeOutputQuery`,
`include/sea/Transforms/SummarizeLoops.h`).

A program's macro calls stay calls, and its declarations stay
declarations: a side file linked to the module (`sea-vc --link`) is
linked to each part the same way.

Typical use:

```bash
sea-opt --sea-split-lemmas='which=list manifest=m.json' in.mlir -o /dev/null
sea-opt --mlir-print-debuginfo --sea-split-lemmas=which=main in.mlir -o main.mlir
sea-opt --mlir-print-debuginfo --sea-split-lemmas=which=lemma.fma_mono in.mlir -o lemma.fma_mono.mlir
sea-vc --lower main.mlir                                    # assume.lemma-obligations: lemmas=1
sea-vc --lower --solver=bitwuzla --split-asserts lemma.fma_mono.mlir
```

### The manifest

JSON, one object, keys in alphabetical order (readers must not depend on
the order), format `sea-split-lemmas`, version 1; fields are only ever
added, and a reader ignores fields it does not know.

```json
{
  "format": "sea-split-lemmas",
  "lemmas": 2,
  "parts": [
    {"programs": [{"name": "main", "rests_on": ["lemma.straddle"]}],
     "rests_on": ["lemma.straddle"], "role": "main"},
    {"engine": "bitwuzla", "lemma": "fma_mono", "program": "lemma.fma_mono",
     "rests_on": [], "role": "lemma.fma_mono"},
    {"lemma": "straddle", "program": "lemma.straddle",
     "rests_on": ["lemma.fma_mono"], "role": "lemma.straddle",
     "z3_params": ["sat.smt=true"]}
  ],
  "version": 1
}
```

- `parts`: `main` first, then one entry per lemma in module order. `role`
  is the value of `which=` that makes the part.
- `rests_on`: the roles of the lemma parts whose obligations the part's
  unsat rests on, the lemmas it applies directly (D8), in module order.
  For `main`, the union over its programs; `programs` gives each
  program's own list, every program in module order, `[]` for one that
  applies none (a sea-vc run checks one program).
- `lemma`, `program`: the lemma and the part's program name.
- `engine`: the lemma's engine, the string attribute `engine` of the
  `sea.lemma`; absent when the lemma has none, and the part then runs
  under the driver's solver (D3). `z3_params`: the
  lemma's, when it has them.
- `lemmas`: the number of lemmas of the module, axioms not counted.
- `axioms` (only for a module with axioms; UninterpretedFunctions.md,
  9.6): an axiom has no obligation and so no part; the top-level list has
  one entry per axiom, `{"check": "none", "lemma": <A>, "role": "axiom"}`
  (`check`: no check over the real function discharges it yet), and
  `main` and each of its `programs` get `axioms`, the axioms they apply.
  `which=lemma.<A>` of an axiom is refused, `split-lemmas.axiom`. The
  parts' rule for axioms is in section 4 (`main` keeps them).

The manifest has no hashes, paths or command lines: the driver has the
input and builds the argv from `role`.

### Refusals

Errors, before any output:

- `split-lemmas.option`: `which` missing or not one of the three forms;
  `manifest` without `which=list`, or `which=list` without `manifest`.
- `split-lemmas.unknown-lemma`: `which=lemma.<L>` with no lemma L.
- `split-lemmas.lowered`: a program with `sea.lemmas` (lowered before:
  its obligations are gone or are branches already).
- `split-lemmas.no-debuginfo`, `split-lemmas.manifest-out`: above.
- `split-lemmas.top-level-op`: a top-level op other than `sea.program`,
  `sea.func` and `sea.lemma` (sea-vc's `input.top-level-op`): a lemma
  part could not say whether it needs it.
- `split-lemmas.name-clash`: `which=lemma.<L>` when a macro the part
  keeps is named `lemma.<L>`, the part's program.
- The verifier's `lemma.*` refusals (Lemmas.md, "Refusals") hold before
  the pass runs; `lemma.cycle` is what makes `rests_on` acyclic.
- `lemma.uf`: a theorem whose regions (or the macros they call) mention
  an uninterpreted function, sea-vc's check (`sea::firstUfApplication`):
  a `sea.call` of a `sea.uf` declaration, or a math op without an exact
  encoding (`sea::isFpMathUf`: exp, log, rsqrt, sqrt / reciprocal with a
  bound). The pass does not know the run's `--fp-math`; it refuses the
  math op under either, as sea-vc does: `lemma.uf` under `--fp-math=uf`,
  `vc.fp-op-unsupported` otherwise (the obligation is in the query). The
  kind differs from sea-vc's only in the second case.
- `lemma.axiom-no-uf`, `link.uf-axiom-overridden`: as in sea-lower-lemmas
  (Lemmas.md, "Axioms").

And one change in `sea-split-asserts`, which a driver composes with this
split: it refuses a module with `sea.lemma` or `sea.apply`,
`split-asserts.lemma` ("split by lemma first"). Before, it accepted one and
left the applications as they were: an application after the last
assert of a program is cut from every part, so its requires is checked
by none (seen on a two-line program with `sea-opt --sea-split-asserts`:
the one part ends at the assert and the `sea.apply` after it is gone).
sea-vc's own `--split-asserts` is not affected: it lowers the lemmas
before it splits.

### Composition with `--split-asserts`

The splits compose and both are exact, so the composition is exact:

- `sea-vc --lower --split-asserts main.mlir`: one part per program assert
  and per `apply.L.k.requires`; `split-asserts.under` lists
  `lemma-obligations` when the program applies a lemma.
- `sea-vc --lower --split-asserts lemma.L.mlir`: one part per guide, per
  `lemma.L.apply.K.j.requires` and per `lemma.L.ensures`, the guides
  before each assumed, as in today's job (what makes a guided proof
  fast); every part runs under L's engine (section 5).
- `--split-asserts-only` selects one of them as today; `split-asserts.under`
  lists `earlier-asserts` when the part assumes any.
- `sea-opt --sea-split-asserts` on a part (once it takes `part=` and
  `count=`, the driver's other split) is exact for the same reason.

## 5. An engine per lemma

### Syntax and lowering

```mlir
sea.lemma @fma_mono engine "bitwuzla" requires { ... } body { ... } ensures { ... }
sea.lemma @straddle z3_params ["sat.smt=true"] requires { ... } ...
sea.lemma @shift3 engine "z3" z3_params ["smt.bv.solver=2"] requires { ... } ...
```

- `engine` (optional): `z3`, `yices` or `bitwuzla`. Another name is
  `lemma.engine` (the verifier's closed list; `lean` joins it with O20).
- `z3_params` (unchanged): valid with no engine or with `engine "z3"`;
  with another engine it is `lemma.engine-params`.
- `sea-lower-lemmas` copies the engine onto every assert of L's
  obligation branch as `sea.lemma_engine`, next to `sea.lemma` and
  `sea.lemma_z3_params`. The decisions below read the assert attributes,
  so they hold the same for a module, a file lowered by `sea-lower-lemmas`
  (sea-opt) and a part of `sea-split-lemmas`; a fully lowered file
  (`--print-lowered`) merges the asserts, keeps no engine, and its answer
  rests on the obligations (`assume.lemma-obligations`).

### sea-vc

An **obligation assert** is an assert with `sea.lemma`. Its engine is its
`sea.lemma_engine`, else the run's solver.

- One query (no `--split-asserts`): every obligation assert in the query
  must have the run's solver as its engine; otherwise error
  `lemma.engine-mismatch`, naming the lemma, its engine and the run's
  solver, and pointing to `--split-asserts` and `sea-split-lemmas` (D4).
  The jobs that check no obligation (`--check-inb`, `--check-align`,
  `--check-ptr-index`: no obligation branch; `--reach`: no assert is
  checked) do not use the engine and do not refuse.
- `--smt2` and `--vcgen-only` also refuse a mismatch (conservative: they
  write the query that one query would run, and no part of it runs the
  engine).
- `--split-asserts`: a part whose assert is an obligation assert with an
  engine runs with `--solver=<engine>` on its command line (the manifest's
  `argv`), as `--check-inb` gives a z3 solver to its FP parts. Its
  `split-asserts.part:` line ends with ` solver=<engine>` when that
  differs from the job's solver. Command-line options of another solver
  (`--z3-*` for a Bitwuzla or Yices part, `--yices-*` for a z3 or
  Bitwuzla part) do not reach the part: warning once,
  `lemma.engine-option-ignored`, as `check-inb.yices-option-ignored` does.
  The lemma's `z3_params` go on a z3 part as today.
- An engine that this sea-vc was built without: error
  `lemma.engine-unavailable` before any query or part runs, naming the
  lemma and the CMake option. Never a fallback to another solver.
- An engine that refuses the lemma's content (bf16 FP terms under
  Bitwuzla, `vc.fp-solver`; FP terms under Yices) refuses in the part's
  own run: the part's `result=error`, so the job and the module get no
  unsat. That is the refusal of the lemma; nothing retries the part with
  another solver.
- A lemma part's own run (D10): when every obligation assert of the query
  belongs to one lemma L and the query has no other assert (the program
  of a `lemma.<L>` part), L's `z3_params` apply to the query, merged with
  the command line's as `--split-asserts` merges them (the lemma's keys
  win), and `lemma.z3-params-unused` does not fire. Elsewhere the rule of
  today stands.

The solver-dependent choice of the lowering (mul overflow expanded for
Yices, kept for z3 and Bitwuzla, CheckInb.md "The parts' solver")
follows each part's solver. This was a hypothesis, and it did not hold
as stated: a part does not run its own lowering (it is lowered by the
job, with the job's solver), so a Yices lemma part in a z3 job kept
`sea.umulo` and failed, `vc.intrinsic`. As implemented: the job's
lowering keeps mul overflow when the job's solver or some lemma engine
has the predicate, and each part's lowering tail (the job's per-part
optimize) expands it for a part whose solver is Yices (or the arena).
test/VC/lemma-engine.test checks both directions (a Yices lemma part in
a z3 job, a z3 or Bitwuzla lemma part in a Yices job).

As implemented, beyond the rules above:

- `lemma.engine-mismatch` names `--split-asserts`, `sea-split-lemmas` and
  `--solver=<engine>`.
- The solver options that do not reach a part: `--z3-*` and
  `--seam-check-rlimit` (z3, also taken by an arena part), `--yices-*`,
  `--arena-*`. With an engine part in the job, all of them go on each
  part's `argv` (those its solver takes), none in `parts.cfg`; without
  one, `parts.cfg` is as before.
- D10 reads the program's asserts before any pass: every assert carries
  `sea.lemma` of one lemma. An application's `apply.<L>.<k>.requires` in
  the program's own code is a program assert, so a program that applies a
  lemma does not qualify. The merged parameters replace `--z3-param` for
  the run, so the `solver.z3-param` lines show what z3 got. Not under
  `--reach` (warning `lemma.z3-params-unused`, as before).
- `lemma.engine-unavailable` has a test-only option,
  `--x-solver-unbuilt=<solver>`, so that a build with every solver tests
  it.

## 6. What the driver does, and what sea-mlir does not

sea-mlir provides, and keeps to:

- the split (`sea-split-lemmas`), exact, with the manifest's per-part
  facts: role, lemma, engine, `z3_params`, `rests_on`;
- per-run facts in sea-vc's output: the verdict, the exit status, the
  `assume.*` ledger lines (`assume.lemma-obligations` among them), the
  `split-asserts.under` list;
- refusals with kinds for every input it does not take.

The driver does, and sea-mlir does not:

- run the parts, where and when, with which options and limits;
- keep each part's bytes and results, skip a part whose bytes and tool
  are unchanged, rerun on request;
- close `lemma-obligations` in a part's answer by the `rests_on` graph
  (every lemma part reachable from it unsat), and report which question
  it answers (the module's, or the program's property);
- combine the answers: unsat iff every part needed is unsat; a sat part
  refutes;
- compose the split with others (`sea-split-asserts` on a part, case
  splits) and keep track of what is in flight.

sea-mlir keeps no record of which parts ran, holds no store, and has no
command that checks that a set of parts is closed. A sea-vc job that runs
the lemma parts with their engines (D4 B) is not built until a use needs
it outside a driver.

## 7. Tests and the oracle

- Verifier: `engine` accepted with each name, `lemma.engine`,
  `lemma.engine-params`; round trip.
- Lowering: `sea.lemma_engine` on every assert of the branch, none on the
  program's asserts.
- sea-vc: `lemma.engine-mismatch` on one query; `--split-asserts` with a
  Bitwuzla lemma (`REQUIRES: bitwuzla`) in a z3 job (the part's argv has
  `--solver=bitwuzla`, the part line `solver=bitwuzla`); a bf16 lemma with
  engine Bitwuzla, `result=error` and no unsat;
  `lemma.engine-option-ignored`; `lemma.engine-unavailable` (a lit feature
  for a build without Yices or Bitwuzla, else a unit test of the check);
  D10 on a lemma part.
- `sea-split-lemmas`: each refusal; `which=list` manifest fields;
  `which=main` has no obligation branch and the right `sea.lemmas`; a
  lemma part has only its macros and the module attributes; a lemma part
  is the same bytes when only the program changes below the lemma's text.
- `sea-split-asserts`: `split-asserts.lemma`.
- The oracle (ORACLE in test/README.md), a script over a corpus: for each
  module and each program, the verdict of `sea-vc --lower` on the module
  equals the verdict combined from the parts (every part unsat: unsat;
  some part sat: sat), and a sat part's model replays on the part. Corpus:
  the `test/VC/lemma-*.mlir` inputs, a valid lemma whose requires fails at
  an application, a false lemma that no program applies, a lemma that
  applies another, a module with two programs, an FP lemma under z3. The
  oracle is the exactness claim of section 3.

  As implemented: `utils/check-lemma-split.py`, tests
  `test/VC/lemma-split-oracle.test` (z3) and
  `lemma-split-oracle-engines.test` (Yices and Bitwuzla engines), a few
  seconds together. Per (module, program P) it runs the module twice,
  `sea-vc --lower --program=P` (one query) and the same with
  `--split-asserts`, and the parts of `sea-split-lemmas`, each lemma part
  as `--program=lemma.<L>` under the lemma's engine. Every run is a
  process group of its own; a timeout kills the group. Checks:

  - Per part. Each part's verdict equals the disjunction of the verdicts
    of its asserts in the module's `--split-asserts` run. A part of that
    run checks one assert, the asserts before it on a path assumed; an
    obligation branch is a separate execution, so a failing execution of
    a branch fails a first assert of the branch, whose part is sat, and
    the disjunction over the branch's asserts is the branch's verdict.
    The mapping: the part file of each assert (`--split-asserts-dir`)
    holds that one `sea.assert`, with `sea.lemma = "L"` when it is an
    assert of L's branch (sea-lower-lemmas tags every one, guides and
    the requires of applications in L's body too): part `lemma.L`; else
    `main`. An assert the lowering removed before that split
    (`folded=split`) has no file; it holds and changes no disjunction. A
    module assert whose lemma has no part is a disagreement. Checking
    only the disjunction of all parts (the module's verdict) misses a
    wrong part whenever another part is sat.
  - The module. The one-query verdict and the `--split-asserts` verdict
    each equal the parts' combined verdict (sat iff main(P) or some lemma
    part is sat).
  - The manifest and the parts' names, before any solver run, against
    an independent source: the module as `sea-opt` prints it, without
    the split pass (its top-level ops at a fixed indentation; a
    `sea.apply` sits only in a program or a lemma body, the verifier's
    `lemma.apply-place`, so each belongs to the top-level op above it).
    From it: the programs, the lemmas with their `engine` (absent: the
    run's solver; whether a module mixes engines is decided here, not by
    the manifest), and the lemmas each program and lemma applies
    directly (D8). The manifest must have a part per lemma, `lemma` and
    `program` matching its role, every program in `main`, each
    `rests_on` the set its program or lemma applies (main's: their
    union), each `engine` the lemma's (absent for absent). Each part's
    `sea.lemmas`: on each program of `main` the lemmas it applies
    (absent for none); on the one program `lemma.<L>` of L's part, L and
    the lemmas L applies. Else BAD, as a manifest that does not parse.
  - On every part: a sat answer replays (`replay: assert-failed` and a
    `validate:` line with no mismatch); the `assume.lemma-obligations`
    count equals the size of its `rests_on`. The program's property
    (main and the lemma parts reachable over `rests_on`) is reported per
    program and must imply the one-query verdict.

  A verdict counts only with exit status 0. Any run without one (an
  unknown, a timeout, an error, a crash, a sat whose status is not 0, an
  assert of the `--split-asserts` run without one) makes the program
  OPEN, even when another part is sat: never agreement. BAD: a failed
  part or manifest check (with axioms also main's axiom ledger,
  `assume.uf-axiom:` / `uf.instances:` / `uf.axiom:`, against the one
  query's for the same program). VACUOUS-AXIOMS: every run answers and
  the only mismatches are module runs that are unsat with
  `uf.axioms-consistency: vacuous-with-axioms` against sat parts (section
  3, "Exactness"); any other mismatch is DISAGREE. It is neither
  agreement nor an error of the split, and fails the gate unless listed.
  REFUSED: every
  module run exits 1 before any `result:` line and with no bug kind
  (`*.postcondition`, `smt.z3-internal`; docs/agents/sea-vc/status.md,
  "Which are bugs"), and every part answers or is refused alike (a run
  that printed a result, then failed, is OPEN); a
  split that fails is OPEN unless it exits 1 and `--program=P` on the
  module is refused alike for every program of the text (REFUSED); a
  split status other than 0 and 1 is OPEN.

  Mixed engines (B2): on a module where some lemma's engine is not the
  run's solver, one query refuses (`lemma.engine-mismatch`), so the
  module side is the `--split-asserts` run only. There is no one-query
  reference there: the check is a cross-check of two split mechanisms,
  sea-vc's split by assert against sea-split-lemmas, which agree only if
  both group the asserts as section 3 says.

  The lit test runs the oracle on wrong splits
  (`test/VC/Inputs/lemma-split-mutant.py`): the requires asserts of the
  applications dropped in main and in a lemma part, the ensures assumes
  dropped in main and in a lemma part (each on a module whose verdict
  is sat with and without the mutation, so only the per-part check sees
  it), the manifest's last part dropped (BAD, the manifest check), and
  `which=list` crashing (OPEN); and wrong names, each BAD before any
  solver run: main's `rests_on` naming a valid lemma for the false one
  the program applies (the ledger counts still match), an engine set on
  a lemma without one, a lemma part's program renamed, the parts of two
  valid lemmas swapped (both unsat: no verdict differs), and main's
  `sea.lemmas` naming another lemma; for axioms, the manifest without
  its axioms and with a part for one (BAD manifest), and main with its
  axioms lowered by `sea-lower-lemmas` (instances made, the axioms and
  so their triggers gone: BAD part) and main with one of two
  applications of an axiom dropped (BAD: the axiom ledger). A probe
  module, a false axiom next to a false theorem
  (`test/VC/Inputs/lemma-split-vacuous.mlir`), is VACUOUS-AXIOMS, and
  DISAGREE when the module run's vacuity line is removed
  (lemma-split-expect.test). Limits, what the oracle cannot see
  in principle:

  - Dropping the assume of the ensures of a valid lemma (or the assert of
    a requires that holds at the application) leaves every part's
    verdict as it was: the dropped assume is implied there. The oracle
    compares verdicts; a part that lost such an assume is equisatisfiable
    and may only be slower. The ensures of a false lemma are seen (a
    corpus module per side).
  - Unsat parts are compared by verdict only. A part made vacuous (an
    `assume false` added, a path cut) is unsat like a valid lemma's
    part, so a vacuous part of a valid lemma, or of main when the
    program is safe, is not seen; a false lemma's vacuous part is (its
    asserts are sat in the module). A vacuity check per part (`--reach`
    of each assert, or of the part's halt) would see it; not added:
    another solver run per part and per assert.
  - A part whose lemma's asserts all fold away in the module's lowering
    (`folded=split`) is compared against unsat, the verdict of an
    obligation that holds by folding.
  - Verdicts only: two parts with the same verdict and different
    counterexamples agree. A sat part's replay is checked, not that it
    is a run of the module.

  New corpus modules (test/VC/Inputs): engines mixed along a chain (Yices
  under Bitwuzla under the run's z3), float lemmas under Bitwuzla and z3,
  a false lemma under Yices that the program applies (main unsat, module
  sat), a lemma failing the requires of the lemma it applies, a failing
  guide, a program failing a requires, an unused false lemma, a lemma
  resting on a false lemma it applies; also the existing lemma tests of
  test/VC, Interp, Transforms (float/func-lemma.mlir's split-file
  members) and Docs, and a loop program under `--unroll=3`.

  What it finds on every lemma module of the tests (the gate `just
  lemma-split-gate`, docs/agents/gates.md, "Lemma split oracle"; about 2
  minutes at `-j 4`: 108 modules, 115 programs, 147 parts; 90 agree, no
  disagreement, no BAD): ten OPEN, one VACUOUS-AXIOMS (the probe
  `test/VC/Inputs/lemma-split-vacuous.mlir`) and 47 REFUSED (45 modules),
  all
  expected and listed in `test/VC/lemma-split-gate.expected` (`--expect`):
  an OPEN per program with the runs that have no answer and their exact
  verdicts (`asserts.<role>`: one per unanswered assert), a REFUSED per
  module with its refused programs and their refusal kinds (the `[kind]`
  of sea-vc's error, else the `(kind)` of a sea verifier message, else
  `no-kind`: an exit-1 refusal naming none, such as an MLIR verifier or
  parse error or the lowering's BMC-form error). An entry whose outcome differs in any way, or that the
  corpus no longer has, fails the gate as STALE, and a REFUSED module
  without an entry as UNLISTED; DISAGREE and BAD cannot be listed, and
  entries hold no patterns. The 64-bit straddle module
  (`test/VC/Inputs/lemma-straddle-64.mlir`) has no one-query answer
  within 60 s while main and its three lemma parts are each unsat, as are
  its asserts under `--split-asserts`: the case the split is for.
  `lemma-engine.test`'s bf16 module: its engine refuses its lemma
  (`vc.fp-solver`), the `--split-asserts` run prints `result: unknown`
  and exits 1, so no side has an answer. `lemma-split-order.mlir`'s
  program `hard`: one query and main are sat (the easy assert `after`),
  but the factoring assert's part under `--split-asserts` has no answer
  within 60 s, so main's disjunction is open. Seven axiom modules have the
  same non-answer in every run, the module's and main's (main keeps the
  axioms and instantiates them as the module's run does, section 4): a
  sat that rests on the model's exp and that run B does not confirm
  (status 10, three), a false axiom whose instance run B finds violated
  (status 4, two), and a loop without `--unroll` (two). REFUSED (47
  outcomes of 45 modules), besides the axiom and UF refusals of the
  verifier, `lemma.uf`, `lemma.axiom-no-uf`, `lemma.trigger-requires`,
  `lemma.when-theorem` and `uf-instantiate.region`:
  the modules of `test/Dialect/Sea/lemma-invalid.mlir` and
  `lemma-engine-invalid.mlir` that the verifier rejects (the split and
  sea-vc both exit 1), `split-asserts-unroll-ctx.mlir` without
  `--unroll` (the lit test runs it with `--unroll=3`), and
  `test/Transforms/split-lemmas.mlir`, whose lemma `g` calls a
  declaration with no definition (`call.undefined`): sea-vc refuses the
  module, while the split confines the refusal to `lemma.g`'s part and
  `main` answers. Skipped (5): members without a lemma or a program, and
  `test/Tools/install-scripts.test`, a test that prints a lemma but holds
  no `sea.lemma` op (it was REFUSED before the skip rule looked for the
  op).

## 8. Staging

| stage | content | days |
| --- | --- | --- |
| S1 (done) | `engine` on `sea.lemma` (ODS, verifier, round trip), `sea.lemma_engine` in the lowering, sea-vc: `lemma.engine-mismatch`, `lemma.engine-unavailable`, per-part solver under `--split-asserts`, `lemma.engine-option-ignored`, the mul-overflow rule of section 5, D10; tests; Lemmas.md, `docs/agents/sea-vc/` (output and `--agent`) | 2 |
| S2 (done) | `sea-split-lemmas` (refactor of the branch builder, `which`, `manifest`, macros and module attributes of a lemma part, `sea.lemmas`, refusals, `no-debuginfo`); `split-asserts.lemma` in `sea-split-asserts`; tests | 2 |
| S3 (done) | the oracle and its corpus (section 7, "As implemented") | 1 |
| S4 (done) | user docs: docs/guide/lemmas.md (lemmas as separate jobs, an FP lemma under Bitwuzla), docs/reference, FloatingPoint.md O19 marked done | 0.5 |

About 5.5 days. S1 and S2 are independent (S2 copies the engine
attribute once S1 has it, a one-line merge); S3 needs both. Gates: lint
and lit per stage; `utils/output-diff.py` on S1 and S2 against the base
(nothing changes for a module whose lemmas have no engine); no benchmark
gate (no change to a query without lemmas).

Not staged (each waits for a use):

- D4 B: sea-vc runs an obligation with another engine as a separate
  process in a one-query run (about 1.5 days).
- `which=all dir=<d>`: every part and the manifest in one sea-opt run, if
  parsing the module once per part costs too much (about 0.5 day).
- Parameters for Bitwuzla or Yices lemmas: a `--bitwuzla-param` in sea-vc
  first, then D2 B (about 1 day).
- `lean` as an engine: O20, its own design; with this split, a
  `lemma.<L>` part with engine `lean` is what a Lean producer reads, and
  sea-vc refuses it (`lemma.engine-unavailable`).

## 9. Limits and open items

- A lemma part's bytes depend on L's text, the lemmas it applies, the
  macros it calls and the module attributes, not on the programs; but
  with debug info its locations carry line numbers, so a lemma moved in
  the file (a line added above it) gives new bytes. A driver that caches
  by hash then reruns the part. Printing names without file positions
  would remove that; not designed.
- Multi-program modules: `main` holds every program, and a sea-vc run
  checks one (`--program`). A driver runs `main` once per program it
  cares about.
- An application in a `sea.loop` body stays refused (Lemmas.md, Limits);
  `main` of a program with loops is unrolled by its own run as any
  program.
