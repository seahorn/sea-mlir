# Pure functions in sea (proposal)

Status: approach accepted with the recommendations of section 8 (D1-D10).
Stage 1 implemented: `sea.func`, `sea.call`, `sea.return` and their
verifier (`sea::macroBodyRefusal`, shared with the summary regions), the
refusal of `sea.func_addr` of a macro, and the top-level check of sea-run /
sea-vc inputs (`sea::checkTopLevelOps`: `sea.program` and `sea.func` only,
error `input.top-level-op` otherwise). Stage 2 implemented: the
interpreter runs `sea.call` directly (`execCall`), from program blocks,
box bodies and macros (`test/Interp/call.mlir`). Stage 3 implemented:
`sea-inline-calls` (`lib/Transforms/InlineCalls.cpp`, a module pass),
run by sea-vc right after parsing on every program; `lower.call-op` in
the VC lowering, `vc.call-uninlined` in VCGen; the differential oracle
`test/Transforms/inline-calls-random.test` (`unittests/InlineCalls`).
Stage 4 implemented: `sea::linkFile` / `linkFiles`
(`include/sea/Transforms/Link.h`), `--link=<file>` (repeatable) on sea-vc
and sea-run, applied right after parsing (sea-vc: before the inlining),
the `sea-link{files=...}` pass of sea-opt, the `link: files= funcs=` line
of sea-vc, errors `link.side-op`, `link.symbol-clash`,
`link.signature-mismatch`, `link.fp-env-mismatch` and
`link.module-attr-mismatch`
(`test/Tools/link.test`). Declarations (a body-less `sea.func`, resolved
by `--link`, `call.undefined` / `interp.call-undefined` when left
undefined): section 4, "Declarations".

This note proposes pure
functions in the sea dialect: definitions of values from values, written
as ordinary functions in a module, called from a program, from a
`sea.box.all` / `sea.box.set` body, from another function, and from the
`inv` / `post` regions of a `sea.loop`. The use that motivates them is
specifications kept outside the program: a side file of definitions,
linked into the module before the pipeline, with one definition shared by
many loops. How a side file names the loop an invariant belongs to, and
how `sea-summarize-loops` would take an invariant from it, is later work;
section 7 shows one sketch of the use.

The first version is a macro facility: a `sea.func` is a named
expression over integer or float arguments. Its body is one block of total
integer or float ops; `sea.select` is the only conditional; there is no control flow, no
loop and no recursion; every call is inlined before anything else sees it.
That covers the use at hand (shared invariants over integer state).
Iteration (sums, facts over a range) needs recursion and a different
treatment; section 9 says what it would take and why nothing here blocks
it. Macros may also stay a concept of their own next to later recursive
functions (section 9).

These are specification functions, not the program's C functions. The
SeaHorn exporter inlines C functions before export, and their boundary is
known only to it ([PureLoops.md](PureLoops.md), "The SeaHorn exporter").
Nothing here changes the exporter's output.

## 1. What exists

The state before stage 1 (public/main at the start of this work); the
file:line citations are of that tree. Stage 1 moved the body rule of the
summary regions into `sea::macroBodyRefusal`, which `summaryOpRefusal`
now calls after its yield check.

Functions and calls.

- There is no function op in sea or seaimp, and no call op. A module holds
  `sea.program` ops (`include/sea/Dialect/Sea/SeaOps.td:52`); the tools
  pick programs by `getOps<ProgramOp>()` and ignore other top-level ops
  (`tools/sea-run/sea-run.cpp:1540-1549`, `tools/sea-vc/sea-vc.cpp`, e.g.
  `:3223-3225`).
- The upstream `func` dialect is not registered. `sea-opt` registers sea
  and seaimp only (`tools/sea-opt/sea-opt.cpp:167`), sea-reduce the same
  (`tools/sea-reduce/sea-reduce.cpp:144`), sea-vc and sea-run load the two
  dialects (`sea-vc.cpp:3099-3100`, `sea-run.cpp:1520-1521`). Checked:
  `sea-opt` on a `func.func` fails with "Dialect `func' not found".
- There is no `sea-inline` pass. The only inlining pass is
  `sea-inline-loops` (`sea.loop` -> CFG loop,
  `lib/Transforms/InlineLoops.cpp`). C functions arrive inlined; their ops
  carry `callsite(<callee> at <caller>)` locations, and the reports follow
  them: `fileLocOf` / `positionsOf` (`include/sea/Interp/Interpreter.h:380-392`,
  `lib/Interp/Interpreter.cpp:308-330`) and sea-vc's location text
  (`tools/sea-vc/sea-vc.cpp:1739`) print the callee's position and then
  `inlined-at=` the call sites (`test/VC/inlined-locations.mlir`).
- `sea.func_addr @f` (`SeaOps.td:1150`) is the address of a C function, a
  size-0 object. Its symbol is not resolved against any op.

Purity today.

- `Pure` (no memory effects, speculatable) is on value ops, pointer ops,
  `sea.load` (`SeaOps.td:857`: memory is an SSA value, so a load has no
  effect) and the terminators. `sea.nondet`, `sea.assume`, `sea.assert`,
  prints and memory updates have effects.
- Two region bodies are restricted to pure ops by their verifiers:
  - `sea.box.all` (`SeaOps.td:1424`): pure sea ops (value, address,
    pointer, struct ops) and loads / `is_modified` of a memory defined
    outside; no effects, no memory results, no regions, no control flow, no
    op that names an object ([BoxAll.md](BoxAll.md), "The body"). The
    interpreter evaluates the body at every index (`execBoxAll`,
    `Interpreter.cpp:2425`) through `execBodyOp` (`:2378`), which handles
    loads (`execMem`) and the pure ops (`evalPureOp`). The VC needs it
    lowered (`vc.box-all-unlowered`, `lib/VC/VCGen.cpp:45-53`).
  - The `inv` / `post j` summary regions of `sea.loop`: one block ending in
    `sea.yield` of an i1, whose ops pass `summaryOpRefusal`
    (`lib/Dialect/Sea/SeaOps.cpp:2025-2043` then; the rule is
    `sea::macroBodyRefusal` since stage 1): a sea op, no region,
    successor or terminator, `isMemoryEffectFree`, every operand and result
    an integer, no `nsw` / `nuw`. So Inv and Post cannot fail. A load is
    refused by the integer-only rule (checked: a `sea.addr.from_int` in an
    `inv` is "not allowed in a sea.loop summary (inv): a non-integer, non-float operand
    or result ..."). A memory argument is allowed but unusable
    ([PureLoops.md](PureLoops.md), "Summaries: first slice").

How an `inv` is used.

- `sea-summarize-loops` clones the summary region's ops at each use
  (`apply`, `lib/Transforms/SummarizeLoops.cpp:204-212`): Inv three times
  (init, assume at the fresh state, step), Post_j twice. The obligation
  asserts carry NameLocs `sea.summary.init` / `.step` / `.exit` around the
  loop's or the terminator's location (`:272`).
- The interpreter and `sea-inline-loops` ignore summaries.
- Checked: when the ops of an `inv` carry a `callsite("side.mlir":3:9 at
  "main.mlir":15:5)` location (what an inlined call would give), a failing
  step obligation reports `replay: assert-at: side.mlir:3:9
  inlined-at=main.mlir:15:5` next to `replay: assert-op: <loop
  position> name=sea.summary.step` (`sea-vc --lower --summarize-loops
  --print-locs` on a copy of `@bad_step` of `test/VC/loop-summary.mlir`).
  The condition's position comes from the op that computes it, so a
  definition in a side file is named without new reporting code.

How consumers would see a call today.

- VCGen refuses region ops it has no encoding for by name
  (`VCGen.cpp:45-65`); OpSem refuses an unknown op (`vc.unsupported-op`,
  `lib/VC/OpSem.cpp:1151`). A call would need the same treatment or an
  encoding.
- The interpreter's `execBodyOp` reports "unsupported op" for an op it
  cannot evaluate (`Interpreter.cpp:2414`).
- Every pass of the VC lowering that changes types works on programs:
  placement (`!sea.ptr` -> `!sea.addr`), struct scalarization, fat
  pointers (companions), shadow keys, tracking, widening (memory types).
  A call that survives into the lowering would need each of them to
  rewrite function signatures and call sites as well.
- Memory roles (data / shadow) are computed per program by following
  updates, branches and `sea.loop` edges (`include/sea/Dialect/Sea/ShadowMemory.h`).
  A memory argument of a function is not linked to anything: it would be
  classified as data.

## 2. Representation

Options.

- (A) Upstream `func.func` with a `sea.pure` attribute, `func.call`,
  `func.return`. Gains: the upstream inliner, call graph and symbol DCE.
  Costs: registering `func` in every tool; `summaryOpRefusal` and the
  box bodies refuse ops of other dialects; purity would be checked by a
  dialect attribute verifier on someone else's op; `func.func` admits any
  dialect's ops and any CFG, so every consumer re-checks. The same argument
  rejected upstream ops for `sea.box.all` ([BoxAll.md](BoxAll.md), "Form
  chosen"): an upstream op's verifier cannot restrict its body to the ops
  the interpreter and the lowering handle.
- (B) New ops `sea.func` (IsolatedFromAbove, Symbol, FunctionOpInterface),
  `sea.call` (CallOpInterface, SymbolUserOpInterface), `sea.return`. Purity
  is the op's contract, checked by its verifier. This is the name
  [PureLoops.md](PureLoops.md) already uses.
- (C) A summary-only form (an `inv @f` symbol reference on `sea.loop`).
  Narrower: no calls from programs or box bodies. It can be sugar over (B)
  later.

Recommendation: (B).

```mlir
// side file: inv.mlir
sea.func @below(%i: i32, %n: i32) -> i1 {
  %ok = sea.icmp ule, %i, %n : i32
  sea.return %ok : i1
}

// program
sea.program @count {
  ...
  } inv {
  ^bb0(%i: i32, %n_: i32):
    %ok = sea.call @below(%i, %n_) : (i32, i32) -> i1
    sea.yield %ok
  }
  ...
}
```

The `sea.func` verifier, first version (the summary-region rule, widened
to results of any integer type and to calls):

- the body is one block ending in `sea.return` with the result types;
- every op is a sea op without regions, successors, effects or `nsw` /
  `nuw`, with integer or float operands and results only (so it cannot
  fail: the `sea.fp` ops are total); `sea.call` is admitted;
- arguments and results are integers (`iN`) or floats (`f32`, `f16`,
  `bf16`: their bits, docs/design/FloatingPoint.md), at least one result.

What this refuses, and why: nondet (a site would need a name per call and
per context, and replay names would change), assume / assert (a function
that blocks or fails is no value), memory updates and allocations (no
object table effects), prints, control flow (one block makes inlining a
clone, also into the one-block `inv` region; `sea.select` covers the
conditional values, since every integer op is total), pointer and address
ops (they can fail on an abstract program), loads (section 5).

`sea.call`:

- `Pure`. Every callee is pure, so cse and canonicalize may merge or drop
  calls. With this, `summaryOpRefusal` admits a call with integer operands
  and results without a change, and the box bodies admit it too.
- `verifySymbolUses`: the callee exists, is a `sea.func`, and the operand
  and result types match. Recursion is refused here (`call.recursive`): a
  depth-first walk of the calls reachable from the callee, through
  `SymbolTable` lookups in the module; verifySymbolUses runs at the symbol
  table level, where looking at other symbols is allowed.
  [HYP] the walk is cheap for side files of tens of functions; memoized
  per verification if not.
- `sea.func_addr` of a `sea.func` is an error: a specification function
  is no object.

Totality and termination: one block, total integer ops, no recursion, so
every call terminates with a value. No fuel and no partiality are needed
in the semantics.

## 3. Semantics in the VC, the interpreter and replay

Meaning: a call is the function's body with the arguments substituted
(call by value; the body has no effects, so evaluation order does not
matter).

Options for the VC.

- (I) Inline at use, first, as a pass (`sea-inline-calls`): each
  `sea.call` is replaced by a clone of the callee's block, the arguments
  mapped to the operands, every cloned op's location
  `callsite(<op loc> at <call loc>)`, repeated until no call is left (it
  ends: no recursion). The callees stay in the module, unused (programs are
  selected by kind). Postcondition `sea-inline-calls.postcondition`: no
  `sea.call` left.
- (II) Uninterpreted function `f` with its definition per application,
  `f(a) = body(a)` for each call: equivalent to (I) plus a symbol. A
  quantified axiom `forall x. f(x) = body(x)` takes the query out of
  QF_BV. SMT-LIB `define-fun` is a macro: (I) again.

Recommendation: (I). Reasons:

- No consumer changes: OpSem, VCGen, Expr, every encoding and every pass
  of the lowering see ordinary ops. Under (II) every type-changing pass
  (section 1) must rewrite signatures, and SeaM's read rewriting cannot
  look through an uninterpreted application.
- Size: Expr hash-conses terms, and cse runs in the lowering, so two calls
  with the same operands give one term. Calls on distinct operands give
  distinct terms under (I) and (II) alike, since (II) needs one definition
  instance per application. (II) pays only when a solver gains from the
  opaque symbol (lazy expansion), which is a solver concern
  (the SMT hand-off boundary). Keep (II) as a measured option if a use
  shows a blowup.
- Sites: a pure function has none, so inlining never creates names;
  unrolling, contexts (`nd.<site>.<ctx>`), the loops file and replay names
  are unaffected.

Where the pass runs.

- sea-vc: right after parsing and linking (section 4), before
  `--recover-asserts`, `--summarize-loops` and the `--unroll` pre-pass
  (`sea-vc.cpp:3110` onwards). Calls in `inv` / `post` regions are then
  inlined before `sea-summarize-loops` clones the regions; a call in a
  `sea.loop` body before `sea-inline-loops`; a call in a box body before
  `sea-lower-box-all` / `sea-expand-box-set` clone it.
- A `sea.box.set` body admits only ops with one result (`boxSetBodyRefusal`,
  "an op without one result"), and the inlined copy of a call is a set of
  ops of the macro's body. A call of a multi-result macro in a box.set body
  is therefore refused; the body calls a one-result macro wrapper that
  returns the needed result of the multi-result one.
- The first pass of the lowering also refuses a call (`lower.call-op`, as
  `lower.loop-op`, `lib/Transforms/Passes.cpp:519`), and VCGen refuses one
  (`vc.call-uninlined`), so no other pass and no encoding meets one.
- sea-opt: `--sea-inline-calls`, a module pass (it reads callees, which
  are siblings of the programs; a pass nested on `sea.program` must not).

The interpreter.

- Options: (a) it runs `sea.call` directly: bind the callee's block
  arguments to the operand values, evaluate the block with `execBodyOp`,
  define the results; one step per op, as in `execBoxAll`. (b) It refuses
  calls (as seaimp ops, `sea-run.cpp:1526`) and sea-run inlines first.
- Recommendation: (a). The interpreter is the golden semantics: sea-run
  runs the program as written. With no
  recursion, a callee's block arguments are bound by at most one active
  call at a time, so the value environment keyed by `mlir::Value` needs no
  frames. Reports keep the call's position (the failing op is the assert
  that uses the value; a call itself cannot fail).
- Summaries stay ignored by the interpreter, calls in them included.

Replay: sea-vc replays the lowered program, which has no calls; the
inlined ops carry callsite locations, so `assert-at`, prints and path
entries name the side file. `--replay-original` replays the program
before the lowering but after the inlining, which sea-vc runs right
after parsing (stage 3): the original it keeps has no calls. The
inlining is exact, and the oracle checks it against (a).

Oracle: a differential test in the style of `sea-inline-loops-test`:
random programs with calls (in blocks, in `sea.box.all` bodies, in calls),
interpreter on P vs on `sea-inline-calls(P)`, same inputs, same run and
outcome.

## 4. Linking a side file

Facts.

- No `mlir-link` at the `LLVM_REVISION` pin (upstream `mlir/tools` has
  none).
- `cat main.mlir side.mlir | sea-opt` merges two files whose top-level ops
  are not wrapped in an explicit `module` (checked); a clash is the symbol
  table's "redefinition of symbol" error (checked). Every position then
  names `<stdin>` or the concatenated file, and an explicit `module {}` in
  either file nests instead of merging (checked). Not usable for
  diagnostics.
- `parseInputFile` (`include/sea/Interp/ParseInput.h`) gives every op its
  file position, including name-only locations: ops parsed from a side
  file keep `side.mlir:L:C`.

Options.

- (L1) A library function `sea::linkFile(ModuleOp dst, StringRef file)`:
  parse with `parseInputFile` in the same context, check, move the
  top-level ops into `dst`. Entry points: `--link=<file>` (repeatable) on
  sea-vc and sea-run, applied right after parsing; a module pass
  `sea-link{files=a.mlir,b.mlir}` for sea-opt pipelines and tests.
- (L2) A standalone `sea-link a.mlir b.mlir -o out.mlir`, printing with
  debug info so positions survive. Composes with every tool, but every run
  writes an intermediate file, and the `.mlir` positions of the output are
  those of `out.mlir` unless the reader keeps the `loc` attributes
  (parseInputFile keeps file locations it reads; [HYP] the result is the
  same positions as L1).
- (L3) An import op in the IR (`sea.import "side.mlir"`). Rejected: file
  access from IR, path resolution rules.

Recommendation: (L1); (L2) later if a harness wants a linked file.

Rules of the first version:

- A side file holds `sea.func` ops only (`link.side-op` otherwise), so a
  side file cannot add or replace a program.
- A symbol defined in both modules, or in two side files, is an error
  (`link.symbol-clash`, naming both positions). No override, no weak
  definitions, no renaming; visibility (`private`) has no linking meaning
  yet.
- Module attributes: the merged module keeps the main module's. A side
  file states each of its module attributes with the main module's value
  (`link.module-attr-mismatch` otherwise, naming the attribute and both
  values); none is carried into the module, since a module attribute
  holds for every program of the merged module. `sea.fp_env` has its own
  form of the rule ([FloatingPoint.md](FloatingPoint.md), section 6,
  `link.fp-env-mismatch`). The side module's name and visibility (the
  inherent attributes of `builtin.module`) are not linked.
- Unused functions stay and are verified like the rest.
- The merged module is verified once more (calls resolved, recursion
  refused across files).
- sea-vc reports `link: files=<n> funcs=<m>` so a verdict names what it
  rests on. sea-run prints no line (its `--fuzz-serve` and other modes
  have their own stdout protocols); its errors are the same.

As implemented (stage 4):

- With `--link`, the input is parsed without the verifier (its calls may
  name a side file's macros), each side file is parsed the same way
  (`parseInputFile`, text or bytecode, positions kept) and its macros
  appended in order; then the merged module is verified once and passes
  `checkTopLevelOps`. Without `--link` nothing changes. A clash names the
  first definition's position in the message and the second's as the
  error's location. A side file may call macros of the input and of other
  side files, in any order of `--link`.
- sea-vc runs `sea-inline-calls` after the linking, so `--program`,
  `--replay-original`, the summaries and the unrolling see linked,
  inlined programs. The sub-jobs (`--check-inb` / `--split-asserts`
  parts, the `--unroll-check-cuts` query) run on programs written after
  the inlining and do not get `--link`. A `--reach-witness` file's
  `replays on:` line names the `--link` options. The `--check-inb` /
  `--split-asserts` manifest's `source` names the input only, not the
  side files.
- sea-opt: `--pass-pipeline='builtin.module(sea-link{files=a.mlir})'`.
  sea-opt verifies its input when it parses it, so an input whose calls
  name side-file macros needs
  `--mlir-very-unsafe-disable-verifier-on-parsing`; the pass verifies the
  merged module. `sea-link` must be the first pass of the pipeline: with
  the parse-time verifier off, any pass before it runs on unverified IR.

Declarations (implemented with generated loop summaries,
[PureLoops.md](PureLoops.md), "Generated summary functions"):

- A `sea.func` without a body is a declaration, `sea.func private
  @f(i32, i32) -> i1`: a signature whose definition comes from a side
  file. It must be private (an error otherwise); its signature follows
  the definition rules (integers, at least one result). A call of it
  verifies as a call of a definition: a call always names a declared or
  defined `sea.func`, never an unresolved symbol.
- Linking: a definition and a declaration of one name (in either order,
  the input or a side file) must have the same signature
  (`link.signature-mismatch`, which prints the signature found and the
  one expected, e.g. `has the signature (i32) -> i1, expected (i32, i32)
  -> i1 as the declaration at <loc>`); the declaration is erased and the
  definition stays where it is. Two declarations of one name become one.
  Two definitions stay `link.symbol-clash`.
- A call of a declaration left undefined, anywhere in the module (every
  program, selected or not, and every macro, called or not):
  `sea-inline-calls` refuses it (`call.undefined`, before it inlines
  anything; sea-vc runs it right after linking); sea-run refuses it once
  before any run, fuzz loop or served request (`interp.call-undefined`,
  exit 1, bad input), and the interpreter before a run. One check
  (`sea::checkUndefinedCalls`) for all, so the tools and the inlining
  oracle agree.
- `sea-summarize-loops{generate=}` makes declarations, tagged
  `sea.summary.generated`; nothing else does yet.
- `sea.uf` (a unit attribute) marks a declaration as an uninterpreted
  function: a function the module does not define, known by its
  signature ([UninterpretedFunctions.md](UninterpretedFunctions.md),
  section 7). Its calls are not undefined calls: `sea-inline-calls` keeps
  them (in programs and in inlined macro bodies), the VC applies
  `fn.<symbol>` to the arguments, a counterexample takes its values from
  the model's table, and sea-run takes them from its inputs (rows
  `fn.<name>@<args>=<v>`, the missing-input policy, the fuzzer).
  `sea-link` refuses a definition of its name (`link.uf-defined`) unless
  `--link-override-uf` swaps the body in, and refuses a plain declaration
  of it (`link.uf-mismatch`). It needs at least one argument and exactly
  one result.

Diagnostics: by section 1, a failing obligation whose condition comes from
a side-file function already reports the side file's position, with the
loop's position as the assert-op and `inlined-at` the call.

## 5. Read-only memory arguments

The wanted extension: a `!sea.mem<...>` argument that the function only
reads with `sea.load` (and `sea.mem.is_modified`), with pointer and
address arguments for the addresses. Example: an invariant that reads a
counter cell, or a table.

What a load inside the function would mean, after inlining (I): a load of
the call's memory operand at the call site. Per encoding:

- lower (array encoding of placed programs): an ordinary `select`.
- `--seam`: an ordinary read, rewritten under A-SEP / A-NULL / A-NOWRAP
  like any program read and reported as such; `--check-inb` instruments it
  with a bounds check like any access (it then is a check of the
  specification, not the program; the position in the side file tells
  them apart).
- `--mem=lambda`: an ordinary application of the memory term.
- shadow memories: roles are computed after inlining, so a shadow memory
  passed to a function is classified by its chain as before; the
  per-object pattern of `sea-lower-shadow` is visible at the call site.
- fat pointers, widening, tracking: the inlined loads and pointer ops are
  program ops when these passes run.

So inlining makes the encodings trivial: they never see a function. The
precedent is `sea.box.all`, whose body reads outer memories and is cloned
into the program by its lowering.

What does not become trivial:

1. Loads can fail. An integer-only function cannot fail; one with loads
   can (out of its object, a null pointer, an abstract pointer op), and a
   `sea.select` evaluates both arms, so a guarded read `i < n ? a[i] : 0`
   still loads `a[i]` for `i >= n`. In a program block or a box body this is
   the existing rule (a load the program makes; the interpreter reports
   it, A-INB covers it). In an `inv`, it breaks the summary contract
   "Inv cannot fail": Inv is assumed at the fresh state, and an
   out-of-object read there is an interpreter error on replay but a value
   in the VC. Needs: a well-definedness obligation for Inv (assert that
   every read of Inv is in its object, before the assume) or a total
   "specification read" with its own semantics in the interpreter and the
   VC. Neither exists.
2. Post_j over s0. Post reads the initial state s0 after the body
   consumed it: a load of an earlier memory version. The in-place
   interpreter reads the current contents ([Memory.md](Memory.md), loads
   of earlier versions), so a replay of the summarized program can
   mismatch when the body wrote the cell. Needs: refuse memory s0 in Post
   loads, or a copy.
3. The interpreter's direct execution (section 3, (a)) must bind a memory
   argument to the caller's buffer (as `sea.loop` binds an `ins` memory,
   `Interpreter.cpp:2305-2316`, restoring the version after the call), and
   memory roles must link a call's memory operand to the callee's argument
   (as they link `sea.loop` edges), or a shadow memory read in a function
   is bounds-checked as data. Inlining before every run would avoid both,
   at the cost of the direct semantics.
4. seaimp: a seaimp memory is a region, reached only through region ops
   (CLAUDE.md, seaimp); a call with a memory operand in a seaimp program
   needs a region form (`seaimp.call` reading `%region`, expanded to a get
   before Mem2Reg, as `seaimp.load`).
5. `--seam` is refused with summaries (`summarize.seam`), and A-INB on a
   summarized program is open ([PureLoops.md](PureLoops.md), "Summaries:
   first slice", [HYP] there). Loads in Inv make that question concrete.

Verdict: defer memory arguments from the first version.

- The function mechanism with memory arguments is small (the box-body
  rule, items 3-4), and calls from program blocks and box bodies would
  work under every encoding by inlining.
- It does not serve the motivating use alone. An invariant that reads
  memory needs loads in Inv / Post, a change of the summaries (items 1, 2,
  5), which the summaries follow-ups already list ("loads in Inv / Post").
  The integer-only rule of `summaryOpRefusal` keeps refusing a call with a
  memory operand in a summary until then, without a change.
- Order: integer functions first; then memory arguments for calls outside
  summaries (stage 4 below); then loads in Inv / Post with their
  obligation, which serves invariants over cells and tables.

## 6. Staged plan

Each stage is a commit series with its tests; cheap gates per stage
(check-sea), the attestation at the top of the stack.

1. Ops and verifier. `sea.func`, `sea.call`, `sea.return` in
   `SeaOps.td`; the body rule of section 2; `verifySymbolUses` (callee,
   types, `call.recursive`); `sea.func_addr` of a `sea.func` refused.
   Tests: `test/Dialect/Sea/func.mlir` (roundtrip, calls in a block, a box
   body, an `inv`, a macro; `sea.func_addr` of an unresolved name),
   `func-invalid.mlir` (each refusal: nondet, assert, assume, an address
   op, nsw, two blocks, a pointer and a signed argument, a nested box, a
   print, an op of an unregistered dialect (also in an `inv` and a box
   body), no result, a return type, recursion direct and mutual, unknown
   callee, a callee that is no sea.func, wrong signature, `sea.func_addr`
   of a macro, `sea.return` outside a sea.func),
   `test/Tools/top-level-ops.mlir` and `test/SeamExport/fail-closed.mlir`
   (`input.top-level-op`). No `Semantics.cpp` or
   `check-semantics.py` entry: like `sea.box.all`, these are not value
   ops; the ops inside are covered there already.
2. Interpreter. `sea.call` run directly (section 3, (a)). Tests:
   `test/Interp/call.mlir` (an assert on a call result, nested calls, a
   call in a box body, the step count limit inside a callee). Lean: the
   call is substitution in sea-bed (follow-up there).
3. Inlining and the VC. `sea-inline-calls` (module pass, callsite
   locations, postcondition), run first by sea-vc; `lower.call-op`,
   `vc.call-uninlined`. Tests: `test/Transforms/inline-calls.mlir` (the
   rewrite in a block, a box body and an `inv`, nested callsite locations,
   `lower.call-op`), `test/VC/call.mlir` (proofs and sats in a block, a
   box body and a CFG loop, `--replay-original`, a sat whose `assert-at`
   names the macro with `inlined-at` the call; an `inv` as a call: a
   proof, and a wrong Inv whose step obligation's `assert-at` is in the
   macro, inlined at the `inv`'s call). `vc.call-uninlined` has no test:
   sea-vc inlines before VCGen runs. Oracle: the
   differential test interpreter(P) vs interpreter(inline(P))
   (`unittests/InlineCalls`, `ORACLE` in its lit test).
4. Linking (implemented). `sea::linkFile`, `--link` on sea-vc and
   sea-run, `sea-link` pass, `link:` line, `--agent` guides updated.
   Tests: `test/Tools/link.test` (two side files, a shared definition
   used by two loops, calls across the files in both directions, a
   bytecode side file, a clash with the input and a file linked twice, a
   program in a side file, recursion across files, an unused macro that
   does not verify, positions in the report of a failing step
   obligation).
5. Later, with a use: memory arguments (section 5, outside summaries),
   then loads in Inv / Post (summaries), then the side-file attachment of
   invariants (section 7).

## 7. Sketch: an invariant from a side file

Not designed here; this shows the intended use of stages 1-4.

```mlir
// specs.mlir: one definition serves many loops
sea.func @in_range(%i: i32, %lo: i32, %hi: i32) -> i1 {
  %a = sea.icmp ule, %lo, %i : i32
  %b = sea.icmp ule, %i, %hi : i32
  %ok = sea.and %a, %b : i1
  sea.return %ok : i1
}
```

```mlir
// main.mlir: the loop's inv is one call
  } inv {
  ^bb0(%i: i32, %n_: i32):
    %z = sea.const 0 : i32
    %ok = sea.call @in_range(%i, %z, %n_) : (i32, i32, i32) -> i1
    sea.yield %ok
  }
```

`sea-vc --link=specs.mlir --lower --summarize-loops main.mlir`: link,
inline (the `inv` holds the ops of `@in_range`, located in `specs.mlir`
and inlined at the call), summarize, lower. The later side-file step would
write the `inv` region itself from a file keyed by loop (head id or a loop
name), each region a call of a named definition with the loop's state and
inputs as arguments.

## 8. Open decisions

D1. Representation: new `sea.func` / `sea.call` / `sea.return` (B) or
upstream `func` with an attribute (A). Recommendation: (B), section 2.

D2. Name. `sea.func` collides in reading with `sea.func_addr`, which names
C functions. Alternatives: `sea.def` / `sea.apply`, `sea.spec.func`.
Recommendation: `sea.func` (the name PureLoops.md uses), with
`sea.func_addr` of a `sea.func` refused.

D3. Body form: one block (recommended: inlining is a clone, also into
`inv`; `sea.select` for conditional values) or a CFG with
`sea.return` in several blocks (needs either multi-block summary regions
or a select conversion; a load under a branch is the only gain, which
matters only with memory, section 5).

D4. Argument types in the first version: integers only (recommended,
matches the summary rule) or also structs / pointers / addresses (pointer
ops can fail on abstract programs; structs need scalarization of
signatures or inlining before scalarization, which (I) gives).

D5. Recursion: refused (recommended). Bounded recursion or recursion with
a fuel argument has no use yet.

D6. VC: inline before everything (I, recommended) vs uninterpreted
function (II). (II) only as a measured option.

D7. Interpreter: runs calls directly (recommended) vs refuses them and
sea-run inlines first.

D8. Linking: library + `--link` on sea-vc / sea-run + `sea-link` pass
(L1, recommended) vs a standalone tool (L2). Side files hold `sea.func`
only; every clash is an error. Implemented as recommended (stage 4).

D9. Read-only memory arguments: deferred (section 5). When they come: the
box-body rule for the function, calls outside summaries first; loads in
Inv / Post as a separate summaries step with a well-definedness
obligation.

D10. Report of a failing obligation whose Inv is a call: today
`assert-at` names the side file and `assert-op` the loop (checked). An
extra field naming the function (`summary-inv=@in_range`) is possible;
recommendation: none until the side-file attachment exists.

## 9. Later: recursion

Iteration inside a specification (a sum over a range, a fact about every
cell of a table, a count) needs recursion, or a loop, in the function.
What changes then:

- Inlining no longer terminates. Calls stay function symbols with
  definitions: an uninterpreted symbol `f` and its definition, in SMT-LIB
  `define-fun-rec` (z3 has it; Yices and Bitwuzla do not), or an unfolding
  to a bound with the rest cut, as `sea-unroll` cuts loops, with the cut
  as a named premise (`assume.*` line) discharged by a separate query.
- Totality is no longer by construction. Termination needs a decreasing
  measure per recursive call (for example an unsigned argument that drops
  by at least one), discharged as a separate obligation, not assumed in
  the query that uses the function (conditional soundness).
- Branching must be lazy. `sea.select` evaluates both arms; a recursive
  call under the base case would recurse without end in the interpreter
  and in an eager unfolding. Needs a lazy select or a real if-then-else
  (control flow in the body, or a region op), in the interpreter, replay
  and the encoding.
- The useful cases read memory (the sum of a table, every cell of a
  range), so this depends on the deferred read-only memory arguments
  (section 5), including the well-definedness of loads.
- The interpreter needs call frames: the stage 2 shortcut (one binding of
  a callee's arguments at a time) holds only without recursion.

Nothing in stages 1-4 blocks this path:

- Op names. `sea.func` / `sea.call` / `sea.return` can carry a later
  kind: a recursive function is a `sea.func` with an attribute (or a
  separate op, `sea.func.rec`), with its own verifier rule; macros keep
  theirs. The macro rule is one predicate on the body
  (`sea::macroBodyRefusal`) and the recursion check one walk in
  `sea.call`'s `verifySymbolUses`; a recursive kind relaxes them per kind
  instead of changing the macro contract.
- The inline pass inlines calls of macros. With recursive functions it
  inlines macros only and leaves calls of the others; the refusals
  `lower.call-op` / `vc.call-uninlined` then mark exactly where an
  encoding of calls (OpSem: a function application term) has to come in.
- `sea.call` is `Pure` today: no memory effect and always speculatable,
  which holds because every callee is a total macro. A call of a recursive
  function has no memory effect either, but it is not speculatable (a
  hoisted call may not terminate): a recursive kind needs
  `ConditionallySpeculatable` on `sea.call` (`NoMemoryEffect`, speculatable
  only when the callee is a macro), not `Pure`. A local change to the op's
  traits; no pass relies on the call being speculatable beyond what MLIR
  derives from the trait.
- Linking moves top-level `sea.func` ops; a recursive kind links the same
  way.

Option: macros stay a distinct, differently supported concept. Macros
are always inlined, always total, and cost nothing in the solver
interface; recursive functions bring obligations, solver restrictions
(`define-fun-rec`) and a different interpreter mode. Keeping the two
apart (macros = `sea.func`, recursive functions a new op) makes the
difference visible in the IR, at the cost of two ops for related things.
The choice is open until a recursive use exists; stage 1 does not fix it.
