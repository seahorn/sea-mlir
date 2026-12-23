# sea-vc: Discharge jobs and named assumptions

The details behind the `sea-vc --help` category `checks` and the workflow topics of `sea-vc --agent`, which point here. Sections: the reference text of the area, its commands with their notes, its output lines and jsonl records, and every option of the category with its full description (`--help` or the help page shows one line each). [sea-vc reference](index.md) lists the pages.

## Commands

```text
  sea-vc p.mlir --lower --check-align      # discharge jobs of trusted
  sea-vc p.mlir --lower --check-ptr-index  #   front-end facts: assert every
                                 #   `align` / every used GEP no-wrap
                                 #   promise, drop the program's asserts;
                                 #   unsat = they hold (one job at a time)
  sea-vc p.mlir --lower --check-shadow-start  # does any range op of a
                                 #   pointer-keyed shadow memory start
                                 #   before its object (buf - 1)? Asserts
                                 #   named sea.shadow.start, the
                                 #   program's asserts dropped; unsat =
                                 #   none does (within the bound)
  sea-vc p.mlir --check-inb --lower --seam --ackermannize=off
                                 # the A-INB discharge job (abstract
                                 #   program): a bounds check before
                                 #   every access, the program's asserts
                                 #   dropped, checks proved with
                                 #   constants removed, one part per
                                 #   check left (earlier checks assumed),
                                 #   each part a sea-vc run of its own;
                                 #   check-inb.part: per part,
                                 #   check-inb.parts: summary,
                                 #   check-inb.discharges: the premises
                                 #   an unsat discharges; unsat iff every
                                 #   part is unsat (docs/design/CheckInb.md)
                                 #   the parts' solver: Yices if built in
                                 #   (else z3), --solver= wins; z3 gets
                                 #   --ro-arrays=uf (check-inb.solver:);
                                 #   under the default Yices, parts with
                                 #   FP terms run with z3 (fp-parts=,
                                 #   solver=z3 on their part line)
                                 #   checks the range fold settles before
                                 #   the split have no part (check-inb.
                                 #   range-fold:, under=range-fold)
  sea-vc p.mlir --check-inb ... --check-inb-range-fold=check
                                 # the range fold's paranoid job: the
                                 #   parts check the job's folds (the
                                 #   bounds checks assumed); unsat:
                                 #   check-inb.discharges: range-fold
  sea-vc p.mlir --check-inb ... --ptr-meta-addr=check
                                 # the fat-pointer metadata also records
                                 #   its address; a bounds check through a
                                 #   pointer loaded from memory requires
                                 #   it (an integer store over a pointer
                                 #   leaves stale metadata: the check
                                 #   fails; it rests on ptr-int-copy-inb
                                 #   when integer loads copy pointer
                                 #   memory or a pointer write may cover
                                 #   part of another). Default off: the
                                 #   discharge rests on ptr-meta-intact
                                 #   (under=)
  sea-vc p.mlir --check-inb ... --vcgen-only --check-inb-dir=d
                                 # write d/part-<i>.mlir, d/parts.cfg
                                 #   (the expanded part options) and
                                 #   d/manifest.json (each part's argv,
                                 #   run in d), run none: result: none
  sea-vc p.mlir --lower --recover-asserts  # SeaHorn's one error block
                                 #   -> one assert per sassert site, at
                                 #   its location, before every other
                                 #   pass (vc.recover-asserts:)
  sea-vc p.mlir --lower --recover-asserts --split-asserts --split-asserts-log
                                 # lemma chains: one part per assert,
                                 #   the asserts before it on a path
                                 #   assumed, each a sea-vc run of its
                                 #   own; split-asserts.part: at=<loc>
                                 #   [inlined-at=<loc>,...] (an
                                 #   inlined assert's call sites,
                                 #   innermost caller first)
                                 #   [name=<n>] [conjunct=<i>/<n>]
                                 #   [ctx=[i,..]] (an --unroll copy)
                                 #   assumed=<n> result= time=; unsat
                                 #   iff every part is, sat if one is;
                                 #   folded=: an assert settled before
                                 #   the solver; a part's model lines
                                 #   (nondet: ... part=<i>) follow it
                                 #   (its at= is the failing assert)
  sea-vc p.mlir ... --split-asserts --split-asserts-only=<name>
                                 # check one assert: fields of its
                                 #   part line (name=, at=, inlined-at=,
                                 #   conjunct=, ctx=, part=); the others are
                                 #   assumed, unchecked (under=
                                 #   earlier-asserts); none or several
                                 #   matches: an error
  sea-vc p.mlir --lower --range-fold=check  # its paranoid job: assert
                                 #   every fold instead, drop the
                                 #   program's asserts; unsat = every
                                 #   fold valid (docs/design/RangeFold.md)
```

## Discharging checks without a solver

A check job's cost is in its parts: the MLIR -> MLIR passes settle most
checks before any part exists, each with what it rests on and the job
that checks it. A client that needs speed runs them (they are what
they are for), and reads `under=` for what the answer then rests on.

| pass | where | on | rests on | checked by |
|---|---|---|---|---|
| static discharge, tier (a) (`sea-check-inb`) | `--check-inb`, before the lowering | default; `--check-inb-static=false` | nothing (constants) | exact |
| `sccp`, `cse`, `sea-assume-fold`, `canonicalize` | every `--lower`; the job's optimize stages (`folded=`) | default | nothing (exact: a dominating assume or assert fixes an i1) | exact ([AssumeFold.md](../../design/AssumeFold.md)) |
| `sea-range-fold` in the job (comparisons, null tests) | `--check-inb`, before the split (`checks-folded=`) | default; `--check-inb-range-fold=off` | `range-fold` in `under=` (the pass's transfer functions; trusted `nsw` / `nuw` flags, counted `wrap-flags=`) | `--check-inb-range-fold=check` |
| `sea-range-fold` in the lowering | `--lower --range-fold=on` (any query; `--check-align`, `--check-ptr-index`: their checks are merged first, so the earlier checks are facts) | off (untuned) | the same; `vc.range-fold:` | `--lower --range-fold=check` (of the program's own query; with `--check-align` / `--check-ptr-index` no job checks the folds of their instrumented program yet: `vc.check-jobs` refuses the pair) |

The range fold uses the simple bounds (`icmp x, C`) of dominating assumes
and asserts, through the ops' integer ranges; a null test `p != null`
of a placed pointer `base + off` folds when `off`'s range keeps the sum
from wrapping to 0 (no premise: the range shows it). It does not reason
about memory or relations of two values: a check whose offset is bounded
only by another value (`i < n`, `n <= 64`) stays a part.

## Output lines

The lines of this area; what each means is in [Output formats and exit codes](../../reference/output-formats.md):

- [`check-inb`](../../reference/output-formats.md#lines-of-checks)
- [`check-inb.solver`](../../reference/output-formats.md#lines-of-checks)
- [`check-inb.range-fold`](../../reference/output-formats.md#lines-of-checks)
- [`check-inb.split`](../../reference/output-formats.md#lines-of-checks)
- [`check-inb.ptr-meta`](../../reference/output-formats.md#lines-of-checks)
- [`check-inb-dir`](../../reference/output-formats.md#lines-of-checks)
- [`check-inb.manifest`](../../reference/output-formats.md#lines-of-checks)
- [`check-inb.part`](../../reference/output-formats.md#the-a-inb-discharge-job)
- [`check-inb.part-error`](../../reference/output-formats.md#the-a-inb-discharge-job)
- [`premise.failed`](../../reference/output-formats.md#text)
- [`check-inb.parts`](../../reference/output-formats.md#the-a-inb-discharge-job)
- [`check-inb.part-diags`](../../reference/output-formats.md#the-a-inb-discharge-job)
- [`check-inb.discharges`](../../reference/output-formats.md#the-a-inb-discharge-job)
- [`vc.recover-asserts`](../../reference/output-formats.md#recovered-assertions-and-the-per-assert-job)
- [`split-asserts.split`, `split-asserts.only`, `split-asserts.part`, `split-asserts.assumed`, `split-asserts.parts`, `split-asserts.under`, ...](../../reference/output-formats.md#recovered-assertions-and-the-per-assert-job)
- [`assume.ptrint-provenance`](../../reference/output-formats.md#text)
- [`assume.ptr-meta-intact`](../../reference/output-formats.md#text)
- [`vc.ptr-meta-root`](../../reference/output-formats.md#text)
- [`assume.ptr-int-copy-inb`](../../reference/output-formats.md#text)
- [`assume.unroll-bound`](../../reference/output-formats.md#text)
- [`assume.lemma-obligations`](../../reference/output-formats.md#text)
- [`assume.uf-axiom`](../../reference/output-formats.md#text)
- [`assume.pair-iteration`](../../reference/output-formats.md#text)
- [`assume.memhavoc-null-noop`](../../reference/output-formats.md#text)
- [`assume.addr0-is-null`](../../reference/output-formats.md#text)
- [`assume.a-sep`](../../reference/output-formats.md#text)
- [`assume.a-null`](../../reference/output-formats.md#text)
- [`assume.a-nowrap`](../../reference/output-formats.md#text)
- [`assume.a-inb`](../../reference/output-formats.md#lines-of-checks)
- [`assume.memset-bound`](../../reference/output-formats.md#text)
- [`assume.symbolic-size-bound`](../../reference/output-formats.md#text)
- [`assume.fp-nan-bits`](../../reference/output-formats.md#text) (`vc ops=<n>`; no discharge job yet)
- [`assume.fp-to-int-in-range`](../../reference/output-formats.md#text) (`vc ops=<n>`; no discharge job yet)
- [`assume.uf-function`](../../reference/output-formats.md#text) (`funcs=<n> calls=<n> names=<list>`: the `sea.uf` declarations the VC applies, trusted to be deterministic and total; no discharge job)

## jsonl records

The records of this area (`--format=jsonl`): `check-inb`, `check-inb.solver`, `check-inb.range-fold`, `check-inb.split`, `check-inb.ptr-meta`, `check-inb-dir`, `check-inb.manifest`, `check-inb.part`, `check-inb.part-error`, `check-inb.parts`, `check-inb.part-diags`, `check-inb.discharges`, `premise`, `split-asserts.split`, `split-asserts.only`, `split-asserts-dir`, `split-asserts.manifest`, `split-asserts.part`, `split-asserts.part-error`, `split-asserts.assumed`, `split-asserts.parts`, `split-asserts.part-diags`, `split-asserts.under`. Their fields: [Output formats and exit codes](../../reference/output-formats.md#jsonl).

## Options

The full descriptions; `sea-vc --help` (the main ones) or `sea-vc --help-page=<category>` shows one line each.

- `--check-inb`: With `--lower --seam --ackermannize=off`, on an abstract program: the A-INB discharge job: a bounds check before every access (`sea-check-inb`) instead of the program's assertions, which are dropped; one part per check left (`sea-split-asserts`, the earlier checks assumed), each part an ordinary safety query in a process of its own; `result: unsat` iff every part is unsat: every access stays in its object (within the bound). The parts run with `--solver=yices` when the binary has Yices (else z3, said in `check-inb.solver:`), except a part whose program has `sea.fp` arithmetic or conversions (FP terms, which Yices does not take): it runs with z3 (`fp-parts=<n> fp-solver=z3 fp-ro-arrays=<mode>` on the solver line, ` solver=z3` on its part line); an explicit `--solver=` wins (with `--solver=yices` such a part fails, `vc.fp-solver`), and with z3 `--ro-arrays=uf` unless `--ro-arrays=` is given (`--ro-arrays=array` under a `--z3-logic` with arrays but no `UF`; a logic with neither is refused) ; on a module with lemmas each application is assumed as requires => ensures and the answer rests on the obligations (`assume.lemma-obligations`, `under=...lemma-obligations`); not with `--terms` or `--split-candidates`, under which a part gives no answer ([The A-INB discharge job](../../design/CheckInb.md))
- `--check-inb-dir=<dir>`: With `--check-inb`: keep the parts (`part-<i>.mlir`), `parts.cfg`, `manifest.json` and the outputs (`part-<i>.jsonl`, `part-<i>.err`) in this directory, self-contained (paths relative to it); default: a temporary one, removed (also on SIGINT / SIGTERM / SIGHUP and the fatal exits; not on SIGKILL). With `--vcgen-only`: write the parts and the manifest, run none, `result: none` ([manifest](../../design/CheckInb.md#the-manifest))
- `--check-inb-static`: With --check-inb: the static discharge of checks proved with constants (tier (a); default on; off: every check is a part)
- `--check-inb-range-fold=<on|off|check>`: With `--check-inb`: `sea-range-fold` on the program with every check, after the job's lowering and before the split; a dominating earlier check is a fact (an execution past a check passed it), and a pointer's null test folds when its object's base plus the offset's range holds no 0. A check it settles has no part (`check-inb.range-fold: checks-folded=`), and the answer names `range-fold` in `under=` and the manifest's `discharge.under`. `on` (default), `off` (the parts of before), `check` (the paranoid job: the parts check the folds, the bounds checks and the `nsw` / `nuw` flags assumed; `check-inb.discharges: range-fold` on unsat; one part per fold, slow on large programs). Needs `--check-inb`, as the other `--check-inb-*` options ([Range fold](../../design/CheckInb.md#range-fold))
- `--check-inb-keep`: With --check-inb: keep the temporary job directory (parts, manifest.json, outputs) and print its path (check-inb-dir: \<path\>); for debugging
- `--check-inb-max-time=<s>`: With --check-inb: start no part after this many seconds (0: no limit); the parts not run are skipped (a `check-inb.part` line each, `result=skipped reason=max-time`, counted in `skipped=`), the verdict unknown
- `--check-align`: With `--lower`: the A-ALIGN discharge job: assert every `align` promise of a load / store / memset / memmove (after placement, before widening) instead of the program's own asserts, which are dropped; unsat = every promise holds (within the bound)
- `--check-ptr-index`: With `--lower`: the paranoid job of the trusted GEP flags: assert the no-wrap promise (P1-P3) of every inbounds / nusw / nuw `sea.ptr.index` at the accesses that use it, drop the program's own asserts; unsat = every used promise holds (within the bound). Not with `--check-align` (docs/design/PtrIndex.md section 6)
- `--check-shadow-start`: With `--lower`, on an abstract program: before every range operation (memset, memmove per shadow side, memhavoc, mem.fill, box.set) of a pointer-keyed shadow memory of the pair form, assert that its length is 0, its start offset is not negative (signed), or its start cell is in its object (`sea.ptr.dereferenceable p, 1`: an object of more than 2^(w-1) units has offsets that read negative): the start pointer is not before its object's base. Pair keys do not wrap, so a range from `buf - 1` covers none of buf's first cells (by design; sea-run counts it in `interp.shadow-outside`). The asserts are named `sea.shadow.start` (`replay: assert-op: ... name=sea.shadow.start`), the program's own asserts are dropped; unsat = no execution starts a shadow range before its object (within the bound). Ranges past the end are not checked (intended). Warning `check-shadow-start.none` when there is nothing to check. A job of its own: not with `--check-inb`, `--check-align`, `--check-ptr-index`, `--range-fold=check`, `--recover-asserts`, `--split-asserts`, `--unroll-check-cuts`. Without the job, the lowering warns `shadow.range-before-object` when the start is a constant before the object ([Ranges that start before their object](../../design/ShadowMemories.md#ranges-that-start-before-their-object))
- `--check-ptr-index-assume-asserts`: Diagnostic for --check-ptr-index, never a discharge: the program's asserts become assumes (circular with the main job)
- `--recover-asserts`: With `--lower`: run `sea-recover-asserts` on the selected program first, before `--summarize-loops`, `--unroll` and every lowering pass: SeaHorn's one error block becomes one `sea.assert` per sassert site, at the sassert's location, conjunctions of -O3 `or.cond` split (`vc.recover-asserts: edge= assume= residual= conjuncts= trivial= markers= matched= [program=]`). The pass refuses a `sea.loop` (`recover-asserts.loop-op`), so it does not combine with `--summarize-loops`, nor with `--unroll` on a program with `sea.loop`; CFG loops are fine. Default off. Not with `--check-inb`, `--check-align`, `--check-ptr-index` (`vc.recover-asserts-job`) ([Recovering assertions](../../design/RecoverAsserts.md))
- `--split-asserts`: With `--lower`: one part per assert of the program, the asserts before it on a path assumed (a lemma chain), the range fold does not run unless the command line has `--range-fold=on` (then each part's lowering folds; a part whose assert folds is `folded=part`, and the parts' `wrap-flags` are summed on the `split-asserts.split` line and listed in `split-asserts.under`); each part lowered and run as a sea-vc process of its own with the command line's solver and options (the `--check-inb` driver without its instrumentation). `split-asserts.part:` per part, with its assert's location (and its name, `name=`, when the location has one; its unroll context, `ctx=[i,...]`, on a copy `--unroll` made of an assert in a loop: the copies share location and name, the context stays the same when a bound changes, part numbers do not) and the number of asserts it assumes, also for an assert settled before the solver (`folded=part`: its part's optimize folded it; `folded=split`: the lowering before the split removed it or folded it to true, e.g. a literal true, `x == x`, a macro returning true, an unrolled copy its context settles, numbered after the parts; both unsat, no time); the model lines of a part that printed them (a sat answer; a part whose replay is impossible may print them too: its `nondet:`, `memread:`, `print:`, `uf.value:` and `uf-cex:` lines, each with ` part=<i>`) after its line; ` uf=model` on a part line (both jobs, jsonl `uf`): its sat depends on the model's table of an uninterpreted function (`model-only=` of `sea.uf` functions: a counterexample, or a `--check-inb` bounds violation, for that function, a real one for a program with it; or unconfirmed under `--fp-math=uf`; or a confirmed one whose `uf-cex:` line names `table=`, the bounded math functions of which run B took values other than the reference); the parts carry the `sea.uf` declarations; `result: unsat` iff every part is unsat and none skipped, `sat` if a part is sat; a part's error status is the run's. After `--recover-asserts` on a SeaHorn export (without it: one assert, one part); the export must keep assumes separate (the `sea yama -y sea-mlir-export` profile sets `horn-unify-assumes: false`; a hand-made yama config or `--horn-unify-assumes=true`, as in SeaHorn's own vacuity configs, merges every assume into the error block, and recovery then finds one assume site and nothing per sassert; [Unified assumptions](../../reference/limitations.md#programs-exported-by-seahorn)). Default off. Not with `--check-inb`, `--check-align`, `--check-ptr-index`, `--check-shadow-start`, `--reach`, `--range-fold=check`, `--ptr-companion=check`, `--unroll-check-cuts`, `--replay-original`, the `--check-inb-*` options (`vc.split-asserts-job`), `--summarize-loops`, an output every part would share (`split-asserts.unsupported`: `--smt2`, `--print-lowered`, `--seam-trail`, `--ack-dump-pairs`, `--ack-relax-smt2`, `--split-smt2`, `--model-trail-out`, `--arena-log`, `--x-arena-log`), `--rewrite-log`, `--terms`, `--split-candidates` or a split target named `%..` / `^..` (`vc.split-job-name`) ([Command line](../../design/RecoverAsserts.md#command-line)). The asserts of a lemma's obligation are parts named `lemma.<L>.<label>`, run before the other parts (their lines first, so part numbers are out of order; numbers, manifest and selectors keep the part order); a lemma's `z3_params` replace the command line's values of their keys in its parts (all z3 parameters then go on each part's `argv`, not in `parts.cfg`); the parts of a lemma with an `engine` other than the job's solver run it (`--solver=<engine>` on the part's `argv`, ` solver=<engine>` at the end of its part line, jsonl `solver`), the options of another solver (`--z3-*`, `--seam-check-rlimit`, `--yices-*`, `--arena-*`) then go on the `argv` of the parts whose solver takes them, not in `parts.cfg`, with one warning `lemma.engine-option-ignored` for those a lemma's part does not get, and each part's lowering tail follows its solver (mul overflow expanded for Yices only); an engine not built is `lemma.engine-unavailable`, and a part its engine refuses (`vc.fp-solver`) is `result=error`, never rerun with another solver ([LemmaJobs.md](../../design/LemmaJobs.md)); with `--split-asserts-only`, `split-asserts.under:` lists `lemma.<L>` for each lemma whose obligation the run did not check whole ([Lemmas.md](../../design/Lemmas.md))
- `--split-asserts-log`: With `--split-asserts`: after each part line, `split-asserts.assumed: <i> <loc> [inlined-at=..] [name=..] [ctx=..] part=<j> ...`, the asserts the part assumes (its `assumed=` counts them): each by its location, its name when it has one, its unroll context when it has one, and the number of the part that checks it (jsonl: arrays `at`, `at_name`, `at_ctx`, `parts`); default off
- `--split-asserts-only=<selector>`: With `--split-asserts`: check one assert, the one whose `split-asserts.part` line has the selector's fields, separated by blanks: `name=<n>`, `at=<loc>`, `inlined-at=<loc>,...`, `conjunct=<i>/<n>` (compared as the line prints them), `ctx=[i,...]` (the unroll context, compared as a context; `ctx=[]` is a syntax error) and `part=<i>` (the number after `split-asserts.part:`); a word without `=` is a name, so `--split-asserts-only=claim.ne`, `--split-asserts-only="name=chk inlined-at=main.c:11:3"` and `--split-asserts-only="name=apply.f.0.requires ctx=[3]"` (one copy of an application in an unrolled loop; a name alone matches every copy: ambiguous) all work. Its part is the one of the full split: the asserts before it on its path are assumed (`assumed=` on its line) and not checked, so `split-asserts.under:` lists `earlier-asserts` when it assumes any (always for a `folded=split` assert). `split-asserts.only: part=<i> asserts=<n> unchecked=<n>` follows the split line; only the selected part runs (and is written to `--split-asserts-dir`; the manifest gets `only`); an assert settled before the solver (`folded=part|split`) is selected the same way and needs no part. No match is error `vc.split-asserts-only-none`, several matches `vc.split-asserts-only-ambiguous` (each lists the candidates as selectors to copy; add `inlined-at=`, `conjunct=`, `ctx=` or `part=`), both before any part is written (status 1); a malformed selector is `vc.split-asserts-only-syntax`, the option without `--split-asserts` `vc.split-asserts-config`; default: every assert ([Command line](../../design/RecoverAsserts.md#command-line))
- `--split-asserts-dir=<dir>`: With `--split-asserts`: keep the parts, `parts.cfg`, `manifest.json` and the outputs in this directory, as `--check-inb-dir`; default: a temporary one, removed. A part's full output (its own lines, e.g. `seam.inb-violation:` of a `vc.seam-inb-spurious` part) is in `part-<i>.jsonl` and `part-<i>.err` there; the job's output shows each failed part's error kind (`error=` on `split-asserts.part:`) and first error, all its lines (`split-asserts.part-error:`)
- `--split-asserts-max-time=<s>`: With `--split-asserts`: start no part after this many seconds (0, the default: no limit); a part not started has a line `split-asserts.part: <i> at=.. [name=..] assumed=<n> result=skipped reason=max-time`, is counted in `skipped=`, and makes the result unknown (unless a part is sat); the parts of lemma obligations run first, so the program's parts are skipped before them
- `--recover-asserts-markers`: With `--recover-asserts`: mode B, the input's other asserts are markers, and a site whose condition a dominating marker checks becomes an assume, with warnings for the unmatched; no producer emits markers; default off
- `--abstract-in=<file>`: Set by `--split-asserts` on each part (not for direct use): the abstract program, before the lowering, that a part's `--seam` replay failure is classified on, as the one query classifies its own (`vc.seam-inb-spurious`, status 4); the job writes it as `abstract.mlir` in its directory when it runs under `--seam` with premises on an abstract program. The file must hold one program, the one the part was split from (the part `@p.assert<i>`, the program `@p`); it is refused (`vc.abstract-in`) with `--lower`, without `--seam` or with its premises off, for a missing file and for another program
