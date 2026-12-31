# sea-mlir

An MLIR dialect (`sea`) for the programs SeaHorn generates verification
conditions from, with an interpreter (golden semantics, counterexample
replay) and a VC generator. Research prototype: uses the newest MLIR, no
text-format stability.

## Build (out of tree, against an installed LLVM+MLIR)

LLVM `main` at the commit in `LLVM_REVISION`, built with
`-DLLVM_ENABLE_PROJECTS=mlir -DLLVM_ENABLE_ASSERTIONS=ON -DLLVM_INSTALL_UTILS=ON`.

```bash
cmake -S . -B build -GNinja -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_C_COMPILER=clang-18 -DCMAKE_CXX_COMPILER=clang++-18 -DLLVM_ENABLE_LLD=ON \
  -DMLIR_DIR=<llvm-install>/lib/cmake/mlir -DZ3_ROOT=<z3 install> \
  -DSEA_Z3=<path to z3 binary> \
  -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
ninja -C build check-sea
```

`check-sea` runs lit with `LLVM_LIT_ARGS`, default `-sv -j8` (a bounded
default, not tuned; one worker per core otherwise). Override:
`-DLLVM_LIT_ARGS="-sv -j<N>"`. An existing build dir keeps its cached value
(configured without it: `-sv`); set `-DLLVM_LIT_ARGS` once.

Also needs Boost (headers), GMP and z3 (`Z3_ROOT`). Yices 2 is optional
(`-DSEA_ENABLE_YICES=AUTO|ON|OFF`, `YICES2_ROOT` if not system-wide; the pin,
2.8.0, is BSD-3-Clause and release binaries link it; tests that need it: `REQUIRES: yices`
or `%if yices %{ ... %}`). Bitwuzla (pin 0.11.1) is optional: `-DBITWUZLA_ROOT=<install>`
enables `--solver=bitwuzla` (`docs/design/Bitwuzla.md`).
`-DSEA_EXPENSIVE_CHECKS=ON|OFF` (default: ON for Debug only) builds the
checks of IR handle lifetimes (`include/sea/Support/ExpensiveChecks.h`;
rules in docs/agents/rules.md, "IR handles").
`-DSEA_INSTALL_DEV=ON` (default off) adds the developer package: headers,
static libraries, `lib/cmake/sea-mlir` (`cmake/SeaDevPackage.cmake`,
`cmake/SeaMLIRConfig.cmake.in`; docs/guide/extending.md; tests
`test/DevPackage`, run by `just dev-package-check` =
`utils/dev-package-check.sh`, which leaves the option off; also in
`just release-check`).

## Layout

- Lean counterparts: seam-lean (SeaM rules), sea-bed (dialect semantics), sea-arena-lean (rewrite certificates); `docs/trust/formal.md`.

- `include/sea/Dialect/Sea/*.td` — the dialect (ODS); `lib/Dialect/Sea/`
- `include/sea/Dialect/SeaImp/`, `lib/Dialect/SeaImp/` — `seaimp`, the
  imperative layer over sea: variables (`seaimp.var` / `get` / `set`),
  lowered to SSA values by `sea-lower-seaimp` (MLIR Mem2Reg; first in the
  VC lowering; a read before any set = `sea.nondet "<name>" [<site>]` for integers and floats,
  `sea.ptr.null` for pointers, `sea.mem.nondet` for memories, or
  `sea.mem.const %v` for `seaimp.var "m" init %v`). A memory
  variable is a region, reached only through region ops (no get / set of
  a memory: every lowered version is used linearly): `seaimp.load` /
  `store` / `memset` / `memmove` / `memhavoc` / `mem.fill` / `is_modified` /
  `reset_modified` / `print.mem` (the sea op without the Mem-SSA plumbing,
  expanded to get / op inplace / set before Mem2Reg; load / is_modified
  also in a box.all body, read before the box) and `seaimp.alloca` /
  `malloc` / `global %region` (allocation names its region; lowered to
  the sea op). `sea-erase-mem-ssa` is the inverse for a program's one
  memory (linear chains from one entry `sea.mem.nondet` or constant
  `sea.mem.const` root only; converts sea.alloca, not malloc / global).
  No runtime semantics, on purpose: an exception to the new-op rule below
  (no `Semantics.cpp`, no `check-semantics.py`, no interpreter tests);
  Procedures: `seaimp.proc` / `seaimp.call` / `seaimp.return` (leaf
  procedures of register arguments and results; each refusal a verifier
  kind `proc.*`), inlined by `sea-inline-procs` right after parsing and
  `--link` in sea-vc and sea-run (one function, `sea::inlineProcs`), so
  nothing downstream sees one.
  sea-run runs seaimp elaborated (procedures inlined, sea-lower-seaimp on
  every program, then the run), sea-vc lowers them first under `--lower`
  and refuses them otherwise; docs/design/SeaImp.md,
  docs/design/Procedures.md
- `include/sea/Dialect/Sea/Semantics.h` (`lib/Dialect/Sea/Semantics.cpp`) —
  op semantics (`evalPureOp`, the only place values are computed: the
  interpreter and the op folders call it; it lives in the dialect library
  so the folders can); `include/sea/Interp/Interpreter.h` — CFG execution,
  nondet sources
- `include/sea/Expr/`, `lib/Expr/` — Expr (SMT terms) and its z3 / Yices
  / Bitwuzla (optional)
  backends, ported from SeaHorn; read `include/sea/Expr/README.md` first.
  One C++ style everywhere: LLVM / MLIR (`.clang-format`).
- `include/sea/VC/` — VC generator, SeaHorn's split: `OpSem.h` (symbolic
  execution of sea ops on a `SymStore`) and `VCGen.h` (block guards, edges,
  block arguments; BMC form check); `Names.h` (VC symbol names = printed
  MLIR names); `Replay.h` (model -> interpreter run, with validation);
  `Split.h` (case splitting of the VC at the definitions of chosen values
  / block guards, `sea-vc --split`; also the ite census of
  `sea-vc --ite-stats`; docs/design/Split.md);
  `Origins.h` (Expr node -> location of the sea op that made it, recorded
  by OpSem and followed through simplify / boundary / Ackermann: `sea-vc
  --arith-stats`, `--ack-dump-pairs`; the census is `tools/sea-vc/ArithStats.h`);
  `sea/Expr/ArithShape.hh` (the arithmetic nodes and their operands' value
  trees, shared by those reports and Origins);
  `sea/Expr/ExprMlir.hh` (Expr terminals holding mlir::Value / Block)
- `include/sea/Support/WriteFile.h` — `writeFileAtomic`: every output file
  is written whole (tmp + rename; `-` = stdout; a non-regular target is
  written directly); a failed write is an error of the flag's kind
- `lib/Transforms/` — passes: `sea-place-static` (abstract pointers ->
  constant addresses; each object is a `sea.segment`, whose result, the base
  address, replaces the object's uses: no folder, so sccp keeps it; each
  object owns a power-of-two slot by default, `slots=none` /
  `sea-vc --place-slots=none` packs them as SeaHorn does plus the
  redzone: every object is followed by a free redzone, `redzone` /
  `sea-vc --place-redzone`, at least and by default 1 unit: a
  one-past-the-end address is in no other object (checked);
  `place-out` / `place-in`: the placement written to / taken from a file,
  checked, `sea-vc --place-out` / `--place-in`), `sea-scalarize-structs`
  (register structs -> their leaves; runs first), `sea-expand-memset`
  (symbolic length -> bounded store chain + explicit assume),
  `sea-expand-mem-fill` (`sea.mem.fill`, constant cells written from an
  address, e.g. a global initializer -> one store per cell of the
  memory's cell type; in the lowering right after sea-widen-memory, which
  packs a widened memory's fill bytes into words; `keep-bytes` (sea-vc
  --seam) keeps the fills of byte memories, SeaM's `mfill` term; otherwise
  the VC refuses a fill: `vc.mem-fill`; an expansion of more than 2^16
  cells is error `vc.mem-fill-large`, above 1024 a warning
  `vc.mem-fill-expanded-large`, as box.set; docs/design/MemFill.md),
  `sea-expand-box-set` (`sea.box.set`, cell p + stride*t := f(t) for
  t < min(n, 2^(w-a)), a pure integer (or float) body -> one store per cell, the
  body cloned at each t, for a constant count of at most 2^16 cells
  (memset's bound, `vc.box-set-large`); a symbolic count it does not
  keep is an error, `vc.box-set-symbolic`; `keep` (sea-vc --mem=lambda) keeps every
  set, encoded as its definition; `keep-seam=symbolic|all` (sea-vc --seam,
  `--seam-box-set`) keeps the sets of SeaM's `mgen` term (a data memory of
  the exact layout with a 64-bit index, a shadow memory: a pointer-indexed
  one over pair keys, sea-lower-shadow keying the start and clamping the
  count); right after sea-lower-box-all and sccp
  in the lowering; the sets of pointer-indexed shadow memories
  (defer-pointer-shadow) again right after sea-lower-shadow, over their
  keys; derivations `utils/derive-box-set.py`;
  docs/design/BoxSet.md),
  `sea-expand-small-memmove` (constant length <= K -> all source loads,
  then the stores: exact; `sea-vc --expand-memmove=K`, off by default,
  for --seam reads whose mcopy range test stays open;
  docs/design/SeaM-memops.md),
  `sea-split-critical-edges`,
  `sea-split-wide-access`, `sea-expand-intrinsics` (min/max, abs, bswap,
  funnel shifts, overflow ops; mul overflow kept for z3 and Bitwuzla),
  `sea-wrap-flags`
  (nsw/nuw promises -> assume/assert/drop), `sea-sink-assumes` (every
  assume of a BMC-form program -> one assume of the conjunction on the
  path, before the assert: SeaHorn's UnifyAssumes; `sea-vc
  --sink-assumes`, off by default: a solver tradeoff), `sea-range-fold`
  (icmp / i1 op / select condition settled by integer ranges: the sea ops'
  InferIntRangeInterface, upstream transfer functions adapted to total
  semantics in `lib/Dialect/Sea/SeaIntRanges.cpp`, intersected with the
  simple bounds of dominating assumes, at the candidate's definition; `sea-vc --range-fold`,
  off by default; `check`: the paranoid job; docs/design/RangeFold.md),
  `sea-assume-fold` (uses of an i1 that a dominating assume or assert,
  or every edge into a dominating block (cond_br %c: 1 on the true edge,
  0 on the false one), fixes, its conjuncts and negations -> constants:
  exact, on by default in the lowering right before sea-merge-asserts,
  `sea-vc --lower-disable=assume-fold`; not under `--reach` unless
  `--reach-fold-facts`, which also runs sea-prune-edges; `select c, x,
  false` / `select c, true, x` count as and / or here and in sea-range-fold; a fact `x == K` on an integer x
  replaces x's uses by K, never on addresses / pointers;
  docs/design/AssumeFold.md),
  `sea-normalize-bool` (the i1 normal forms of the sea folders and
  canonicalization patterns, on the i1-result ops only: `select x, true, false`
  -> x; icmp of an i1 or its zext / sext with a constant -> 0, 1, x or
  `icmp ne x, true`; `xor c, true` of a comparison with no other use ->
  the inverse comparison; in the lowering after the first sccp, before its
  cse and every fact fold, `sea-vc --lower-disable=normalize-bool`;
  docs/design/FactFolds.md, K8),
  `sea-prune-edges` (edges on which no execution reaches an assert or a
  halt: constant block arguments that make the target's leading assume 0,
  targets whose paths all block; a cond_br with one -> assume + br, rounds
  with assume-fold / canonicalize / cse to a fixpoint: exact for the safety
  query, on by default after the final canonicalize, off under `--reach`
  unless `--reach-fold-facts`, `sea-vc --lower-disable=prune-edges`,
  `sea-vc-lower{reach=true}` / `{prune-edges=false}`;
  docs/design/PruneEdges.md),
  `sea-widen-memory` (byte
  memory -> aligned words when every access provably fits, per memory the
  largest size <= k; in the lowering with `sea-vc --widen-memory=k`), `sea-apply-tracking`
  (tracking_on/off markers -> `tracked` updates; first in the lowering after sea-lower-seaimp),
  `sea-verify-shadow` (the shadow-memory refusals, `shadow.mixed-chain` /
  `memmove-mixed` / `pointer-cell`, `sea::verifyShadowMemories`, also run by
  the interpreter before a run; first in the lowering after
  sea-lower-seaimp; `include/sea/Dialect/Sea/ShadowMemory.h`,
  docs/design/ShadowMemories.md), `sea-lower-shadow` (pair keys,
  `sea.shadow.key` of `!sea.key<w>` = concat(base, (w + 1)-bit offset),
  for every pointer-indexed shadow memory not of the per-object form
  (single-cell loads / stores at sea.ptr.base, which it marks
  `sea.shadow_per_object`, as sea-lower-tracking does its roots);
  sea-place-static refuses an unmarked pointer-indexed shadow memory,
  `place.shadow-unlowered`; first in the lowering of abstract programs;
  SeaM rules `shadow.key-apart` / `shadow.key-index` / `shadow.key-in` /
  `shadow.key-eq` / `shadow.key-copy`),
  `sea-lower-tracking` (tracking -> a shadow memory chain per tracked
  memory, keyed by sea.ptr.base, starting as sea.mem.const 0 shadow:
  read by object identity in the VC, never by a pointer premise),
  `sea-lower-fat-pointers` (offset / size companions of pointers and of
  pointer-holding memories; ptr.base / dereferenceable become arithmetic;
  a never-written cell has companions 0 (`ptr-meta-root=zero`, default;
  `free`: unconstrained), so a pointer loaded from it has size 0 and is
  not dereferenceable (warning `fat.ptr-load-unwritten`); an integer store
  or a partial pointer store over a pointer leaves the old companions, so
  a query of a loaded pointer rests on the assumption ptr-meta-intact
  (not needed with zero roots and neither in the program);
  `ptr-meta-addr=check` / `sea-vc --ptr-meta-addr=check`:
  a third companion, the address the metadata belongs to, checked by the
  `--check-inb` bounds checks, which then rest on ptr-int-copy-inb when
  pointer bytes can reach another pointer's cell other than whole: an
  integer load and write of pointer memory, or a pointer store / memmove that
  may cover part of a stored pointer (`align` absent or below the pointer's
  size, memmove length not a constant multiple of it));
  `sea-lower-ptr-index` (`sea.ptr.index`, explicit GEP pointer arithmetic with trusted no-wrap flags, -> mul / add / ptr.add, flags dropped; standalone only: the VC encodes the op as a PTR_INDEX node, docs/design/PtrIndex.md),
  `sea-check-ptr-index` (paranoid job: assert every used GEP no-wrap promise, docs/design/PtrIndex.md section 6; `sea-vc --check-ptr-index`),
  `sea-check-shadow-start` (job: assert that no range op of a pair-form shadow memory starts before its object, asserts `sea.shadow.start`, the program's asserts dropped; `sea-vc --check-shadow-start`; sea-lower-shadow warns `shadow.range-before-object` on a constant negative start; docs/design/ShadowMemories.md),
  `sea-check-inb` (the A-INB discharge job's instrumentation: a bounds
  check, `sea.ptr.dereferenceable`, before every access of an abstract
  program, the program's asserts dropped, tier (a) static discharge) and
  `sea-split-asserts` (the counterpart of sea-merge-asserts: one program
  per assert, the other asserts assumed, pruned to its cone; refuses a
  module with `sea.lemma` / `sea.apply`: `split-asserts.lemma`, lower first),
  `sea-split-covers` / `sea-erase-covers` (`sea.cover %c`, a cover goal
  that changes nothing: under `sea-vc --reach` (kind covers) a branch on
  %c to its reach-site marker, a target; otherwise erased first, `covers:
  ignored=<n>`; passes that would drop one refuse it, `*.cover`),
  `sea-recover-asserts` (the inverse of sea-merge-asserts on SeaHorn's
  export: each edge into the one error block `assert 0; halt` -> an assert
  of the edge's condition, `assume !X; br` -> `assert X`, conjunctions of
  -O3 `or.cond` split, `split-conjuncts=false` off; marker asserts
  cross-checked with `markers=true`, off by default; exact; `sea-vc
  --recover-asserts`, and `--split-asserts` for one part per assert;
  docs/design/RecoverAsserts.md); `sea-vc
  --check-inb` runs each part as a sea-vc process of its own
  (`tools/sea-vc/CheckInbJob.h`, docs/design/CheckInb.md),
  `sea-lower-box-all` (`sea.box.all`, a conjunction over a box of 1-2
  i64 indices, in assert polarity only -> its body at one nondet index
  with `assume(t ult tripcount)`, guarded when the box may be empty; other
  uses are errors; a constant box of at most K indices is expanded instead,
  `sea-vc --box-all-expand=K`; first after sea-apply-tracking in the lowering;
  `witness=true`: the bound in the claim, `or(t outside, body(t))`, no
  assume, the index marked `sea.witness`; docs/design/BoxAll.md),
  `sea-merge-witnesses` (nondets whose forward cone through pure ops and
  loads reaches only assert conditions share one nondet per type, no two
  in one conjunct of an assert; `ptr.add(ptr.add(p, o), w)` re-indexed to
  `ptr.add(p, c)`, w = c - o, p the deepest base the class's chains over
  one object share; candidates the `sea.witness`-marked nondets,
  `all=true` every one; exact for the safety query; `sea-vc
  --merge-witnesses` (off by default) runs it after sea-lower-box-all in
  witness form, not in the jobs that assume or drop asserts;
  sea-split-asserts refuses a merged program; docs/design/WitnessMerge.md),
  `sea-instantiate-assumes{manifest=}` (module pass, standalone: a
  `sea.box.all` assumption over a root `sea.mem.nondet` with no update
  before it (byte entries ptr.add(c, w*t) of a byte data memory, keyed or
  address cells addr.from_int(a + t); box from 0, step 1) -> prophecy
  indices, one per load of the memory's chain (`assume e == tau` at the
  load), and the body at each in a branch `e ult N`; byte entries get the
  domain assert `sea.instances.domain`, a module witness
  `@<p>.pre.<tag>.witness` the assert `sea.instances.witness`; the JSON
  manifest labels each complete / incomplete (reasons) / refused
  (`instances.<why>`, the box stays: sea-vc `box-all.use-assume`); a load
  in a cycle or a sea.loop refuses (`instances.load-in-loop`); after
  sea-summarize-loops{strip-markers} it covers a summarized loop's `ins`
  memory; derivations `utils/derive-instances.py`; the straddle fact
  of byte-entry loads at 64 bits: lemma modules of
  `utils/gen-straddle-lemmas.py`, gate `utils/check-straddle-lemmas.py`
  (w <= 8, L <= 16; outside: incomplete, `straddle-unchecked`);
  docs/design/LoopWriteRules.md, 5.6),
  `sea-lower-seaimp` (seaimp variables -> SSA values by upstream
  Mem2Reg, the verifier admitting only promotable variables; region ops
  expanded first; first in the lowering; docs/design/SeaImp.md),
  `sea-erase-mem-ssa` (sea -> seaimp: the Mem-SSA chain of a program's one
  memory -> the region `%mem` and region ops; refuses non-linear chains,
  several memories and a memory not rooted at one entry root;
  erase then lower = an equivalent program,
  test/VC/erase-mem-ssa-corpus.test),
  `sea-promote-allocas` (mem2reg / SROA's scalar split, sea -> seaimp, standalone:
  a `sea.alloca` whose pointer only reaches whole integer loads / stores at
  constant in-bounds offsets of disjoint slots, in one linear data memory
  with one entry root, in a program without `ptr.from_int` -> one
  `seaimp.var` per slot (initial value: the variable's nondet, a fresh
  nondet set at an alloca outside the entry block, or the constant root's
  splat set at the alloca); a syntactic escape check, `sea::PrivateObjects`, no alias
  analysis; kept objects warn `promote.kept-<reason>`, the array reasons
  (size, range-op, box-body, symbolic-offset) alone only counted and
  logged, `promote.kept-array`; `promote:` /
  `promote.kept:` lines on stderr; the chain check shared with
  sea-erase-mem-ssa, `include/sea/Transforms/MemChain.h`; oracle
  `sea-promote-allocas-test`; docs/design/PromoteAllocas.md),
  `sea-isolate-allocas{symbolic-offsets=}` (SROA at the memory level, sea ->
  seaimp, standalone: an object passing the same check without its slot
  conditions (any integer loads / stores, overlapping widths, any layout)
  -> a memory of its own, `seaimp.var "<object>.mem"` (the root's kind:
  nondet, or `init` of the constant) with region loads / stores; symbolic
  offsets only with `symbolic-offsets=true` (off: answers rest on
  `--check-inb` for those accesses); kept objects warn
  `isolate.kept-<reason>`, the array reasons logged, `isolate.kept-array`;
  `isolate:` / `isolate.kept:` lines on stderr;
  oracle `sea-promote-allocas-test --isolate`; docs/design/PromoteAllocas.md,
  section 6),
  `sea-print-strengthen` / `sea-print-weaken` (counterexample print ops,
  weak = by name vs strong = SSA operands, docs/design/Print.md),
  `sea-dump-loops{format=json|wto out= bound= at= edges=}` (read-only, on an inlined clone so `sea.loop` counts; `format=json` (default) writes the loops file: each program's loop tree with bounds, versioned JSON, docs/reference/loops-file.md; `format=wto` prints each program's weak topological order (`include/sea/Analysis/Wto.h`) as `wto.*` lines on stderr, checked against CFGLoopInfo, `edges=true`: feedback / exits / entries per edge; `out`, `bound`, `at` are json-only, `edges` wto-only (`unroll.dump-loops-options`); the former `sea-print-wto` is `format=wto`; unit test `sea-wto-test`; docs/design/Unroll.md),
  `sea-inline-loops` (`sea.loop`, the structured loop, -> a CFG loop of the enclosing region: the head keeps the state, `ins` -> the operands, loop.next -> the back edge, loop.exit j -> a branch to exit j; first in `sea-vc --lower --unroll`, which refuses a sea.loop without --unroll, `vc.loop-unlowered`; the lowering's first pass, sea-unroll, sea-split-critical-edges, sea-prune-edges and sea-merge-asserts refuse one (`*.loop-op`); the interpreter runs sea.loop directly; oracle `sea-inline-loops-test`; docs/design/PureLoops.md),
  `sea-inline-calls` (module pass: each `sea.call` in a program -> a copy of the macro's body, located `callsite(<macro op> at <call>)`; in `sea-vc` right after parsing and sea-inline-procs; the lowering refuses a leftover call, `lower.call-op` (sea-refuse-calls), VCGen `vc.call-uninlined`; the interpreter runs `sea.call` directly; a call of a body-less `sea.func` marked `sea.uf` (an uninterpreted function with a model only, `sea::ufCallee`) stays a call everywhere: the VC applies `fn.<symbol>` (n-ary, include/sea/Expr/UfAckermann.hh, `assume.uf-function`), no sides between functions: a sat is a counterexample for the model's function, replayed with its table and marked (`fnval:` lines, `uf-cex: model model-only=`, `uf=model`), sea-run takes the values from rows `fn.<name>@<args>=<v>`, `--missing` or the fuzzer (one per argument tuple in a run, `fnval:` lines), sea-link refuses a definition (`link.uf-defined`) unless `--link-override-uf`, job modules get the declarations (`sea::copyUfDecls`); docs/design/UninterpretedFunctions.md, section 7; oracle `sea-inline-calls-test`; docs/design/PureFunctions.md),
  `sea-inline-procs` (module pass, `include/sea/Transforms/InlineProcs.h`: each `seaimp.call` in a program -> a copy of the procedure's body, lowered first by `sea::lowerSeaImp` (sea-lower-seaimp on one program or procedure); the call's block split after the call, the copied entry merged into it, the other blocks next in the callee's order, each `seaimp.return` a branch to the continuation, whose arguments are the results; copied ops located `callsite(<proc op> at <call>)`; every copied site a fresh program site, numbered after the program's largest, calls in block order, a copy in the callee's pre-order; then the procedures erased; `sea.func_addr` of a procedure `proc.func-addr`; first in sea-vc and sea-run, right after parsing and `--link`, before axioms, lemmas, macros and replay copies; the VC lowering refuses a leftover call, `lower.proc-call` (sea-refuse-calls, and sea-lower-seaimp alone); oracle `sea-inline-procs-test`; docs/design/Procedures.md),
  `sea-lower-lemmas` (module pass: `sea.lemma` / `sea.apply`, pure integer lemmas -> each application `assert requires; assume ensures`, each lemma's obligation (`assume requires; body; assert ensures`) a branch of every program chosen by an i1 nondet `lemma.<L>` at a new entry, asserts named `lemma.<L>.<label>` with attributes `sea.lemma` / `sea.lemma_engine` (the lemma's `engine`, z3 / yices / bitwuzla: one query refuses an engine other than `--solver`, `lemma.engine-mismatch`; `--split-asserts` runs its parts with it, each part's lowering tail following its solver; docs/design/LemmaJobs.md) / `sea.lemma_z3_params` (the lemma's `z3_params`, which `--split-asserts` gives its parts, and one query whose asserts are all that lemma's); first in `sea-vc`, before sea-inline-calls; `mode=assume-implication`: each application `assume (requires => ensures)`, no obligation branch, what `--check-inb` / `--check-align` / `--check-ptr-index` (which drop the program's asserts) use, their answers resting on the obligations, `assume.lemma-obligations`; `--recover-asserts` refuses lemmas, and the check jobs a program lowered before, `lemma.job`; `--reach` runs, its unreachable answers resting on the obligations, `assume.lemma-obligations` (also for a lowered program, attribute `sea.lemmas`, whose obligation asserts are gone: an R_T); the lowering's guide labels are reserved, `lemma.label`; the interpreter evaluates requires / ensures at an apply, status `lemma-violated`; an `axiom` (no body, no obligation, not in `sea.lemmas`; must mention an uninterpreted function, `lemma.axiom-no-uf`; applied in programs only; optional guard region `when`, axioms only, `lemma.when-theorem`; the fact is `requires & when -> ensures`) -> each application `assert requires` named `apply.<A>.<k>.requires` (the call site's obligation as for a theorem; none when requires is the constant true, none in `mode=assume-implication`), then one assume of `!requires | !when | ensures` (constant-true requires and absent guard left out) named `apply.<A>.<k>.implication` with `sea.axiom = "<A>"` (`kAxiomInstanceAttr`, `include/sea/Dialect/Sea/Uf.h`, with `sea::ufApplication`, the one test of which op applies which uninterpreted function): a local assume, which OpSem encodes as any other (guarded by its block; the mark is bookkeeping). Two independent levels, never mixed: in programs an axiom is used by application and an instance is local (shared only where it dominates; making it global = moving it to a dominating position, a program transformation, design only); in the VC's built-in Expr language theory axioms are global; a program axiom is never encoded as a VC-level global fact (docs/design/UninterpretedFunctions.md, 9.2). `--sink-assumes` leaves instances in place with their mark; the interpreter stops on a false one with `lemma-violated`; sea-vc `assume.uf-axiom`, run B's `uf.axiom-violated`, the consistency query `uf.axioms-consistency` / warning `uf.axioms-vacuous` (`--uf-axioms-consistency`; never changes the answer); the lowering lists a program's instanced axioms in the program attribute `sea.axioms` (`kAxiomsAttr`), and sea-vc refuses an input `sea.axiom` assume not listed there, `lemma.axiom-forged`; likewise the lemmas whose obligation branch a lowering built in a program, `sea.lemma_obligations` (`kLemmaObligationsAttr`; a part `lemma.<L>`: L), and sea-vc refuses an input `sea.lemma` assert not listed there, and one with `sea.lemma_engine` / `sea.lemma_z3_params` but no `sea.lemma`, `lemma.obligation-forged` (the mark decides `assume.lemma-obligations`); sea-run evaluates `trigger` axioms at each application of their function; an axiom over a function `--link-override-uf` gave a body is first made the theorem requires R, ensures `!when | E` (obligation `R & when -> E`, in `sea.lemmas`, not in the axiom ledger; UninterpretedFunctions.md, section 9, "Override"); docs/design/Lemmas.md, "Axioms", docs/design/UninterpretedFunctions.md, section 9),
  `sea-instantiate-axioms{max-instances= max-size=}` (module pass: a `sea.apply @A(args)` of every axiom marked `trigger` after each application of its trigger function, `sea::triggerOf`, in a program block, one round; a trigger axiom's requires must be the constant true, `lemma.trigger-requires`, so a triggered apply, the plain op, lowers to its instance alone, no mark; refuses an application in another region, `uf-instantiate.region`, and a call reaching one, `uf-instantiate.call`; `uf.instances:` lines, untuned tripwires `uf.instances-large` / `uf.instance-size-large`; sea-vc `--uf-instantiate=unary` (default) runs sea-inline-calls (keeping only the calls of a `sea.uf_overridden` definition that is a trigger function, applications of its axioms, inlined after sea-lower-lemmas; other linked bodies are inlined first, their trigger applications instantiated; a kept body that applies another such trigger function: `uf-instantiate.call`; in the pass, a call of a `sea.uf_overridden` definition that is no trigger function is a macro call) then it, before sea-lower-lemmas; docs/design/UninterpretedFunctions.md, "As implemented (triggers)"),
  `sea-split-lemmas` (module pass, sea-opt only, in LowerLemmas.cpp; axioms have no part: the manifest's `axioms`, role `axiom`, `split-lemmas.axiom`: `which=main` the programs, each application of a theorem `assert requires; assume ensures`, `sea.lemmas` = the lemmas a program applies, no obligation branch, theorems erased, axioms and their applications kept for the part's run to instantiate and lower as the module's run does; a theorem over an uninterpreted function (a `sea.uf` call, a math op without an exact encoding, whatever `--fp-math`) is `lemma.uf`; `which=lemma.<L>` L's obligation as the one program `@lemma.<L>` (sites from 0, no selector, `sea.lemmas` = L and the lemmas it applies) with the module attributes and only the macros it reaches; `which=list manifest=<file>` the JSON manifest (format `sea-split-lemmas`, version 1: per part role, lemma, program, engine from the lemma's `engine` attribute when present, `z3_params`, `rests_on` = lemmas applied directly; main also per program); exact (the lowering's branches are separate executions; axiom instances are local to the program's branch); a part as text needs `--mlir-print-debuginfo` or `--emit-bytecode`, `split-lemmas.no-debuginfo`; refusals `split-lemmas.option` / `unknown-lemma` / `lowered` / `manifest-out` / `top-level-op` / `name-clash`; sea-vc's `assume.lemma-obligations` counts the named lemmas with no assert left; docs/design/LemmaJobs.md),
  `sea-link{files=a.mlir,b.mlir}` (module pass: the `sea.func` ops of side files into the module, `include/sea/Transforms/Link.h`, `linkFile` / `linkFiles`; a side file holds `sea.func` ops only, `link.side-op`; a symbol defined twice, `link.symbol-clash`; a side file's module attribute other than the module's (same name and value), `link.module-attr-mismatch`, none carried; a definition replaces a body-less declaration of its signature, `link.signature-mismatch`, and a `sea.uf` declaration only with `override-uf=true` / `--link-override-uf` (`link.uf-defined`, warning `link.uf-overridden`; the definition is marked `sea.uf_overridden`, and an axiom over it is a claim about the body, which sea-lower-lemmas proves as a theorem: `sea::proveOverriddenAxioms`, warning `link.uf-axiom-proved`, error `link.uf-axiom-mixed` when it also mentions an uninterpreted function, sea-split-lemmas refuses it, `split-lemmas.axiom-overridden`); `sea-vc` / `sea-run --link=<file>`; the input is parsed unverified and the merged module is verified once by `linkFiles`; docs/design/PureFunctions.md),
  `sea-summarize-loops` (a `sea.loop` with a summary, `inv` / `post j` regions, -> its obligations, asserts named `sea.summary.init` / `.step` / `.exit`, and one iteration from a fresh state at context `[*]` (`nd.<site>.s`); first in `sea-vc --lower --summarize-loops`, before the loops file and sea-inline-loops; a confirmed sat is unconfirmed for the original, `summary-cex:`, exit 10; refusals `summarize.<why>` keep the loop; without the flag summaries are ignored; `strip-markers=true manifest=<file>`: a plain obligation program (no `sea.summarized`, no `[*]`) and a JSON manifest of the roles of asserts and sites, for clients that run sea-vc themselves; `generate=inv|inv-post`: each loop without a summary gets an inv (posts) calling a private body-less sea.func declaration `@<program>.loop.<head>.inv` / `.post.<j>` over its integer and float components, defined by a `--link` side file (`call.undefined` / `interp.call-undefined` when left undefined; `summarize.generate-no-head` without block ids); `<head>` the loop's name, a `sea.loop_name` on its head's terminator (stable across added blocks; `summarize.loop-name` / `-loop-name-clash`) or else the head id, also in every rule option; `side-prefix=<program>=<prefix>` puts `<prefix>` for `<program>` in the declarations' names (a mutant reuses the side file; `summarize.side-prefix`); `footprint=<h>,...` / `distinct=<h>,...` / `effect=<h>|<h1>+<h2>,...` / `effect-mask=<h>,...` / `pair=<h>|<h1>+<h2>,...` / `instrument-only=true`: the loop write rules on named loops, `include/sea/Transforms/LoopRules.h`, asserts `sea.loop.within` / `sea.loop.distinct` / `sea.loop.value` / `.tile` / `.count` / `.rank` / `.nowrap` / `.mask` / `.gap` (a shadow written memory: pointer-indexed bytes, keys without wrap; a program's own `--check-inb` in `rests_on` only when it accesses a data memory) in the body, declarations `@<program>.loop.<head>.fp.lo` / `.fp.len` / `.effect.value` / `.effect.count.<j>` / `.rank`, effect: the written memory after the loop a `sea.box.set` over the initial memory (updates: memsets of any length and integer stores, exits that write nothing; derivations `utils/derive-loop-effect.py`; `effect-mask=<h>`: tiles with gaps, declarations `.effect.mask` / `.effect.gap`, the box.set's body `value` on masked offsets and `gap` elsewhere), pair (one loop): the pair program `@<program>.pair.<head>` (two copies of the body from fresh states of growing rank, asserts `sea.pair.disjoint`, the other asserts assumed, earlier loops summarized; manifest `kind: pair`, `rests_on` the iteration program), with instrument-only the write-once claim `sea.loop.once` (a shadow memory in the loop state); pair of two loops `pair=<h1>+<h2>`: `@<program>.pair.<h1>.<h2>` (A = L1's body, whose exits go to B too, B = L2's body; refusals `summarize.pair-chain` / `-operands`), the write-once claim through both loops; effect over two loops `effect=<h1>+<h2>`: interleaved tiles, per loop `.tile.lo` / `.tile.len` / `.rank` / `.trips.0`, asserts `sea.loop.rank.init` / `.rank.step` / `.adjacent` / `.trips`, the memory after L2 one `sea.box.set` (derivations `utils/derive-loop-effect2.py`; refusals `summarize.effect-loops-chain` / `-base` / `-inputs` / `-count`), refusals are errors, manifest version 2, docs/design/LoopWriteRules.md; oracles `sea-summarize-loops-test`, `sea-loop-effect-test` (the effect's box.set is the loop's exit memory), `sea-loop-pair-test` (the pair program fails exactly on pairs of iterations that write a common byte), `sea-loop-pair2-test` (the same for an iteration of each of two loops), `sea-loop-effect2-test` (the box.set after two loops is their memory); docs/design/PureLoops.md),
  `sea-lift-loops` (the inverse: CFG loops, the WTO components of a program in sea form after sea-lower-seaimp + sea-lcssa, -> sea.loop, outermost first; state = the head's arguments (trivial ones dropped first: every incoming value one v or the argument itself), `ins` = the values used from outside, constants cloned in; a refused loop stays a CFG loop with its whole nest, warning `lift.<reason>` per loop; standalone, sea-vc does not lift; oracle `sea-lift-loops-test`; docs/design/PureLoops.md),
  `sea::loopWrites` (`include/sea/Transforms/LoopWrites.h`: the memory a `sea.loop` body writes, the updates of its chain, each update's `ins` base, offset and length; refusals `summarize.write-memories` / `-memory-kind` / `-op` / `-base`, postcondition `loop-writes.postcondition`; reads only; test pass `sea-test-loop-writes`, `loop-writes.*` lines on stderr; docs/design/LoopWriteRules.md, section 3),
  `sea-stamp-block-ids` (position ids on every block of a program without any, sea.loop bodies included, in the block order sea-inline-loops gives: loop names for `generate=`, the same heads as the loops file; docs/design/PureLoops.md, "Loop names"),
  `sea-lcssa` (loop-closed SSA over the WTO: an SSA value used outside a component that defines it goes through block arguments of the exit blocks, joins by on-demand SSA reconstruction; Mem-SSA memory versions alike; seaimp ops are ordinary ops; unit test `sea-lcssa-test`; docs/design/Unroll.md),
  `sea-unroll{bound=k at=<head>=<k>,...}` (per-loop bounds by head id; reducible loops in LCSSA form, at the seaimp level, before sea-lower-seaimp, whose Mem2Reg builds the joins of variables on the loop-free result -> copies per (block, context), `Wto::edge` rule, a feedback edge at k -> a cut block `sea.unreachable {sea.unroll_cut}`; copied sites and blocks get the context; `sea-vc --lower --unroll=k` runs sea-lcssa and sea-unroll first; `sea-unroll-cut-query`: the cut query of an unrolled program, run as a sea-vc job of its own by `sea-vc --unroll-check-cuts` in rounds until every reachable cut is reported, `tools/sea-vc/CutCheck.h`; the loops file: `sea-dump-loops` above, also `sea-vc --unroll-loops-out`, read by `sea-vc --unroll-bounds`, `include/sea/Transforms/UnrollLoops.h`, docs/reference/loops-file.md; docs/design/Unroll.md),
  `sea-drop-fresh-memhavoc` (memhavoc of an object nothing wrote or read
  since its allocation is a no-op: removed; others stay), `sea-guard-null-memhavoc`
  (a memhavoc whose pointer may be null runs only when it is not: the open
  decision memhavoc(null) = no-op, `--memhavoc-null`), `sea-ptr-int-idiom`
  (a pointer-or-null select written through integers, `from_int(select(c,
  0, to_int(p)))` / `from_int(sext(b : i1) & to_int(p))` -> a pointer
  select with p's object: the assumption ptrint-provenance; off by
  default, `sea-vc --ptr-int-idiom`; docs/design/PtrSort.md); all run before placement
  in the lowering of abstract programs. `Passes.cpp`: registration and
  the VC lowering order (what `sea-vc --lower` runs; upstream `sccp`
  first, to fold values computed from constants; upstream `cse` after it
  and `sea-canonicalize` (upstream canonicalize inside a
  `BlockOrderScope`, `include/sea/Dialect/Sea/BlockOrder.h`: the load
  folds' no-clobber guard asks reachability through a cached topological
  order of a loop-free region, not a walk of every block above the load;
  unit test `sea-block-order-test`) + `cse` before the final
  `sea-split-critical-edges`,
  off with `sea-vc --lower-opt=false` / `sea-vc-lower{opt=false}`). Each pass states its
  contract at the top of its file and checks its postcondition
  (`<pass>.postcondition` = a bug in the pass)
- `tools/sea-opt` (mlir-opt driver), `tools/sea-run` (interpreter CLI),
  `tools/sea-vc` (VC + solve + replay), `tools/sea-expr-eval` (evaluate
  terms through Expr; not installed; built into `bin/` because tools outside the
  repository run it), `tools/sea-reduce` (mlir-reduce
  with the sea dialect: test-case reduction, `docs/Reducer.md`; its
  patterns and passes `sea-reduce-apply` / `sea-reduce-cleanup` are in
  `lib/Reduce/`, the driver of interestingness tests is
  `utils/reduce-test.py`), `tools/sea-terms` (the arena term format's
  driver: reads `sea-vc --terms` or SMT-LIB, arena rewrite with a
  certificate log, writes terms / SMT-LIB or solves; installed with
  bin/sea-qfbv, bin/sea-arena-check, bin/sea-arena-certify, docs/Release.md
  "Certified workflow"; docs/design/ArenaFormat.md, "Tools")
- `unittests/` — plain-main C++ test drivers run by lit (built into `build/test-bin/`, not `bin/`: `sea-expr-rewriter-test`,
  `sea-seam-rules-test`, `sea-addr-range-test`: ARM, `include/sea/Expr/AddrRangeMap.hh`,
  `sea-store-map-test`: Store-Map, `include/sea/Expr/StoreMap.hh`, `sea-bv-rules-test`: the bit-vector / Boolean normalization rules, `include/sea/Expr/BvRules.hh`, `sea-log-test`: the log selection syntax and event text, `include/sea/Support/Log.h`, `sea-diag-test`: the diagnostics' text and jsonl forms and a record read back, `include/sea/Support/Diag.h`, `sea-timer-test`: the timers of the `*-time` keys, `include/sea/Support/Timer.h`, `sea-run-mode-test`: the retry table of sea-vc's runs, `tools/sea-vc/RunMode.h`, `sea-ack-options-test`: the rules between the Ackermann and narrowing options and the plan of a run (which of their features run, and why not), `tools/sea-vc/AckRules.h` / `AckPlan.h`, `sea-option-rules-test`: the rules between sea-vc's options, `tools/sea-vc/OptionRules.h`, `sea-narrow-step-test`: the steps of `--narrow-offsets` and `--ack-own` and the objects of the reads they share, `tools/sea-vc/NarrowStep.h` / `OwnStep.h` / `ReadObjects.h`, `sea-check-results-test`: which check results of a run count, and the results of `--narrow-check`, `tools/sea-vc/CheckResults.h`, `sea-stats-test`: stat lines and their BRUNCH_STAT form, `include/sea/Support/Stats.h`, and the ledger of named assumptions behind every `assume.*` line, `include/sea/Support/Assume.h`, `sea-solver-factory-test`: the solver factory, `include/sea/Expr/Smt/SolverFactory.h`, `sea-nary-marshal-test`: the argument counts the solver backends take, `include/sea/Expr/ExprArity.hh`, `sea-z3-divrem-test`: the bit-vector operators given to z3's bit-blaster, `SolverConfig::z3BlastNative`, `sea-inline-loops-test`: sea.loop in the interpreter vs its CFG form (an oracle; `--float=f32|f64`: float loop state too), `sea-inline-calls-test`: sea.call in the interpreter vs the inlined bodies (an oracle), `sea-summarize-loops-test`: a summarized sea.loop simulates the loop on sampled runs, `sea-loop-effect-test`: the effect's sea.box.set is the loop's exit memory on sampled runs whose obligations hold (an oracle), `sea-loop-pair-test`: the pair program fails exactly on the pairs of iterations of sampled runs that write a common byte (an oracle), `sea-loop-pair2-test`: the same for pairs of loops (an oracle), `sea-loop-effect2-test`: the box.set of an effect over two loops is the memory after them on sampled runs whose obligations hold (an oracle), `sea-lift-loops-test`: CFG loops vs their lifted and re-inlined forms (an oracle), `sea-promote-allocas-test`: programs vs their promoted forms in the interpreter, `--isolate` vs their isolated forms (an oracle), `sea-small-arith-test`: the small-integer fast paths of the rules' modular arithmetic against GMP, `include/sea/Expr/SmallArith.hh`, `sea-fp-math-test`: the declared error bound of the sea.fp math ops (steps, the bound check, function names), `include/sea/Dialect/Sea/FpMath.h` / `FpOps.h`, `sea-arena-test`: the arena rewriter's core, its certificate log and Expr import / export, `include/sea/Expr/Arena/`, docs/design/Arena.md; `utils/arena-check.py` is the log's forward checker (Python reference), `utils/arena-certify.py` the entry point of tools and tests (the Lean checker from `--lean-bin` or `SEA_ARENA_LEAN` only, never PATH, else arena-check.py; `--checker=both` differential; lit feature `arena-lean`), `utils/arena-obligations.py` the rule programs' proof obligations (z3; status table `lib/Expr/ArenaObligations.def`), `sea-arena-dag-test`: the DAG-aware policy, `include/sea/Expr/Arena/DagScheduler.hh`, `sea-ptr-erase-test`: pointer terms and their boundary erasures (flat, default arithmetic) in a term file, read by the oracle test/Expr/ptr-defs-check.test against PTR_DEFS, `sea-fuzz-map-test`: the fuzz program map, `include/sea/Interp/FuzzMap.h`, `sea-fuzz-trace-test`: the fuzz trace and guidance, `include/sea/Interp/FuzzTrace.h` / `FuzzGuidance.h`, `sea-fuzz-executor-test`: `fuzzWith` with test executors (honest, wrong, refusing) and the strategy ceiling, `include/sea/Interp/FuzzExecutor.h`; docs/design/FuzzGuidance.md, docs/guide/fuzz-executors.md). `sea-vc --seam`: SeaM, the object-aware rewriting of loads and
  stores in the VC (`include/sea/Expr/SeaMRules.hh`, `docs/design/SeaM.md`);
  `sea-vc --simplify` (default on under `--seam`, `--seam-simplify=0` off) runs the same rewriter with the rules of `BvRules.hh` (and the read of a constant array, row.const-array) over every VC term, side conditions and query included (valid over plain bit-vectors; also usable without `--seam`); `store-map` is an Expr operator the solvers do not know: memory values of the
  VC may hold it, and whatever goes to a solver or a model evaluation passes
  `SeaOpSem::solverTerm`, which expands it into stores; `--seam` also encodes memset / memmove / memhavoc as
  memory-valued terms (`mset` / `mcopy` / `mhavoc`, `include/sea/Expr/MemOps.hh`,
  `docs/design/SeaM-memops.md`) read through one range test each, and a
  byte-memory `sea.mem.fill` as `mfill` (docs/design/MemFill.md), a
  `sea.box.set` as `mgen` (docs/design/BoxSet.md), and
  skips `sea-expand-memset` (symbolic lengths exact); `solverTerm`
  removes them by their read equations only (semantics-only boundary)
- `test/` — lit + FileCheck; `utils/check-semantics.py` — z3 oracle
  (interpreter, Expr, expanded intrinsics, folders); `utils/query-diff.py`
  — the gate of a change that must not change queries: two sea-vc binaries
  over a corpus, each job identical / order / both-unsat (equisat only) /
  equiv-sat (z3) / DIFF / unknown (`--project-blocks`: up to renamed
  block guards; `--agent` says what each class proves);
  `utils/encoding-diff.py` — its complement: one sea-vc on two programs
  (two encodings of one job): identical / same-dag / equiv-parts / equiv /
  both-unsat / DIFF / unknown (`--agent`; both-unsat is not equivalence);
  `utils/output-diff.py` — the gate of a refactoring that must not change
  output: two builds of sea-vc / sea-run over a corpus x argument matrix,
  text and jsonl, timings masked, stat and BRUNCH_STAT keys compared,
  one job per program of a module of several; an exit status the tool
  does not document, or a crash, fails, also when both sides agree (the sets:
  `utils/exit_status.py`, shared with fuzz-vc.py and bench.py; the
  process groups of the runs: `utils/run_group.py`, shared with bench.py);
  `utils/bench.py` (`--agent`) — benchmarks: corpora, runs, and the suites
  in separate repositories (`just bench-connect`, `just bench-gate`,
  `docs/Benchmarks.md`); `utils/release-check.sh` (`just release-check`)
  — the release gate (docs/Release.md: what is installed, the version
  mechanism `include/sea/Support/Version.h` + `cmake/SeaVersion.cmake`)

## Semantics (decisions)

- Values are builtin signless `iN` bit-vectors. `i1` is a bv1; the VC
  encoding decides Bool vs `(_ BitVec 1)`.
- Float values (`f64`, `f32`, `f16`, `bf16`; docs/design/FloatingPoint.md) are
  the bits of their IEEE encoding: APInt in sea-run, a bit-vector of the
  width in the VC; moved by sea.const / nondet / select / block arguments,
  `sea.bitcast` to and from the integer of their width; the module
  attribute `sea.fp_env` fixes the engine choices. Struct leaves, seaimp
  variables (a read before a set is a float nondet), sea.func / sea.lemma
  arguments and bodies and box bodies take them, and so do sea.loop state /
  ins / results (sea-run and sea-inline-loops move them; sea-summarize-loops
  gives them fresh float values and passes them to generated and rule
  declarations; sea-lift-loops lifts loops carrying them); every pass is
  audited for them (the VC lowering and the passes outside it;
  docs/design/FloatingPoint.md, 7.1 item 8 and "As implemented (passes)");
  sea-link requires a side
  file's `sea.fp_env` to be the module's (`link.fp-env-mismatch`).
  `sea.fp.add` / `sub` / `mul` / `div` / `fma` / `cmp` / `class`,
  `sqrt` / `reciprocal` (every mode; sqrt exactly with APInt,
  `lib/Dialect/Sea/FpMath.cpp`; docs/design/FpMath.md), `log` / `rsqrt`
  (to nearest even only; log through LLVM libc's correctly rounded
  `log` / `logf`, vendored in `third_party/llvm-libc` by
  `utils/vendor-llvm-libc.py`, rsqrt exactly with APInt; sea-run only,
  sea-vc `vc.fp-op-unsupported`); these four and exp take a declared bound
  `ulp n` (a fixed function per (op, type, mode, n) within n steps,
  `fpMathFnName` / `checkFpBound` in FpOps.h; no fold; sea-run takes the
  reference, a row `fn.sea.fp.<op>.<type>.<mode>.ulp<n>@<x>=<v>` checked
  against the bound (`interp.fp-bound`), or a draw within it under
  `--missing=random` / the fuzzer, `fpMathDrawWithin`), the IEEE
  754-2019 `maximum` / `minimum` / `maximumnum` / `minimumnum`, the
  correctly rounded `sea.fp.exp` (`to_nearest_even` only, `llvm::exp`,
  i.e. LLVM libc; f16 / bf16 through f64; sea-vc refuses it and log,
  rsqrt and every op with `ulp`, `vc.fp-op-unsupported`, unless
  `--fp-math=uf`: an uninterpreted function per (op, type, mode, n),
  `fn.sea.fp.exp.<type>` / `fn.sea.fp.<op>.<type>.<mode>.ulp<n>`
  (`isFpMathUf`), lowered eagerly (include/sea/Expr/UfAckermann.hh), a sat
  replayed with the model's tables (run A) and with run B, the model's
  value where the op's bound allows it else the reference, `uf-cex:`;
  axioms about them: `sea.lemma ... axiom`, instances as local assumes;
  docs/design/UninterpretedFunctions.md, FpMath.md 7.3) and the
  conversions `sea.fp.convert` / `from_si` / `from_ui` / `to_si` / `to_ui`
  are computed in sea-run and the folders with APFloat
  (`lib/Dialect/Sea/FpSemantics.cpp`); every NaN result is canonical;
  float to int saturates (NaN to 0), and without `saturating` sea-run warns
  `interp.fp-to-int-saturated`; runs count `assume.fp-nan-bits` /
  `assume.fp-to-int-in-range` uses. sea-vc encodes the arithmetic and
  conversions with z3's FP theory (Expr `FpOp` nodes,
  `include/sea/Expr/ExprOpFp.hh`; every float result
  `ite(isNaN r, canonical NaN, to_ieee_bv r)`, values stay bit-vectors) and
  the compares, classes and max / min over bits (every solver); Bitwuzla encodes the FP terms
  too for f64, f32 and f16 (`FP_TO_BITS` as fresh bits with the asserted side
  constraint `to_fp(b) = r`, `bz_fp_bits`, `MarshalBitwuzla.hh`; bf16 is
  refused there, `vc.fp-solver`, Bitwuzla needs `--fpexp`); Yices, the
  arena and `--terms` refuse FP terms (`vc.fp-solver`), as does a
  `--z3-logic` without FP (`vc.fp-logic`); `--seam` / `--simplify` keep
  them opaque (no rule for an FP node, an atom to the rules), and
  `--check-inb` runs a part with FP terms with z3 when Yices is the
  parts' default (`fp-parts=` on `check-inb.solver:`); the VC
  lines `assume.fp-nan-bits: vc ops=<n>` / `assume.fp-to-int-in-range: vc
  ops=<n>`. A z3 model value or simplification with an FP subterm is never
  read back (`z3HasFpTerm`, `Z3.hh`): replay / --reach take it as a
  don't-care, z3 simplification keeps the term (`lambda.simplify.fp-kept`);
  a Bitwuzla model completes fresh bits whose constraint the check never
  saw by the bits of their operand's value (`bitwuzla_model_impl::complete`:
  a model extension, the bits satisfy `to_fp(b) = r`, a NaN's read only
  under the canonical-NaN ite), so their values are compared, as z3's.
- Addresses are pointers in the VC: the Expr sort `ptr(w)`, with explicit
  constructors (PTR_INDEX, PTR_FROM_BITS, PTR_FROM_INT) and observations
  (ADDR, PTR_TO_INT, PTR_TO_BITS, PTR_DIFF, PTR_EQ), erased to `bv(w)` at
  the solver boundary (`SeaOpSem::solverTerm`); every VC but
  `--mem=lambda`. Two pointer modes (`sea-vc --ptr-mode`, default auto):
  opaque refuses int-to-ptr, address admits it as PTR_FROM_INT (no
  provenance). Read `docs/design/PtrSort.md`.
- Every op is total, SMT-LIB bit-vector semantics (`bvudiv x 0 = ~0`,
  `bvurem x 0 = x`, shifts by >= width give 0 / sign fill). No poison/undef.
- `sea.nondet "<callee>" [<site>]`: the site is the stable name of the
  value (VC constant, model lookup on replay); unique per program. Site
  ops may carry a context, `[7] ctx [3, 0]` (an unrolled copy; VC name
  `nd.7.3.0`, `sea::siteKey`); (site, context) is unique; the interpreter
  tracks contexts in loops by the WTO and looks values up by (site,
  context) (inputs `7=v` in every context, `7@[3,0]=v` in one; Unroll.md);
  the entry `*` (`ctx [*]`, `nd.7.s`) is the summary context of a
  summarized loop, which no execution produces (PureLoops.md, D6).
- Program forms needed by a consumer (loop-free, single assert, no critical
  edges) are established by passes and checked by verifier passes; the VC
  generator refuses input not in its form. Every program change is a pass.
- VC (sea-vc) input is BMC form: loop-free, one sea.halt, one sea.assert
  right before it, no critical edges, distinct cond_br targets. i1 is a bv1
  in the VC; `SeaOpSem::toBool/fromBool` are the only places that decide it.
- Print ops (`sea.print`, `sea.print.mem`, scopes; docs/design/Print.md)
  show counterexample values and change nothing: the VC encodes no term
  for them (the query is byte-identical without them). Weak prints name
  values (`nd.<site>`, NameLoc names) and keep nothing alive; strong ones
  have SSA operands, and a pass that rewrites values must handle them as
  users.
- Counterexamples come from the interpreter: a sat model is replayed, and
  every computed value is checked against the model (sea-vc exit 2 = VC and
  interpreter disagree = a bug).
- Structs (`!sea.struct<...>`) are register-only aggregates (LLVM's
  first-class structs and arrays); no undef: `sea.struct.nondet` is the
  explicit nondet initialization (one bit-vector of the integer, float and
  address leaves, low bits first; pointer leaves null). The VC needs them scalarized.
- Memory: read `docs/design/Memory.md` and `docs/design/Memory-Step2.md`.
  Mem-SSA chains (memory is a value); `inplace` on updates; the interpreter
  executes in place only; the VC uses the array encoding (load/store;
  constant-length memset/memmove/memhavoc as store chains; `sea.mem.fill`
  (constant data) expanded into cell stores by a pass (under `--seam` a
  byte-memory fill is the `mfill` term); a symbolic
  memset length is expanded by a pass with an explicit bound; other
  symbolic lengths are errors). The memory type names its layout
  (`!sea.mem<I, iC[, aligned|unaligned]>`): exact (default) = one cell per
  index unit (pointer-indexed: i8; address-indexed: the unit); aligned =
  k-byte words at offsets 0 mod k; unaligned = k-byte words anywhere, sound
  only if accesses match (sea-run: an overlapping access is an error in any
  order; sea-vc: independent cells, `vc.unaligned-layout`); keyed = a cell
  of any width at every byte address, independent cells (more storage than
  the bytes: metadata memories, the fat-pointer companions). Offsets and
  lengths are in index units (bytes); memset's value is one unit (i8),
  repeated per word. The interpreter runs all three and checks alignment /
  matching accesses; the VC keys a word cell by its first byte and expands
  a constant-length range op in whole cells (`vc.mem-op-partial-word`
  otherwise); sea-expand-memset refuses a symbolic-length memset /
  memmove on a word layout (`memset.word-layout`). `align` on load /
  store / memset / memmove
  (`src_align`) is LLVM's promise in bytes: no value depends on it, the
  interpreter warns `interp.align-promise` when it is broken (also when the
  object is less aligned), passes may drop it.
  Object metadata (fat pointers / shadow memory; lowered before placement
  by sea-lower-tracking and sea-lower-fat-pointers): `sea.ptr.base`, `sea.ptr.dereferenceable`;
  modification tracking belongs to the memory value (contents + set of
  objects written by `tracked` updates): `sea.mem.is_modified`,
  `sea.mem.reset_modified`.
  Abstract programs (`!sea.ptr`) run in the interpreter with
  exact bounds; the VC needs them placed first (`sea-place-static`,
  `sea-vc --place`).

## Rules

- Commits: Conventional Commits, header <= 72 (`.commitlintrc.yml`); `just lint` before committing; `just attest` posts `sea-mlir/check-sea` and `sea-mlir/bench-vcc` (the bench gate: smoke + quick of every connected suite; the name is historical) as commit statuses on a clean HEAD (docs/agents/gates.md).

- Publish curated branches with `just publish <branch> --strict`; install the public-remote guard with `just install-hooks` (docs/agents/gates.md).

- Keep source and documentation free of personal paths and unpublished review or study references; run `python3 utils/privacy-check.py` before committing.

- Guiding principle: conditional soundness (Conway, Dams, Namjoshi,
  Barrett, SAS 2008). Encodings and rewrites may rely on named
  assumptions (the pointer premises of SeaM: A-SEP, A-NULL, A-NOWRAP,
  all implied by A-INB, every access stays in its object), reported in the
  output. An assumption is discharged by a separate check (a bounds-check
  instrumented job), never inside the same run by an encoding without it.
  If the discharging check is missing, build that check; do not try to
  verify without the assumption.
- Unsupported input is an error, never silently skipped or approximated.
- Every unimplemented, incomplete or approximate path is visible: report it
  with `sea::diag::warn(kind, ...)` (yellow, once per kind, repeats
  summarized at exit, `--log=warn.<kind>:2` shows each) or `sea::diag::error`
  (red) and stop (`include/sea/Support/Diag.h`). Tools call
  `diag::printSummary()` at exit. Kinds are short stable tags
  (`vc.mem-op-symbolic-length`); tests match them.
- z3 `sat` on a validation query means the validation failed, not that z3
  is incomplete.
- Tests: read `test/README.md`. Oracles (listed there, marked `ORACLE`)
  are protected: never weaken one to make it pass; changing what it
  accepts needs maintainer sign-off. All other tests are disposable: recreate,
  disable (`REQUIRES: disabled-test`) or kill one that blocks a refactor,
  and name it in the commit message. Write tests that pin only the
  property they test.
- Derive semantics questions with z3 before coding them.
- After fixing a soundness bug, look for the same pattern elsewhere.
- New op: add it to `Semantics.cpp`, to `utils/check-semantics.py`, and to
  roundtrip and interpreter tests in the same change (not seaimp ops: they
  mean their lowering, docs/design/SeaImp.md). A pure value op gets
  a folder through `evalPureOp` (`foldByEval`, SeaOps.cpp), never its own
  arithmetic; an op with nsw / nuw folds only constants that keep its promise (`brokenWrapPromise`) and identities that never wrap. Identity folders (`x & 0`, `icmp eq x, x`, `(x ^ k) ^ k`, `addr.cmp` of one address or two constant ones) take their value from `evalPureOp` with the free operand set to 0, or return the operand; each is proved with z3 and checked by `check-semantics.py --fold`. `sea.segment` is in `evalPureOp` but has no folder on purpose (sccp would erase the object it names), and it is not in `check-semantics.py`: that oracle folds every case to a constant and checks bit-vector arithmetic against z3, while a segment's value is its `base` attribute (checked by `test/Interp/ptr/segment.mlir` and `test/VC/segment-replay.mlir`). `sea.shadow.key` has no folder either (a key is no integer constant, so sea.const cannot hold one): it is in check-semantics.py's NO_FOLD, and its placed form (a `sea.addr.from_int` base above the offset) is checked at widths 1..64.
- Tag conjectures in comments and notes as hypotheses; cite SeaHorn
  source (file:line, commit) when porting behavior from it.
- Tool output is line-oriented `key: value` text so agents can parse it.
- sea-vc / sea-run `--format=jsonl`: every stdout line one JSON object
  (`kind`, fields, `text` = the text line). Every stdout line goes through
  `sea::out::Emitter` (`include/sea/Support/Output.h`): build a `Record`
  for structured output, or write `key: value [k=v ...]` text to
  `lines()` (a `stat` record in jsonl); never `llvm::outs()` directly.
  Diagnostics (`sea::diag`) become `diag` records on stdout under jsonl
  (`diag::setFormat`, from `diag::formatOption` before the command line
  is parsed); a tool's own error goes through `diag::toolError`, the
  command line through `diag::parseCommandLine`.
  Keep `docs/agents/<tool>/output.md` and `<tool> --agent=output` in
  sync (sea-vc, sea-run); `utils/jsonl-check.py` checks text vs jsonl.
- Every tool has `--agent` (as in ctac): a terse plain-text guide (what,
  why use it, typical commands, output format, status codes); keep it in
  sync when flags or output change. Run `<tool> --agent` before using one.
  sea-vc's and sea-run's are routers with workflow topics
  (`tools/<tool>/AgentGuideText.h`, budgets in `test/Tools/agent-guide.test`
  and `test/Tools/sea-run-agent-guide.test`); their details live in
  `docs/agents/<tool>/<category>.md`.
- Every new code or test file gets the two-line SPDX header (copyright `2026 The sea-mlir Authors`, license
  `Apache-2.0 WITH LLVM-exception`; code: top, tests: end); `just spdx-fix` adds it, `just spdx` checks it
  (lit runs the check). Files that cannot carry a comment are listed in `REUSE.toml`.
