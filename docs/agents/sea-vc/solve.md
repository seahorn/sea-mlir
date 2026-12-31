# sea-vc: Solvers and limits

The details behind the `sea-vc --help` category `solve` and the workflow topics of `sea-vc --agent`, which point here. Sections: the reference text of the area, its commands with their notes, its output lines and jsonl records, and every option of the category with its full description (`--help` or the help page shows one line each). [sea-vc reference](index.md) lists the pages.

## Commands

```text
  sea-vc p.mlir                  # solve with z3, replay if sat
  sea-vc p.mlir --solver=yices   # same with Yices 2
  sea-vc p.mlir --solver=yices --yices-param=random-seed=7  # a Yices search
                                 #   parameter (seed variance of a timing);
                                 #   --yices-logic=QF_BV / --yices-config=
                                 #   key=value choose the context (default:
                                 #   Yices' general one). Printed as
                                 #   solver.yices-{param,logic,config} lines
  sea-vc p.mlir --solver=bitwuzla  # same with Bitwuzla (only if sea-mlir was
                                 #   built with -DBITWUZLA_ROOT=<install>;
                                 #   else an error)
  sea-vc p.mlir --lower --solver=arena  # experiment backend: each check's
                                 #   assertions rewritten by the arena (the
                                 #   pipeline of sea-terms --rewrite=dag),
                                 #   then z3 with the tactic postblast (z3's
                                 #   qfbv stage from the bit-blast on; a
                                 #   division or remainder goes to z3 as its
                                 #   internal operator, the zero divisor as
                                 #   an ite (many division queries are
                                 #   slower than with z3's simplify first));
                                 #   --z3-tactic=aig|bitblast|default|
                                 #   <tactic> replaces it. A query
                                 #   outside the Boolean / bit-vector layer
                                 #   (an array left: --ackermannize=off, a
                                 #   store the eager lowering keeps) is error
                                 #   vc.arena-unsupported, exit 1, never
                                 #   solved another way. Push / pop and
                                 #   repeated checks (--reach, --ack-relax-
                                 #   mode=incremental) solve each check's
                                 #   whole assertion set anew. Models are of
                                 #   the asserted query (atoms the rewrite
                                 #   removed: any value; dropped definitions:
                                 #   their terms' values) and replay as
                                 #   usual. --arena-effort=full|fast (full),
                                 #   --arena-drop-defs (off), --arena-log=
                                 #   <prefix> (certificate log per check, for
                                 #   utils/arena-certify.py of a source
                                 #   checkout). --timeout
                                 #   covers the bit-vector check, rewrite and
                                 #   solve (the rewrite is not interrupted);
                                 #   --reach-rlimit is z3's after the
                                 #   rewrite. The auxiliary checks
                                 #   use z3. docs/design/QfbvDriver.md
  sea-vc p.mlir --timeout=600 --mem-limit=16  # limits: the solver's check
                                 #   (wall clock, s; z3 timeout, Bitwuzla
                                 #   time-limit-per, Yices a watchdog that
                                 #   stops the search) and the process's
                                 #   memory (GB: RLIMIT_AS, z3
                                 #   memory_max_size, Bitwuzla memory-limit);
                                 #   either one gives result: unknown,
                                 #   status 3; z3 can stop seconds
                                 #   after the deadline (it polls the
                                 #   limit; limitations.md): an external
                                 #   timeout needs a margin
                                 #   --timeout does not bound VC generation
                                 #   (lowering, encoding, the SeaM rewrite);
                                 #   a run whose VC generation may not
                                 #   terminate (e.g. a SeaM rewrite blowup)
                                 #   is bounded by --mem-limit (an
                                 #   allocation failure gives result:
                                 #   unknown, mem-limit: hit) or an external
                                 #   `timeout`; --progress shows the phase
                                 #   it is stuck in
                                 #   --mem-limit is RLIMIT_AS (address
                                 #   space, not resident memory): set it
                                 #   above the expected resident size, with
                                 #   headroom; macOS refuses RLIMIT_AS:
                                 #   only the solvers' limits apply there
                                 #   (--mem-limit warns
                                 #   vc.mem-limit-unenforced)
  sea-vc p.mlir --z3-tactic=smtfd     # z3's default tactic for the solver
                                 #   of the verdict (not for the auxiliary
                                 #   checks; tactic.default_tactic, as
                                 #   SeaHorn's --horn-bmc-tactic; `sat` /
                                 #   `...sat)` also set sat.euf);
                                 #   --z3-param=key=value sets any global
                                 #   z3 parameter, for every solver. Prints
                                 #   solver.z3-tactic: <t> and one
                                 #   solver.z3-param: <key=value> per
                                 #   --z3-param. A sat is still
                                 #   replayed through the interpreter
  sea-vc p.mlir --lower --widen-memory=8 --seam --z3-tactic=sls-smt --timeout=60
                                 #   z3's stochastic local search (sat or
                                 #   unknown, never unsat: an unknown ends at
                                 #   the timeout, exit 3; always give
                                 #   --timeout). Try it when the default
                                 #   solve times out on a query that looks
                                 #   sat, or as a cross-check; on small bugs
                                 #   that CDCL finds in seconds it found
                                 #   none. A seed:
                                 #   --z3-tactic='(using-params sls-smt
                                 #   :random_seed 3)'
  sea-vc p.mlir --z3-logic=QF_BV  # z3's solver for that logic (ALL, or
                                 #   [QF_][A|AX][UF][BV][FP][LIA|..|NIRA]:
                                 #   QF_BV, QF_ABV, QF_UFBV, QF_AUFBV,
                                 #   QF_BVFP, ...), the
                                 #   solver of the verdict, the reach,
                                 #   --ack-relax and --split part solvers
                                 #   and the --check-inb parts (not the
                                 #   auxiliary checks); default: z3's
                                 #   default solver (logic probed). Prints
                                 #   solver.z3-logic: <logic>. A term of the
                                 #   query outside the logic (an array
                                 #   under QF_BV, a function symbol without
                                 #   UF, ...) is an error
                                 #   vc.z3-logic-mismatch (z3 would drop it:
                                 #   a wrong sat); sea.fp arithmetic or
                                 #   conversions without FP: vc.fp-logic
  sea-vc p.mlir --z3-aig-max-memory=16000   # z3's QF_BV tactic runs
                                 #   simplify, solve-eqs and aig after
                                 #   bit-blasting only while the process
                                 #   has allocated less than this many MB
                                 #   (tactic.qfbv.aig.max_memory; z3's
                                 #   default 300; earlier queries of the
                                 #   process count). The low default is
                                 #   deliberate: crossing it (warning
                                 #   smt.aig-limit-exceeded) is a signal
                                 #   to look at the encoding; raise it per
                                 #   job. Not with --z3-param=
                                 #   tactic.qfbv.aig.max_memory=
```

An option of a solver that the run does not start is ignored, with one
warning `vc.solver-option-ignored` that names the solver and the options:
`--z3-tactic`, `--z3-param` and `--z3-aig-max-memory` under `--solver=yices`
or `bitwuzla`, `--yices-*` under another solver than Yices. `--z3-param` and
`--z3-aig-max-memory` do act, and give no warning, when a check runs z3
beside the solver (`--split-check`, `--words-check`, `--eq-audit`). The
verdict and the exit status do not change. (`--z3-logic` and the options of
the arena backend are errors without their solver.)

## Output lines

The lines of this area; what each means is in [Output formats and exit codes](../../reference/output-formats.md):

- [`link`](../../reference/output-formats.md#text)
- [`smt.z3-max-memory-mb`](../../reference/output-formats.md#text)
- [`solve-timeout`](../../reference/output-formats.md#text)
- [`mem-limit`](../../reference/output-formats.md#text)
- [`mem-limit-phase`](../../reference/output-formats.md#text)
- [`mem-limit-progress`](../../reference/output-formats.md#text)
- [`mem-limit-op`](../../reference/output-formats.md#text)
- [`mem-limit-fault`](../../reference/output-formats.md#text)
- [`mem-limit-solver`](../../reference/output-formats.md#text)
- [`arena.config`](../../reference/output-formats.md#text)
- [`arena.checks`](../../reference/output-formats.md#text)
- [`arena.rewrite-time`](../../reference/output-formats.md#text)
- [`arena.solve-time`](../../reference/output-formats.md#text)
- [`arena.nodes-before`](../../reference/output-formats.md#text)
- [`arena.nodes-after`](../../reference/output-formats.md#text)
- [`arena.rewrite`](../../reference/output-formats.md#text)
- [`fp.env`](../../reference/output-formats.md#text) (a program with `sea.fp` ops: the environment the VC encodes; [floating-point diagnostics](../../reference/output-formats.md#floating-point))

## Options

The full descriptions; `sea-vc --help` (the main ones) or `sea-vc --help-page=<category>` shows one line each.

- `--program=<name>`: Program to check (default: the only one). The input holds sea.program, sea.func, sea.lemma and seaimp.proc ops only; any other top-level op is error `input.top-level-op`.
- `--link=<file>`: A side file of sea.func macros (docs/design/PureFunctions.md, section 4), linked into the input right after parsing, before the inlining and anything else; repeatable, in order. A side file holds sea.func ops only (error `link.side-op`); a symbol defined twice, in the input and a side file, in two side files or by one file given twice, is error `link.symbol-clash`, naming both positions; a side file states the module's `sea.fp_env` or none; with none it has no FP op (error `link.fp-env-mismatch`); any other module attribute of a side file is the module's, same name and value (error `link.module-attr-mismatch`, never carried into the module; the side module's name is not linked). The macros keep their side-file positions, so a report of an inlined macro (`assert-at:`) names the side file with `inlined-at=` the call. The merged module is verified once: a call may name a macro of any file, recursion across files is `call.recursive`, unused macros are verified too. A body-less `sea.func private @f(...) -> i1` (a declaration, e.g. made by `sea-summarize-loops{generate=}`) is replaced by a side file's definition of the same signature (`link.signature-mismatch` otherwise); a call of a declaration left undefined anywhere in the module (any program or macro, selected or not) is error `call.undefined`, right after the linking. Text or bytecode. Prints `link: files=<n> funcs=<m>` (on stderr under `--smt2` / `--terms`). The parts of `--check-inb` / `--split-asserts` and the cut query of `--unroll-check-cuts` run without it (their programs are inlined); a `--reach-witness` file's `replays on:` names the `--link` options.
- `--solver=<value>`: The solver of the verdict; z3 is the default and the supported one. The `sea.fp` arithmetic and conversions (FP terms) need z3 or Bitwuzla (Bitwuzla: f64, f32 and f16; an op with a bf16 operand or result is refused, `vc.fp-solver`, since Bitwuzla 0.11.1 takes bf16 only when built with `--fpexp`): Yices, the arena and `--terms` refuse them, `vc.fp-solver` (compares, classes, max / min and bitcasts need no FP term); `--seam` / `--simplify` keep them opaque ([floating point](../../design/FloatingPoint.md))
- `--x-solver-unbuilt=<solver>,...`: Test only: the check of lemma engines takes these solvers as not built, so a build with every solver tests `lemma.engine-unavailable` (docs/design/LemmaJobs.md)
    - `=z3`: z3 (default)
    - `=yices`: Yices 2
    - `=bitwuzla`: Bitwuzla (if built with BITWUZLA\_ROOT)
    - `=arena`: the arena rewriter in front of z3, an experiment backend (each check rewritten as sea-terms --rewrite=dag, then z3; [The arena backend](../../design/QfbvDriver.md#the-arena-backend))
- `--arena-effort=<string>`: With --solver=arena: the rewrite's effort, full (solve-eqs to its fixpoint, checked by a whole-cone size phase; default) or fast (at most 32 phases, no whole-cone check), as sea-terms --rewrite-effort
- `--arena-drop-defs`: With `--solver=arena`: drop-def as the rewrite's final phase (definitions x = t whose atom has no other use are removed; a model gives each dropped atom the value of its definition); default off
- `--arena-log=<prefix>`: With --solver=arena: write the certificate log of each rewrite, \<prefix\>.log, .rules.json, .in.terms, .out.terms (check k \> 1 of the run: \<prefix\>.\<k\>.\*), for sea-arena-certify (installed; utils/arena-certify.py in a source checkout)
- `--timeout=<seconds>`: Wall-clock limit of the solver's check in seconds (0: none; with --ack-relax, of the whole loop of rounds); VC generation (lowering, encoding, the SeaM rewrite) is not covered; on expiry `result: unknown`, `solve-timeout: true` and warning `vc.solve-timeout`
- `--mem-limit=<GB>`: Memory limit in GB (0: none): `RLIMIT_AS` of the process, z3's memory\_max\_size, Bitwuzla's memory-limit; when hit, `result: unknown`, `mem-limit: hit` and where it was (`mem-limit-phase:`, in encode also `mem-limit-progress:`, `mem-limit-op:`; `mem-limit-fault:` when it was a fault at the limit (a SIGSEGV from the kernel with less than 1 MiB of address space left, or a write below 64 KiB with less than max(64 MiB, 5% of the limit) left; untuned sizes; a real null-pointer bug near the limit is reported so, the line showing it); `mem-limit-solver: yices` when Yices ran out (its out-of-memory callback); GMP's abort is not caught; [Output formats](../../reference/output-formats.md)). macOS refuses `RLIMIT_AS`: the solvers' limits only (warning `vc.mem-limit-unenforced`)
- `--z3-param=<key=value>`: A global z3 parameter, key=value (repeatable, or comma separated), set before any z3 solver is made; a name or value z3 rejects is an error, kind `smt.z3-param`. Printed as `solver.z3-param` lines (`--solver=z3`)
- `--z3-logic=<logic>`: z3's solver for an SMT-LIB logic: `ALL`, or `[QF_][A|AX][UF][BV][FP][LIA|LRA|LIRA|NIA|NRA|NIRA]` (e.g. `QF_BV`, `QF_ABV`, `QF_UFBV`, `QF_AUFBV`, `QF_BVFP`); other names, difference logic included, are refused. For the solver of the verdict, the reach, `--ack-relax` and `--split` part solvers, and the `--check-inb` parts (each gets the option; the auxiliary checks keep z3's default). z3 solves the first check with the logic's tactic and a check after more assertions (`--ack-relax-mode=incremental`) with its incremental solver: `QF_BV` its incremental SAT solver, the others and the default its SMT core. z3 drops a term outside the logic and goes on, which can give a wrong `sat`, so every term given to the solver is checked first: an array term without `A`, a function symbol without `UF`, a quantifier under `QF_`, an Int / Real or nonlinear term outside the arithmetic part is an error, kind `vc.z3-logic-mismatch` (not with `--smt2`, which prints the query without checking it). A program whose float ops need FP terms (the `sea.fp` arithmetic and conversions) under a logic without `FP` is refused before encoding, `vc.fp-logic`. Default: z3's default solver (the logic probed at the first check)
- `--z3-tactic=<string>`: z3's default tactic for the solver of the verdict (global parameter `tactic.default_tactic`, as SeaHorn's `--horn-bmc-tactic`; e.g. `smtfd`, `sat`, `sls-smt`: z3's stochastic local search, [Local search in the solver](../../reference/fuzzing.md#local-search-in-the-solver)); a tactic ending in `sat)` or `sat` also sets `sat.euf=true`, as SeaHorn. The auxiliary checks keep z3's own. Default: z3's own. With `--solver=arena`: the tactic of the solve after the rewrite: `postblast` (the default: z3's qfbv stage from the bit-blast on, without its preamble), `aig`, `bitblast`, `default` (z3's own) or a tactic expression. A tactic z3 cannot parse or does not know is an error, kind `vc.z3-tactic`; any other error z3 reports ends the run with kind `smt.z3-internal` and a non-zero exit; a z3 memory-out is `unknown` (exit 3)
- `--z3-aig-max-memory=<MB>`: z3's global parameter `tactic.qfbv.aig.max_memory`: its QF\_BV tactic runs the steps after bit-blasting (simplify, solve-eqs, aig) only while the process has allocated fewer than this many MB (the whole process: earlier queries count). The low default is deliberate: crossing it (warning `smt.aig-limit-exceeded`) is a sign that the query grew, so look at the encoding first; raise it per job ([Slow VCs](../slow-vc.md)). Giving it with `--z3-param=tactic.qfbv.aig.max_memory=` is an error, kind `smt.z3-param`. Default: z3's (300)
- `--yices-param=<key=value>`: With `--solver=yices`: a search parameter of every Yices check, key=value (repeatable, or comma separated; `yices_set_param`, e.g. `random-seed=7`). Yices times vary widely with the seed, so compare medians over several seeds. Printed as `solver.yices-param` lines. Default: Yices' own
- `--yices-config=<key=value>`: With --solver=yices: a context configuration key of every Yices context, key=value (repeatable, or comma separated; yices\_set\_config, e.g. solver-type, mode, array-solver). default: Yices' general context (all theories, push-pop)
- `--yices-logic=<string>`: With --solver=yices: configure every Yices context for this SMT-LIB logic first (yices\_default\_config\_for\_logic, e.g. QF\_BV: the bit-vector solver without the egraph; a query outside the logic is an error). default: none (Yices' general context)
- `--z3-plant-divrem`: Testing only: with `--solver=arena`, act as if z3 refused its internal division operators (error `vc.z3-divrem`)
- `--z3-plant-error`: Testing only: make an invalid z3 API call when every z3 solver is made (the first exits), as a z3 error of sea-vc's own would
- `--mem-limit-plant=<n>`: Testing only: before encode op \<n\> (1, 2, ... in encoding order; 0: off), end the run as an allocation failing under --mem-limit would
- `--mem-limit-plant-llvm`: Testing only: with --mem-limit-plant, fail through LLVM's out-of-memory path (llvm::report\_bad\_alloc\_error, as an LLVM container's failed allocation does) instead of operator new's
- `--mem-limit-plant-phase=<name>`: Testing only: as phase \<name\> starts (a `vc.phase` name, or `check-inb` / `split-asserts`: the job's own work), end the run as an allocation failing under --mem-limit would
- `--mem-limit-plant-fault`: Testing only: the planted failure is a write through a null pointer after the address space is used up, as a `malloc` that fails where its caller does not check: the memory limit, with `mem-limit-fault: SIGSEGV`
- `--mem-limit-plant-fault-left=<MiB>`: Testing only: with --mem-limit-plant-fault, leave this much address space (default 0), for the rule of a write near null with little address space left
- `--mem-limit-plant-yices`: Testing only: the planted failure is a Yices allocation (32 MiB) after the address space is used up: Yices's out-of-memory callback, `mem-limit-solver: yices` (needs a build with Yices)
- `--mem-limit-plant-crash`: Testing only: the planted failure is a write through a null pointer with address space left: a crash, with LLVM's crash report and no `mem-limit:` lines
- `--mem-limit-plant-hit-fault`: Testing only: needs --mem-limit-plant-yices; the report of a --mem-limit hit faults (a write through a null pointer) after its `mem-limit-phase:` line, as a handler on a stack that cannot grow does once the address space is used up: the report goes on after it, every line once, with `mem-limit-fault: SIGSEGV`, exit 3
