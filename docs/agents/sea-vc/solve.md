# sea-vc: Solvers and limits

The details behind the `sea-vc --help` category `solve` and the workflow topics of `sea-vc --agent`, which point here. Sections: the reference text of the area, its commands with their notes, its output lines and jsonl records, and every option of the category with its full description (`--help` shows one line each). [sea-vc reference](index.md) lists the pages.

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
                                 #   qfbv stage after the bit-blast; simplify
                                 #   first with a division or remainder);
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
                                 #   utils/arena-certify.py). --timeout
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
                                 #   status 3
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
                                 #   [QF_][A|AX][UF][BV][LIA|..|NIRA]: QF_BV,
                                 #   QF_ABV, QF_UFBV, QF_AUFBV, ...), the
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
                                 #   a wrong sat)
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

## Output lines

```text
  smt.z3-max-memory-mb: <n> aig-max-memory=<m>
                                  (z3: after the check of the verdict, z3's
                                  peak allocation in this process (MB,
                                  statistic `max memory`) and the limit of
                                  its QF_BV tactic's steps after
                                  bit-blasting (--z3-aig-max-memory). When
                                  a check whose z3 tactic ran its SAT
                                  engine (as the QF_BV tactic does) sees
                                  the peak at or above the limit: warning
                                  smt.aig-limit-exceeded, the steps may
                                  have been skipped. A skip on a
                                  non-incremental check always warns (not
                                  noted: an incremental check that z3
                                  hands back to its tactic when the
                                  incremental solver gives up); a warning
                                  can be a false alarm (the peak came
                                  after the steps, or from an earlier
                                  query: the guard reads the allocation
                                  after bit-blasting, the peak bounds it).
                                  Check: --z3-param=verbose=10 prints no
                                  `(aig` line after `(bit-blast` when
                                  skipped)
  solve-timeout: true             (unknown because --timeout expired)
  mem-limit: hit                  (unknown because --mem-limit was hit
                                  (RLIMIT_AS: address space, not resident
                                  memory, so it can hit before the resident
                                  size reaches the limit):
                                  z3's memory-out; an allocation that
                                  fails (operator new: the VC, Bitwuzla's
                                  C++; LLVM containers: llvm bad-alloc
                                  handler) prints result: unknown and this line
                                  and exits 3; Bitwuzla: an unknown within
                                  the time under --mem-limit. Not detected:
                                  Yices exits on its own out-of-memory
                                  (status 16, "Out of memory"), and GMP
                                  aborts)
  mem-limit-phase: <phase> [run=<n>]   (after mem-limit: hit: the phase
                                  running, the last vc.phase start; none:
                                  before the first phase; solve: the
                                  solver's own limit)
  mem-limit-progress: time= blocks= blocks-total= ops= ops-total=
      nodes-made= [rss-mb= vm-mb=] peak-rss-mb= [slowest-op=
      slowest-op-time= slowest-op-at=] [biggest-op= biggest-op-nodes=
      biggest-op-at=]             (a hit in encode, after a progress tick:
                                  the counters of the last tick, see
                                  slow.md, PROGRESS; up to --progress-interval old)
  mem-limit-op: <op> ops=<n> at=<where>   (a hit in encode: the op being
                                  encoded, n-th in encoding order; where:
                                  file:line:col, else the location name,
                                  else -; bytes other than printable
                                  ASCII, " \ and space shown as ?)
  arena.config: effort=full|fast drop-defs=0|1
                tactic=postblast|aig|bitblast|default|<expr>|none
  arena.checks: <n>               (--solver=arena, after the solve or the
  arena.rewrite-time: <s>          reach targets: sums over the run's arena
  arena.solve-time: <s>            checks; rewrite-time: import, rewrite,
  arena.nodes-before: <n>          export; solve-time: z3; nodes: the cones
  arena.nodes-after: <n>           at import and after the rewrite;
  arena.rewrite: rewrites= solve-eqs-fired= dropped= rewrite-timeouts=
                bv-check-time= (the check of the bit-vector layer, s)
                                  BRUNCH_STAT for checks, the times and
                                  the nodes)
```

## Options

The full descriptions; `sea-vc --help` shows one line each.

- `--program=<name>`: Program to check (default: the only one)
- `--solver=<value>`: Solver
    - `=z3`: z3 (default)
    - `=yices`: Yices 2
    - `=bitwuzla`: Bitwuzla (if built with BITWUZLA\_ROOT)
    - `=arena`: the arena rewriter in front of z3, an experiment backend (each check rewritten as sea-terms --rewrite=dag, then z3; docs/design/QfbvDriver.md)

    Details: the solver; z3 is the default and the supported one. `arena` is an experiment backend: the arena rewriter in front of z3 ([The arena backend](../../design/QfbvDriver.md#the-arena-backend))

- `--arena-effort=<string>`: With --solver=arena: the rewrite's effort, full (solve-eqs to its fixpoint, checked by a whole-cone size phase; default) or fast (at most 32 phases, no whole-cone check), as sea-terms --rewrite-effort
- `--arena-drop-defs`: With --solver=arena: drop-def as the rewrite's final phase (definitions x = t whose atom has no other use removed; a model gives x the value of t); default off

    Details: with `--solver=arena`: drop-def as the rewrite's final phase; a model gives each dropped atom the value of its definition (default off)

- `--arena-log=<prefix>`: With --solver=arena: write the certificate log of each rewrite, \<prefix\>.log, .rules.json, .in.terms, .out.terms (check k \> 1 of the run: \<prefix\>.\<k\>.\*), for utils/arena-certify.py
- `--timeout=<seconds>`: Wall-clock limit of the solver's check in seconds (0: none; with --ack-relax, of the whole loop of rounds); VC generation (lowering, encoding, the SeaM rewrite) is not covered; on expiry `result: unknown` and `solve-timeout: true`
- `--mem-limit=<GB>`: Memory limit in GB (0: none): RLIMIT\_AS of the process, z3's memory\_max\_size, Bitwuzla's memory-limit; when hit, `result: unknown` and `mem-limit: hit`. macOS refuses RLIMIT\_AS: the solvers' limits only (warning vc.mem-limit-unenforced)

    Details: address-space limit of the process (`RLIMIT_AS`); a hit prints where it was (`mem-limit-phase:`, in encode also `mem-limit-progress:`, `mem-limit-op:`; [Output formats](../../reference/output-formats.md))

- `--z3-param=<key=value>`: A global z3 parameter, key=value (repeatable, or comma separated), set before any z3 solver is made

    Details: a global z3 parameter (repeatable); a name or value z3 rejects is an error, kind `smt.z3-param`

- `--z3-logic=<logic>`: z3's solver for this logic (SMT-LIB: ALL, or \[QF\_\]\[A\|AX\]\[UF\]\[BV\]\[LIA\|LRA\|LIRA\|NIA\|NRA\|NIRA\]; e.g. QF\_BV, QF\_ABV, QF\_UFBV, QF\_AUFBV) for the solver of the verdict, the reach, --ack-relax and --split part solvers, and the --check-inb parts (each gets the option; not the auxiliary checks). z3 solves the first check with the logic's tactic and a check after more assertions (--ack-relax-mode=incremental) with its incremental solver: QF\_BV its incremental SAT solver, the others and the default its SMT core. A query outside the logic is an error (vc.z3-logic-mismatch: z3 would drop what it does not understand). default: z3's default solver (the logic probed at the first check)

    Details: z3's solver for an SMT-LIB logic, for the solver of the verdict and the reach, `--ack-relax` and `--split` part solvers, and for the `--check-inb` parts (each gets the option; the auxiliary checks keep z3's default): `ALL`, or `[QF_][A|AX][UF][BV][LIA|LRA|LIRA|NIA|NRA|NIRA]` (e.g. `QF_BV`, `QF_ABV`, `QF_UFBV`, `QF_AUFBV`); other names, difference logic included, are refused. z3 drops a term outside the logic and goes on, which can give a wrong `sat`, so every term given to the solver is checked first: an array term without `A`, a function symbol without `UF`, a quantifier under `QF_`, an Int / Real or nonlinear term outside the arithmetic part is an error, kind `vc.z3-logic-mismatch` (not with `--smt2`, which prints the query without checking it)

- `--z3-tactic=<string>`: z3's default tactic for the solver (global parameter tactic.default\_tactic, as SeaHorn's --horn-bmc-tactic; e.g. smtfd, sat; a tactic ending in `sat)` or `sat` also sets sat.euf=true, as SeaHorn). Applies to the solver of the verdict only, not to the auxiliary checks. default: z3's own. With --solver=arena: the tactic of the solve after the rewrite (postblast, the default: z3's qfbv stage after the bit-blast; aig; bitblast; default: z3's own; or a tactic expression)

    Details: z3's default tactic for the solver of the verdict (the auxiliary checks keep z3's own); `sls-smt` is z3's stochastic local search (see [Local search in the solver](../../reference/fuzzing.md#local-search-in-the-solver)); with `--solver=arena`, the tactic of the solve after the rewrite (`postblast`, the default: z3's qfbv stage from the bit-blast on; `aig`; `bitblast`; `default`: z3's own; or an expression); a tactic z3 cannot parse or does not know is an error, kind `vc.z3-tactic`. Any other error z3 reports ends the run with kind `smt.z3-internal` and a non-zero exit; a z3 memory-out is `unknown` (exit 3)

- `--z3-aig-max-memory=<MB>`: z3's global parameter tactic.qfbv.aig.max\_memory: its QF\_BV tactic runs the steps after bit-blasting (simplify, solve-eqs, aig) only while the process has allocated fewer than this many MB (the whole process: earlier queries count). The low default is deliberate: crossing it (warning smt.aig-limit-exceeded) points at a query that grew; raise it per job. Not with --z3-param=tactic.qfbv.aig.max\_memory=. default: z3's (300)

    Details: z3's `tactic.qfbv.aig.max_memory`: its QF_BV tactic runs `simplify; solve-eqs; aig` after bit-blasting only while the process has allocated less than this (z3's default 300 MB; the whole process, so earlier queries count). The low default is deliberate: crossing it is a sign that the query grew, so look at the encoding first; raise the limit per job. Crossing it is warning `smt.aig-limit-exceeded` ([Slow VCs](../slow-vc.md)). Giving it with `--z3-param=tactic.qfbv.aig.max_memory=` is an error, kind `smt.z3-param`

- `--yices-param=<key=value>`: With --solver=yices: a search parameter of every Yices check, key=value (repeatable, or comma separated; yices\_set\_param, e.g. random-seed=7 for seed variance). Printed as solver.yices-param lines. default: Yices' own

    Details: a Yices search parameter (repeatable), e.g. `random-seed=N`; Yices times vary widely with the seed, so compare medians over several seeds

- `--yices-config=<key=value>`: With --solver=yices: a context configuration key of every Yices context, key=value (repeatable, or comma separated; yices\_set\_config, e.g. solver-type, mode, array-solver). default: Yices' general context (all theories, push-pop)
- `--yices-logic=<string>`: With --solver=yices: configure every Yices context for this SMT-LIB logic first (yices\_default\_config\_for\_logic, e.g. QF\_BV: the bit-vector solver without the egraph; a query outside the logic is an error). default: none (Yices' general context)
- `--z3-plant-error`: Testing only: make an invalid z3 API call when every z3 solver is made (the first exits), as a z3 error of sea-vc's own would
- `--mem-limit-plant=<n>`: Testing only: before encode op \<n\> (1, 2, ... in encoding order; 0: off), end the run as an allocation failing under --mem-limit would
- `--mem-limit-plant-llvm`: Testing only: with --mem-limit-plant, fail through LLVM's out-of-memory path (llvm::report\_bad\_alloc\_error, as an LLVM container's failed allocation does) instead of operator new's
