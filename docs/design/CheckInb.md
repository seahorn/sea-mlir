# The A-INB discharge job

`lib/Transforms/CheckInb.cpp` (`sea-check-inb`),
`lib/Transforms/SplitAsserts.cpp` (`sea-split-asserts`), and the driver
`tools/sea-vc/CheckInbJob.h` (`sea-vc --check-inb`). Tests:
`test/Transforms/check-inb.mlir`, `test/Transforms/split-asserts.mlir`,
`test/VC/check-inb.mlir`, `test/VC/check-inb-ptr-meta.test`, and the job
lines of
`test/VC/seam/inb-circular.mlir` and `test/VC/seam/inb-ptrmem.mlir`.

Status: first version. Static discharge has one tier; parts run one after
the other, the parts of lemma obligations (asserts with `sea.lemma`,
docs/design/Lemmas.md) first, then the others, each group in part order;
each part's line is printed when it ends, so the lines follow the run
order, and part numbers, the manifest and `--split-asserts-only` keep the
part order.

## Why

An answer of `sea-vc --seam` rests on the pointer premises A-SEP, A-NULL
and A-NOWRAP (SeaM.md). The `assume.*` lines say which premises an answer
used; nothing checked them. A-INB, "every access lies in the object its
pointer came from", implies all three. This job checks A-INB on every
execution of a program within the bound. An unsat of the job, together
with an unsat of the original job under the premises, gives the claim
without them.

## How to run it

```bash
sea-vc p.mlir --check-inb --lower --seam --ackermannize=off --timeout=60
```

The input is an abstract program (`!sea.ptr`). The job:

1. inserts a bounds check before every access (`sea-check-inb`), drops
   the program's own asserts and keeps its assumes;
2. removes the checks it proves with constants (static discharge, below),
   and, after its lowering, the checks the optimize stages and the range
   fold settle (below, "Range fold");
3. makes one program per check left (`sea-split-asserts`): part i keeps
   check i and assumes every other check on the paths to it;
4. runs each part as an ordinary safety job, in a process of its own,
   with the options of the command line (the solver: see below).

Every part prints one line, then the job prints a summary and the verdict:

```text
check-inb: checks=5 static=3 left=2 zero-length=0
check-inb.solver: yices (default) ro-arrays=array (default)
check-inb.split: folded=0 parts=2 trivial=0 to-solve=2
check-inb.part: 0 id=1 at=p.mlir:50:9 result=unsat status=0 time=0.024 solve-time=0.000
check-inb.part: 1 id=3 at=p.mlir:53:9 result=sat status=0 time=0.035 solve-time=0.000 fail-at=p.mlir:53:9
check-inb.parts: total=2 unsat=1 sat=1 unknown=0 other=0 skipped=0 premise=0 median-time=0.029 max-time=0.035 solve-time=0.000 time=0.061
check-inb.part-diags: none
check-inb.discharges: none under=addr0-is-null
result: sat
```

- `check-inb.solver`: the parts' solver and why (`default`, `--solver`,
  or `no yices in this build`), and the read-only array mode and why.
- `checks`: the access spans checked (a memmove has two); `static`: the
  checks proved by static discharge, never solved; `left`: the checks
  left after it; `zero-length`: ranges of constant length 0, which are
  not accesses. `check-inb.split`: `folded`, the checks the optimize
  stages removed before the split; `parts`; `trivial`, the parts whose
  check folded to true in their own optimize (not run, unsat);
  `to-solve`, the parts run. `check-inb.parts` counts the parts run;
  its `solve-time` sums their solver time, `time` is the wall time of the
  runs (processes, parsing and encoding included).
- `id`: the check's id (`sea.inb_check`, program order, statically
  discharged checks included); `at`: the access; `fail-at`: the failing
  check of a replayed counterexample (the replay's `op`, its
  `assert-op`; its `at` when there is none); `status`: the part's exit
  status. For an inlined access, `at` and `fail-at` are its innermost
  position (the callee's); `inlined-at=` after `at=` and
  `fail-at-inlined=` after `fail-at=` name its call sites, innermost
  caller first, as on the replay lines (jsonl `at_inlined`,
  `fail_at_inlined`: arrays): the checks of a helper inlined at two
  lines share `at`, not `inlined-at`. ` ctx=[i,...]` after them (jsonl
  `ctx`) is the unroll context of the part's assert when it has one (a
  copy `--unroll` made of an assert in a loop, Unroll.md "Names"; the
  driver prints it for `--split-asserts`). The bounds checks are made
  after the unrolling and have none: the copies of one access in an
  unrolled loop share `at` and are told apart by `id=` only, whose
  numbers shift with the bound (open: stamp the checks with the context
  of the copy they are in).
- `check-inb.part-diags`: the warning and error kinds of the parts
  (the tags of their `diag` records), each with the number of parts
  that reported it. A part's
  warnings name approximations and assumptions its answer rests on; its
  `assume.*` lines are in its output (`--check-inb-dir`). The lowering
  runs in the job itself, so its warnings (such as
  `place.symbolic-size-assume`: an allocation of symbolic size gets a
  fixed room) are the job's own diagnostics.
- `result: unsat` iff every part is unsat. `sat` if some part's
  counterexample replays: an execution reaches that access out of its
  object, every earlier check holding. Otherwise `unknown` (exit 3), or
  the worst error status of a part (1, 2, 4, 5 or 6). The `result:` line
  is a verdict only with exit 0: with one sat part and one part that
  failed, the job exits with the failed part's status and prints
  `result: unknown`. A failed part's
  line ends with `error=<kind>`, and `check-inb.part-error` gives its
  first error, all its lines (its first error line of stderr when it
  has no error record: a crash).
- A failed premise is the answer (`--symbolic-size=assert`): a part whose
  run ends with `premise.failed` (status 4) is `result=premise-failed`,
  counted as `premise=` (not `other`), and its `premise.failed:` line
  follows the part's line, with `part=<i>`, naming the allocation, its
  size and its room. The job then exits 4 and prints `result: unknown`,
  as a single sea-vc run with a failed premise does; with a sat part as
  well, the same (the failed part's status). Nothing is discharged
  (`check-inb.discharges: none`).
- `check-inb.discharges: a-inb a-sep a-null a-nowrap` comes with
  `result: unsat`: every access of every execution within the bound stays
  in its object, so the premises of `--seam` hold. `a-nowrap` is listed
  only when every object is smaller than 2^(w-1) units (below).
  `under=` names the assumptions the result itself rests on, sorted, or
  `none`. It is the union of: the parts' `assume.*` lines in effect (a
  nonzero count or the state word `vc`), without the premises the job
  discharges (`a-sep`, `a-null`, and `a-nowrap` when it is listed);
  `addr0-is-null`, since the job's lowering places null at address 0; the
  job's own warnings of a kind ending in `-assume` (an assumption made
  explicit in the program, such as `place.symbolic-size-assume`: an
  allocation of symbolic size is assumed to fit its room);
  `symbolic-size-bound` when placement bounded such an allocation by an
  assume (counted on the program, so also when no part is left); and
  `memhavoc-null-noop` when a check passes for the null pointer itself
  (`sea-check-inb`'s `null-noop` count) or the lowering guarded or dropped
  a memhavoc whose pointer may be null, even when that check folds away
  and no part reports it; `ptr-meta-intact` when a check (or the
  program's own query) read the fat-pointer metadata of a pointer loaded
  from memory without the address check; and `ptr-int-copy-inb` when a
  check compared the address and the program has an integer load from a
  pointer-holding memory and an integer write into one, or a pointer
  store or memmove into one that may cover part of a stored pointer
  (below, "Stale pointer metadata"); `lemma-obligations` when the
  module has lemmas (below, "Lemmas"); `range-fold` when the job's range
  fold folded something (below, "Range fold"). A
  premise ledger reads the line as "discharged by `--check-inb` under
  ...". After any other verdict the line is `none under=<...>`.

`--check-inb` requires `--lower`, `--seam` and `--ackermannize=off`. The
Ackermann lowering uses A-INB itself (to drop constraints of two reads,
SeaM.md); with it off, the premises a part uses rest only on its own
assumes. `--check-inb-dir=<dir>` keeps every part (`part-<i>.mlir`) and
its output (`part-<i>.jsonl`, `part-<i>.err`); `--check-inb-static=false`
turns the static discharge off; `--check-inb-max-time=<s>` starts no part
after that many seconds (the rest are `skipped`, each with a
`check-inb.part` line `result=skipped reason=max-time`, the verdict
`unknown`);
`--check-inb-keep` keeps the temporary job directory;
`--ptr-meta-addr=check` adds the address check (below). A directory that
stays (given, kept, or with `--vcgen-only`) is printed as
`check-inb-dir: <path>`. With `--vcgen-only` the job writes every part
and `manifest.json`, runs no part, and prints `check-inb.manifest:
<path> parts=<k>` and `result: none`: another runner solves the parts
(below).

The parts' options are the job's command line expanded: `--config`
files and `@file` response files read, each option one
`--name[=value]` token (a two-token option such as `--program x`
joined), the input file and the job's own options dropped, and so are
`--lower` and the options that need it (a part is lowered already).
Diagnostic output options do not pass to the parts either (`--log-file`,
`--info-output-file`, `--mlir-pass-pipeline-crash-reproducer`,
`--mlir-print-ir-tree-dir`, `--crash-diagnostics-dir`): they only serve
debugging, and a path in them would tie the job directory to one place;
add one when running a part. The options go into `parts.cfg` in the job
directory, with the pointer mode the job resolved on the input
(`--ptr-mode`). An option that writes one output every part would share
(`--smt2`, `--print-lowered`, `--seam-trail`, `--ack-dump-pairs`,
`--ack-relax-smt2`, `--split-smt2`, `--model-trail-out`, `--arena-log`,
`--x-arena-log`) is refused when it is in effect
(`check-inb.unsupported`; a value `false`, `0` or empty turns it off):
run it on one part instead. `--terms` and `--split-candidates`, under
which a part gives no answer, are refused too, also when no part is run
(`--vcgen-only`; tools/sea-vc/JobRules.h). `--ptr-companion=check` is
refused with the other check jobs: it replaces the property of a query
(the guard of every split pointer load, not the program's assertions),
so a part would no longer check its bounds check.

## The parts' solver

The job's own options go to every part, with two defaults of the job:

- Solver: Yices when the binary has it, else z3 (release binaries before
  v0.5.0 are built without Yices), said on the `check-inb.solver:` line
  (`yices (default)`, `z3 (no yices in this build)`, `z3 (--solver)`). An
  explicit `--solver=` on the job's command line (or in its profile) wins
  and is passed through, whatever it is.
- A part whose program, after its optimize, has an op encoded with
  floating-point terms (`sea.fp` arithmetic and conversions,
  `sea::encodesFpTerms`; docs/design/FloatingPoint.md) runs with z3 when
  the parts' solver is Yices by default: Yices takes no FP term. The part's
  command line ends with `--solver=z3` (and `--ro-arrays=uf` unless the
  command line gave `--ro-arrays=`), as the job would pick for a build
  without Yices; the solver line counts these parts (`fp-parts=<n>
  fp-solver=z3 fp-ro-arrays=<mode>`; the mode is `uf` unless the command
  line gave `--ro-arrays=`) and each part's line ends with ` solver=z3`. Only the
  default is replaced: a solver the command line names, Yices included,
  is kept, and Yices then refuses the part (`vc.fp-solver`, the part's
  `result=error`). The job's lowering was made for Yices (mul overflow
  expanded): exact under z3 too.
- A z3-only option (`--z3-tactic`, `--z3-logic`, `--z3-param`,
  `--z3-aig-max-memory`, `--z3-plant-error`, `--seam-check-rlimit` (with
  `--seam-check`))
  without `--solver` keeps z3 for the parts (a neutral value does not
  count: `--z3-tactic=default`, an empty `--z3-logic=` or `--z3-param=`,
  `--z3-plant-error=false`, `--seam-check-rlimit=0`); the line gives the
  option as the reason (`z3 (--z3-tactic)`). With an explicit `--solver=yices` or `bitwuzla` the
  option is ignored by the parts' verdict solver, and the job warns once
  (`check-inb.z3-option-ignored`; `--z3-logic` with another solver is an
  error of sea-vc as everywhere). `--z3-param` and `--z3-aig-max-memory` set
  global z3 parameters: with a check that runs z3 in the parts
  (`--eq-audit`, `--words-check`, `--split-check`) they act there and are
  not named. A `--yices-param`, `--yices-config` or
  `--yices-logic` on the command line does not reach a part that runs z3
  for FP terms, nor any part when the parts run another solver: the job
  warns once (`check-inb.yices-option-ignored`).
- The job's lowering follows the parts' solver, not the job's own: the
  choice that depends on the solver is mul overflow (`sea.umulo` /
  `sea.smulo` stay for z3 and Bitwuzla, are expanded for Yices), decided
  after the parts' solver. The other solver-dependent choices (the
  Ackermann auto mode, `--seam-check` limits) are made inside each part's
  own sea-vc process, which knows its solver.
- With z3 as the parts' solver, `--ro-arrays=uf` is passed unless the
  command line gave `--ro-arrays=`. The option is exact: it states the
  read-only arrays as uninterpreted functions at the Expr level, for any
  backend (`docs/design/Ackermann.md`, "Read-only arrays as functions").
  It is passed for z3 only, where it helped; for Yices and Bitwuzla it is
  not passed (they were not measured with it).
- With `--z3-logic=L` (z3 parts), the default follows L, since the logic
  guard holds every part's query to L (`vc.z3-logic-mismatch`) and a part
  that reads memory keeps it as an array, or with `--ro-arrays=uf` as a
  function (`--ackermannize=off`): L with `UF` keeps `--ro-arrays=uf`; L
  with arrays but no `UF` (`QF_ABV`) gets `--ro-arrays=array`
  (`ro-arrays=array (--z3-logic)` on the `check-inb.solver:` line); L
  with neither (`QF_BV`) is refused before any part runs
  (`check-inb.z3-logic`): `--ro-arrays=array` would not help, every part
  that reads memory would fail. An explicit `--ro-arrays=` wins; a part
  outside L then fails with `vc.z3-logic-mismatch`.

Measured (`h2fc-blowup-tx-reach-ring.mlir`, `--check-inb --lower --seam
--widen-memory=4 --ackermannize=off --timeout=300`, 141 parts): z3 took
more than 1200 s for 101 parts; Yices 336 s for all 141 (120 unsat, 21
sat). Part 27: z3 18.8 s, z3 with `--ro-arrays=uf` 1.48 s, Yices 0.09 s.
The defaults are those measurements, not tuned further. The chosen options
are in `parts.cfg` and each part's manifest argv.

## The manifest

The job runs in two steps. First it writes every part
(`part-<i>.mlir`), the parts' options (`parts.cfg`) and `manifest.json`
into the job directory; then it runs the parts, each with exactly the
manifest's argv (argv[0] its own binary), in the job directory. A runner
outside sea-vc (distributed, threaded, in one process) can take the
directory and run the parts its own way; the manifest is enough.

The job makes the parts one at a time: each is copied from the program,
pruned to its assert's cone, optimized, written to disk and freed before
the next (`makeSplitAssertsPart`, `include/sea/Transforms/Passes.h`).
Without `--check-inb-dir` / `--split-asserts-dir` the parts go straight
into the job's temporary directory. With one, they go to a new sibling
`<dir>.parts-XXXXXX` (mode 0700, in the same parent, so the job needs
write access there) and are renamed into the job directory once the
lines before it are printed: nothing goes to `$TMPDIR`. An error before
then leaves no job directory and no sibling.

The directories the job would remove at its end (the sibling, and the
temporary job directory unless kept) also go when it ends without
unwinding (`tools/sea-vc/JobDirCleanup.h`): on SIGINT, SIGTERM and
SIGHUP the job kills its running part (SIGKILL) and removes them, then
ends as the signal would; the fatal exits of sea-vc (the `--mem-limit`
hit, a z3 memout outside a check, a `--max-rss` / `--max-nodes` budget)
remove them before they exit. A signal the job inherited as ignored (as
under `nohup`) stays ignored. SIGKILL cannot be caught, and the parts'
own out-of-memory ends (a Yices abort) are the part's, not the job's: a
job killed with SIGKILL leaves its directory and what it holds. A
directory given by `--check-inb-dir` and a kept one stay, as on a normal
end. The part is known to the handler from its spawn to its reaping:
the three signals are blocked around the spawn until the part is
recorded and again from its exit (a non-reaping wait) until it is
forgotten and reaped, so a signal neither misses a running part nor
kills a reaped part's pid; the part starts with them blocked and sea-vc
unblocks them first. A round of `--unroll-check-cuts` is a child the same
way, and its three temporary files are removed with it.

The job holds the program, one part and a few fields per part (its
location, the asserts it assumes), not k copies of the program. Two
lists stay O(k^2) for k checks of a straight-line program, a word or two
per assumed assert: the asserts each part assumes, and the
`sea.split_assert` attributes of the parts, which MLIR keeps in the
context (uniqued, never freed). The files themselves are O(k n) for k
checks of a straight-line program of n ops, and so is the time to make
them: each part runs the optimize stage on its own cone.

The directory is self-contained and can be moved: every path in the
manifest is relative to the manifest's directory, and a part runs with
that directory as its working directory. `--config=parts.cfg` names a
file with an extension, which sea-vc reads from the working directory
(only a bare name, with no `/` and no extension, is looked up in the
profile directories). argv[0] is `sea-vc`: a runner puts its own binary
there (`sea_vc` is a hint, the binary that wrote the job). The source
file is provenance only; running a part does not read it.

`manifest.json`, format version 1. Fields are only ever added; a reader
ignores fields it does not know and checks `format` and `version`.

| field | meaning |
|---|---|
| `format` | `"sea-vc-check-inb"` |
| `version` | the format version, `1` |
| `sea_vc_version` | the `tool.version` of the sea-vc that wrote it |
| `sea_vc` | the absolute path of that sea-vc (a hint) |
| `cwd` | `"."`: a part runs in the manifest's directory |
| `config` | `"parts.cfg"`: the parts' options (sea-vc config-file syntax, one option per line) |
| `source` | `{path, sha256}`: the input file (absolute path) and the SHA-256 of its contents (`null` for standard input); provenance only |
| `program` | the program's name |
| `args` | the job's command line, without the binary |
| `counters` | `{checks, static, left, zero_length}`, as on the `check-inb:` line, `{folded, parts, trivial}`, as on `check-inb.split:`, and `range_folded`, the checks the job's range fold settled (`checks-folded=`) |
| `range_fold` | the job's range fold: `{mode, folds, checks_folded, wrap_flags}` (`on`, `off` or `check`; its folds; the checks it settled; the folds whose range walk passed an `nsw` / `nuw` flag, an upper bound of the folds that used one, on which the answer then rests) |
| `parts` | one object per part that needs a solver, in order (a trivial part, whose assert folded to true, is counted, not listed) |
| `discharge` | the job-level inputs of `check-inb.discharges` (below): `pointer_width`; `largest_object` (decimal string, units: the largest placed object, null aside); `nowrap_implied` (`largest_object` < 2^(pointer_width-1)); `null_noop` (checks that pass for memhavoc(null), plus memhavocs the lowering guarded or dropped for it); `shadow_room` (0: the shadow accesses an interim premise once checked, before pair keys, docs/design/ShadowMemories.md); `under` (the job's own contributions to `under=`, sorted: `addr0-is-null`, `memhavoc-null-noop` when `null_noop` > 0, `ptrint-provenance` when `--ptr-int-idiom` rewrote any idiom, `symbolic-size-bound`, `ptr-meta-intact` when a check or the program's own query read a loaded pointer's metadata without the address check, `ptr-int-copy-inb` when a check compared the address and the program has an integer load from a pointer-holding memory and an integer write into one or a pointer store or memmove that may cover part of a stored pointer, `lemma-obligations` when no part checks the lemmas' obligations, the job's `*-assume` warning kinds) |

Each part:

| field | meaning |
|---|---|
| `index` | the part's number, as on `check-inb.part:` |
| `check_id` | the check's id (`sea.inb_check`) |
| `at` | the check's source location (the access) |
| `at_inlined` | the call sites of `at`, innermost caller first (an array of `<file>:<line>:<col>`), only when the access was inlined |
| `ctx` | the unroll context of the part's assert (`[3,0]`), only when it has one (`--split-asserts`: a copy `--unroll` made; never a bounds check today) |
| `mlir` | the part's file, relative to the job directory |
| `argv` | the command line that runs it in the job directory: `sea-vc`, the part's file, `--config=parts.cfg`, `--format=jsonl`, `--check-inb=false` (never `--vcgen-only`, which the job does not pass on) |
| `stdout`, `stderr` | the file names (in the job directory) the job's own runner writes the part's output to; the job reads `result`, `solve-time`, the replay's `op` (else `at`) with its call sites (`op_inlined`, `at_inlined`) and the `diag` records from the jsonl; stderr holds what stays text (logs, a crash) |

A part's verdict is the `result` record of its jsonl and its exit status
(the statuses of `sea-vc --agent=status`). The job's verdict is unsat iff every
part is unsat.

### Rebuilding the discharges line

An outside runner rebuilds `check-inb.discharges` from the manifest and
the parts' outputs:

- premises: if every listed part's `result` is `unsat` and it exited
  with status 0 (no part listed: vacuously), `a-inb a-sep a-null`, plus
  ` a-nowrap` when
  `discharge.nowrap_implied`, then ` a-shadow-room` when
  `discharge.shadow_room` is above 0 (an interim premise before pair
  keys; since then always 0, kept because manifest fields are only
  added); otherwise `none`;
- under: the union of `discharge.under`; over the parts, the names
  `<n>` of their `assume.<n>` stat records in effect (some field other
  than `kind`, `key`, `text` is a nonzero number or a nonempty string
  other than `0`), except `a-sep` and `a-null`, and except `a-nowrap`
  when the premises list it; and the tags ending in `-assume` of their
  `diag` records (their warnings and errors; a part's stderr holds no
  diagnostics with a kind: its `--format=jsonl`, on its command line,
  holds from the start). Sorted, comma-separated; `none` if empty;
- the line: `check-inb.discharges: <premises> under=<under>`.

`test/VC/Inputs/rebuild-discharges.py` does this, and
`test/VC/check-inb-rebuild.mlir` checks it against the job's own line.

## The check

Before every load and store (k units: the width of the value), memset
and memhavoc (n units), and memmove (n units, destination and source),
`sea-check-inb` inserts

```mlir
%ok = sea.ptr.dereferenceable %p, %n
sea.assert %ok {sea.inb_check = <id>}
```

An access of a shadow memory (a chain started at `sea.mem.const ...
shadow`; docs/design/ShadowMemories.md) gets no check: it is no program
access, and the VC states no A-INB condition for it (its keys are pair
keys or the objects' own bases). A memmove is checked side by side (the
verifier keeps both sides of one kind).

`sea-lower-fat-pointers` lowers it to `p != null && off <=u size &&
n <=u size - off`, with `off` and `size` the offset and object-size
companions of `p` (SeaHorn's fat pointers).

The comparisons are unsigned, at the pointer width w. `off` is the sum of
the pointer arithmetic steps modulo 2^w, as the address is; an offset that
went below the object reads as a large unsigned number and fails
`off <=u size`. `size - off` cannot wrap: it is computed only where
`off <=u size` holds (the conjunction is a single term, but its value
does not depend on `size - off` when `off <=u size` is false). So the check
says: `[off, off + n)` lies within `[0, size)`, as integers.

A range of constant length 0 is not an access and gets no check. A range
of symbolic length n gets `n == 0 || deref(p, n)`. A memhavoc of the null
pointer itself is a no-op by default (the open decision of
`sea-guard-null-memhavoc`, `--memhavoc-null=noop`), so its check also
passes when `p` is null; with `--memhavoc-null=error` it is an access like
any other.

The object of an access is its pointer's provenance, not whatever object
the address lands in. A pointer from `ptr.from_int`, `ptr.null`,
`func_addr` or `ptr.nondet` has an object of size 0, and every access of
positive length through it fails its check. This is stricter than LLVM,
on purpose: a program that reads memory-mapped registers through an
integer cannot be discharged this way. The pass warns
(`check-inb.size0-object`) when an access's pointer comes from such an
op through `ptr.add` and `ptr.index`. `--ptr-int-idiom` gives the
pointer-or-null selects written through integers their pointer's object
back ([PtrSort.md](PtrSort.md#removing-the-ptr-int-idiom)); the job then
lists `ptrint-provenance` in `under=`.

The program's own asserts are dropped: the job checks memory safety, not
the program's property. Its assumes stay, and so do premise asserts
(`sea.premise`). With `--symbolic-size=assert`, placement (which runs
after the instrumentation) makes each bound of a symbolic allocation size
a premise assert, and the split makes it a part of its own (`id=-1`): a
part that fails it ends with `premise.failed` (status 4): the job's
answer, in the premise class (above), not a bounds violation.

The job lowers boxes first: `sea-apply-tracking`, then `sea-lower-box-all`
(with `--box-all-expand`), as `--lower` starts. The loads of a
`sea.box.all` body then sit at the box's place, at one arbitrary index of
the box (a nondet `t` with `assume t <u N`), or at every index for an
expanded box, and each gets an ordinary check: a part is sat iff some
index of the box reads out of bounds. A box that may be empty runs its
body only when it is not. The claim's own assert is dropped like any
other. A check at the box's place is stricter than one at the assert: a
read is checked even where an earlier conjunct of the claim already
fails. A discharge check may be stricter. The pass alone refuses a box
that is still there (`check-inb.unsupported`): its loads would go
unchecked while `--seam` rests on A-SEP for them. A box not in assert
polarity is refused by `sea-lower-box-all`, as in `--lower`.

The pass runs on the abstract program before the lowering, so
`sea-drop-fresh-memhavoc` and `sea-guard-null-memhavoc` see the checks and
cannot remove an access before it is checked.

## Stale pointer metadata

The bounds check reads the pointer's offset and size companions, never
its address. A pointer loaded from memory gets the companions stored with
the cell, by the last pointer store (or memmove) at that address. An
integer store (or memset, or fill) over the cell changes the bytes and
leaves the companions: the loaded pointer then has the address of the new
bytes and the old pointer's offset and size. The abstract semantics
stops on such a load (the interpreter: "load of a pointer from cells that
do not hold one whole pointer"); the VC does not. A check of an access
through that pointer passes on the old object's bounds while the access
goes elsewhere, and with `--seam` the loaded pointer resolves to the
pointer whose bytes were copied: the job claimed A-SEP for an access that
leaves its object (`test/VC/check-inb-ptr-meta.test`: an integer copy of
another pointer's bits, `ptr.to_int`, an integer 0). No integer write is
needed: a pointer store over part of a stored pointer leaves the covered
pointer's companions (keyed at its address) over mixed bytes
(`overlap2.mlir`), and with `--ptr-meta-root=free` a cell no pointer was
stored to has the root's free companions, which the program's own
assumes about a loaded pointer constrain (`root.mlir`).

`--ptr-meta-addr` (`sea-lower-fat-pointers{ptr-meta-addr=...}`) chooses:

- `off` (default): the job rests on the named assumption
  `ptr-meta-intact`, "a pointer loaded from memory carries the metadata
  of the pointer whose bytes the cell holds". The lowering counts the
  queries of loaded pointers' metadata (`sea.ptr_meta` on the program:
  `loads`, `unchecked`); with any, each part reports
  `assume.ptr-meta-intact: unchecked=<n> loads=<n>`, and the job lists
  the name in `under=` (also when no part is left), unless the
  syntactic condition of zero roots below holds. Nothing else changes.
- `check`: a third companion, the address the metadata belongs to,
  stored, copied and cleared with the other two (a keyed memory per
  pointer-holding memory, root `fat.addr`). A pointer that is not loaded
  has its own address; a loaded one has the cell's, moved by `ptr.add` /
  `ptr.index` like the offset. Every bounds check of this job
  (`sea-check-inb` marks its `sea.ptr.dereferenceable`) of a loaded
  pointer `p` becomes `to_int(p) == addr(p) && <bounds>`: stale metadata
  fails the check, and the part's counterexample shows the access. The
  program's own `sea.ptr.base` / `dereferenceable` are not strengthened
  (one in an assume would hide executions); they stay `unchecked`, and
  `under=` then still names `ptr-meta-intact`. A cell no pointer was
  stored to has a free address companion, so the check can fail there.
  `check-inb.ptr-meta: addr=check checked=<n> unchecked=<n>
  aligned-ptr-writes=<n>` counts both, and the pointer writes trusted to
  cover whole pointer cells by their `align` (below).

The companions of a root memory (`sea.mem.nondet`, `sea.mem.const`) are
chosen by `--ptr-meta-root` (`sea-lower-fat-pointers{ptr-meta-root=...}`):

- `zero` (default): 0, the metadata of a pointer made from an integer. A
  pointer loaded from a never-written cell has size 0 and is not
  dereferenceable: it fails every bounds check of a non-empty access, and
  the program's own `sea.ptr.dereferenceable` of it is false, so an
  assume of it blocks. A read of metadata no write made is a read without
  a write, and a pointer must point to something: a harness makes its
  input pointers from objects, not out of unwritten memory. A harness
  that loads such a pointer as an arbitrary input becomes vacuous there
  (`root.mlir` in `test/VC/check-inb-ptr-meta-root.test`: the plain VC
  answers unsat, with free roots sat). The lowering warns
  `fat.ptr-load-unwritten` at every pointer load from a memory no
  pointer store, memset or fill reaches (syntactic, through memory
  operands, memmove sources and block arguments; conservative: a load
  from a memory some such write reaches, at another address, is not
  warned), and sea-vc prints their number, `vc.ptr-load-unwritten: <n>`.
  A memset or a fill gives the bytes a value: SeaHorn exports a
  zero-initialized global as a memset over a nondet root, and a pointer
  loaded there is a genuine null, as in C. A root and a memhavoc do not:
  a pointer loaded from their cells is warned. A program with no
  integer write and no partial pointer write into a pointer-holding
  memory (the syntactic counts of `check` below, memset / memhavoc / fill
  counting as integer writes) needs no `ptr-meta-intact`: every cell's
  companions are those of the whole pointer stored at its address, whose
  bytes it holds, or 0 (the argument is in the header of
  `LowerFatPointers.cpp`); sea-vc prints `vc.ptr-meta-root: zero
  intact=syntax unchecked=<n> aligned-ptr-writes=<n>` (the rule relies on
  the trusted `align` of those pointer writes: counted), and the job's
  line `check-inb.ptr-meta: ... root=zero int-writes=<n>
  partial-ptr-writes=<n> intact=syntax|assumed unwritten-loads=<n>`; the
  last records loads warned `fat.ptr-load-unwritten`, where a discharge
  can hold only because the harness is vacuous (`root.mlir`). On vcc every program that names
  `ptr-meta-intact` has integer writes into a pointer-holding memory (114
  of 114, measured before zero became the default), so the condition
  drops it nowhere there. Clearing the companions at aligned integer
  stores, to widen the condition, is not pursued: strict aliasing (and a
  static analysis to come) rules integer writes over pointers out.
- `free`: unconstrained (nondet memories `fat.offset`, `fat.size`), the
  default before: the program's own assumes about a pointer loaded from
  a never-written cell constrain its metadata, and every unchecked query
  of a loaded pointer names `ptr-meta-intact`.

The address check passes when the new bytes are the old pointer's
address, and then the old metadata describes the pointer. It would also
pass when the bytes are the address of another object's pointer that
coincides with an address of the old one's object: one past the end of
an object j is the base of the next object k in a packed placement. So
placement leaves a redzone after every object (`--place-redzone`,
default and at least 1 unit, a checked postcondition of
`sea-place-static`): the addresses of a pointer in its object or one
past its end are in no other object (`onepast.mlir` in the test: sat
with the redzone; the same job with the redzone forced to 0, by a
temporary edit, discharged it).

A pointer outside its object by more than one past the end (pointer
arithmetic without `inbounds`) can still have the address of a cell of
another object: `r = b + (to_int(a) - to_int(b))` has a's address and b's
object. Its bytes, loaded as an integer and stored over a cell holding
`a`, pass the check (the bytes are a's address, the metadata a's), while
`--seam` resolves the loaded pointer to b, the object of the pointer the
integer load read: `--seam` answered unsat where the plain encoding
answered sat, and the job claimed a full discharge (`oob.mlir` in the
test). Comparing bytes with the recorded address cannot tell r from a,
and a redzone does not exclude it. So with `check` the job rests on the
named assumption `ptr-int-copy-inb`, "the bytes of a pointer copied as
integers are those of a pointer in its object or one past its end": with
the redzone such bytes lie in that pointer's object or right after it,
so bytes equal to the recorded address mean the same object. A pointer
store or memmove that covers part of a stored pointer mixes another
pointer's bytes into the cell the same way (`overlap2.mlir`); the
assumption covers those bytes too ([HYP]: for bytes mixed from two
in-bounds pointers the argument above is not made). It is made when a
check compared the address (`checked`) and the program has an integer
load from a pointer-holding memory (`int_loads`) and an integer write
into one (`int_writes`; without it no copied bytes land on a pointer
cell), or a pointer write into one that may cover part of a stored
pointer (`partial_ptr_writes`: a pointer store with `align` below the
pointer's size, a memmove whose destination or source `align` is, or
whose length is not a constant multiple of it; all syntactic, by def-use
class). The other pointer writes cover whole, aligned pointer cells by
their `align`, a trusted front-end annotation: counted
(`aligned_ptr_writes`, `check-inb.ptr-meta: ... aligned-ptr-writes=`).
Each part reports `assume.ptr-int-copy-inb: checked=<n> int-loads=<n>
partial-ptr-writes=<n>`, and the job lists it in `under=`. It is not
discharged; the GEP promises (`--check-ptr-index`) exclude such pointers
where the program makes them with `inbounds`. [HYP] A copy through
`ptr.to_int` (no integer load) needs no assumption: the stored integer
carries no pointer for `--seam` to resolve to (the same program with
`to_int(r)` stored: `--seam` and the plain encoding both sat).

Clearing the companions at every integer store was rejected: it costs a
companion store at every integer store into a pointer-holding memory, and
which cells it reaches depends on the alignment of the stores.

Not built: `--ptr-meta-addr=assert`, the address check as a program
assertion at each pointer load (CHERI-like: safe metadata instead of
tags), split into one part per load like this job, so that the share the
optimize stages discharge statically is measured.

## Lemmas

A module with lemmas (docs/design/Lemmas.md) runs: each application
`sea.apply @L(t)` is lowered to `assume (requires(t) => ensures(t))`
before the job instruments the program, and no obligation branch is
added (`sea-lower-lemmas{mode=assume-implication}`). The job checks no
lemma, so its answer rests on the obligations: it prints
`assume.lemma-obligations: lemmas=<n>` and lists `lemma-obligations` in
`under=` and in the manifest's `discharge.under`. The program's own run
checks the obligations; their proofs use no premise of this job (a lemma
is integer code without memory or pointer ops), so the two answers do
not rest on each other. The argument, and why not `assert requires;
assume ensures` (this job drops the asserts, which would leave the
ensures assumed alone): Lemmas.md, "Jobs that drop the program's
asserts". A program whose lemmas were lowered before (`sea.lemmas`) is
refused, `lemma.job`.

## Range fold

After its lowering and before the split, the job runs `sea-range-fold`
(docs/design/RangeFold.md) on the program with every check in place
(`--check-inb-range-fold=on`, the default). The pass folds a comparison,
an i1 op, a select's condition or an address compare whose value the
integer ranges settle at its position, with the simple bounds of the
dominating assumes and asserts as facts. Here the asserts are the bounds
checks: a check made true on every execution that passed the checks
before it is settled, and the optimize stage after the fold removes it.
On a program whose offsets are bounded by assumes, every check goes this
way: no part is made. A check that stays is split as before; its part's
program differs from the one without the fold only by the values the
fold made constant.

An address compare is settled when the ranges of its two addresses
decide it, a placed object's address being its base plus the offset's
range (the sum of `sea.addr.add`, modulo 2^w, as in Semantics.cpp). The
null test of a check, `p != null` with `p = base + off`, folds when the
range of `off` keeps the sum from wrapping to 0: no premise (A-NOWRAP is
not used; the range shows the sum does not wrap). `sea.ptr.index` and
loads are leaves (full range): their pointers' null tests stay.

Exact by the first-failure argument (docs/design/AssumeFold.md, "Exact";
RangeFold.md, "Facts"): an execution that reaches the fold passed every
check that dominates it, holding; one that fails a check stops there, and
fails the same first check with the fold or without it. A later check is
never a fact for an earlier point. So the job's answer is the one without
the fold, given that the pass is right: the transfer functions are checked
by the oracle `sea-int-ranges-test`. When `wrap-flags=` is above 0 the
answer also rests on the `nsw` / `nuw` flags those folds used: flags
are binding semantics (RangeFold.md), which the VC encoding drops (the
value wraps), so such a fold can settle a check the parts would answer
sat on an execution the flag rules out. The reliance is counted
(`wrap-flags=` on the line, `range_fold.wrap_flags` in the manifest), not
an assumption line. The count is an upper bound: it counts every fold
whose range walk passed a flagged op, whether or not the flag changed
the result. `=check` checks those folds under the flags. The answer names
`range-fold` in `under=` and in the manifest's `discharge.under` when the
fold folded anything.

`--check-inb-range-fold=check` is its paranoid job: the pass inserts
`assert (v == k)` for every fold it would make and turns every bounds
check into an assume (`sea-range-fold{mode=check keep-asserts=true}`),
then every `nsw` / `nuw` flag becomes an assume of no overflow before its
op (`sea-wrap-flags{mode=assume}`), so the folds are checked under the
flags they used and a sat is a wrong fold, not a broken flag; the job
splits and runs those asserts as its parts, one per fold the optimize
stage leaves: up to about three per settled check (its two comparisons
and its null test). An optional job, slow on a large program, as the job
without the fold. Part i assumes
the checks before its fold, as the fold used them, and the bounds checks
after it are cut away with the rest of the cone. An unsat prints
`check-inb.discharges: range-fold under=...`, with the parts'
assumptions, the pointer premises among them (not discharged by this
run). The two runs together give A-INB without the assumption: on an
execution, the first point that fails is either a bounds check (the
normal run: its part holds given the folds before it, which are valid
since no check failed before them) or a fold (this run: it holds given
the checks before it), and each run rests only on points strictly before.
`--check-inb-range-fold=off` gives the job of before.

`check-inb.range-fold: mode=on checks-folded=<n> icmp=<n> addr=<n>
bool=<n> select=<n> assert-facts=<n> wrap-flags=<n> checks=<n>` is
printed when the fold folded something, or with `check` (then `checks=`
is the number of fold asserts, the parts); `checks-folded` is not part
of `folded=` on `check-inb.split:`, so `left=` of `check-inb:` is
`folded=` + `checks-folded=` + `parts=` when the lowering adds no
assert (`checks-folded=` 0 with `check`). A settled check has no line
of its own: the per-assert `folded=split` lines are `--split-asserts`',
which runs no range fold.

Measured (one program of 5,608 bounds checks, a straight-line harness
with assumed offsets): before, the split made 2,605 parts (5,608 less
3,003 the optimize stages removed), 3.0 GB of part files written in
about 400 s before the first part ran; with the fold, `checks-folded=2605`
(`icmp=5208 addr=2603`), no part, 1.0 s.

## Static discharge

Tier (a): an access of constant length through a pointer with a constant
offset into an object of constant size (an alloca or malloc of constant
size, or a global, reached through `ptr.add` of constant offsets and
`ptr.index` of constant indices) gets no assert when the check holds for
those constants. The comparison is the one above, on the same modular
offset. The pass never removes a check it has not proved, and the verdict
does not depend on it (`static=false` / `--check-inb-static=false` keeps
every check).

Two more tiers are planned and not built: reuse a dominating check of the
same pointer and at least the same width, and use integer ranges of the
indices (`sea-range-fold`) against a constant size.

## Splitting: one query per check

`sea-split-asserts` is the counterpart of `sea-merge-asserts` and is not
specific to this job. For a program with k asserts, part i keeps assert i
and turns every other assert into an assume of its condition. Part i ends
right after assert i and keeps only assert i's block and its CFG
ancestors; a conditional branch out of that cone becomes an assume of the
condition that stays in it. An assert that no path reaches gives a part
`assert true`; an assert on a CFG cycle is an error. Part i fails iff an
execution reaches assert i with its condition false, every assert it
passed holding. So the program fails some assert iff some part fails, and
it is safe iff every part is.

This is the assume-guarantee structure the job needs. A part's query uses
the premises of the accesses before its check, each of which passed its
own check (an assume in this part). A rewrite under A-SEP of a load before
the check is justified by those checks. The test `@ag` of
`test/VC/check-inb.mlir` pins it: its second access is in bounds only if
the first is, so the second part is unsat only because it assumes the
first check (`@ag_alone`, the second access alone, is sat).

This is also why the job avoids the circularity of the earlier attempts
(SeaM.md, "Using the A-INB-optimized encoding to prove A-INB is
circular"). Those built a predicate "some access leaves its object" from
the encoding under A-INB, so a rewrite of a later load could remove the
violating execution. Here each check is an assert in the program, placed
before its access: an execution that violates A-INB fails the first
check on its path, and the part of that check contains nothing after it.
`inb-circular.mlir` and `inb-ptrmem.mlir`, which broke the earlier
attempts, give `result: sat` at the out-of-bounds store.

[HYP] The argument needs every premise use in a part to be about accesses
before the part's check. Rules that use the A-INB of a later access do not
apply: the part has no later access. The Ackermann lowering is the known
user of A-INB itself, and the job refuses it.

Each part runs as its own sea-vc process, on the lowered part: it encodes
and solves, and does not lower again. sea-vc's safety flow keeps global
state (the output, the warning summary, the assumption ledger) that each
part needs fresh, and a process per part bounds its memory
(`--mem-limit`) and allows running parts in parallel later.

## Instrument, optimize, lower, unique

Instrumentation, optimization and assertion uniquing (merging or
splitting) are three independent steps. `--lower` combines them one way:
it lowers and then merges every assert into one. The job combines them
differently:

```text
instrument -> optimize -> lower -> optimize -> unique -> optimize each part
```

1. *Instrument*: `sea-apply-tracking`, `sea-lower-box-all`, then
   `sea-check-inb` on the abstract program (static discharge included).
2. *Optimize*: `sccp`, `cse`, `sea-assume-fold`, `canonicalize`, `cse`:
   the folds of `--lower` that are exact with many asserts in the
   program. A check that an earlier check (or assume) implies on every
   path folds to `assert true` and disappears. This is the BMC reading:
   the merged program fails at the first failing assert on a path, so a
   later assert may assume the earlier ones, the same assume-guarantee
   step the split takes. Most checks go here, before any part exists.
3. *Lower*: the memory lowering of `--lower`, once (`sea-drop-fresh-memhavoc`,
   `sea-guard-null-memhavoc`, `sea-lower-tracking`, `sea-lower-fat-pointers`,
   `sea-place-static`, widening and the memory-operation expansions). The
   checks become offset and size arithmetic; placement happens once for
   every part.
4. *Optimize* again: placement made addresses constant. Then the range
   fold (`--check-inb-range-fold`, default on; below), and when it folded
   something the optimize stage once more, which removes the checks it
   settled.
5. *Unique*: `sea-split-asserts` (or `sea-merge-asserts`; or, a hook not
   built yet, groups of g asserts merged within each group: the split's
   `group` parameter, 1 today). The job makes one part at a time
   (`makeSplitAssertsPart`) and runs step 6 on it before the next ("The
   manifest" above); the program goes after the last part: the job reads
   what it reports of it (the counters, the pointer width, the largest
   object) before (docs/agents/rules.md, "IR handles").
6. *Optimize each part*, with the rest of `--lower`: `sea-assume-fold`,
   `sea-merge-asserts` (one assert: a no-op), then the tail
   (`sea-split-wide-access`, `sea-expand-intrinsics`, `canonicalize`,
   `cse`, `sea-prune-edges`, `sea-split-critical-edges`). Inside a part
   the earlier checks are assumes, and only its cone is left, so folds
   blocked before (a possibly unreachable access) may go through. A part
   whose assert folds to true needs no solver.

`lib/Transforms/Passes.cpp` assembles `--lower` from the same stages
(prefix, memory lowering, assume-fold, merge, tail), in the same order,
so its queries do not change. The parts are lowered programs in BMC
form: each part's argv runs sea-vc on it without `--lower` (and without
the options that need `--lower`), with the pointer mode the job resolved
on the input (`--ptr-mode`), so a part does not lower or place again.
What the lowering assumed is the job's to report: `under=` adds the
lowering's own facts (null is address 0, the explicit `*-assume`
warnings, memhavoc(null) as a no-op: checks that pass for null and
memhavocs guarded or dropped for it) to the parts' lines.

Counters: `static` (tier (a)), `folded` (checks removed by the optimize
stages before the split), `parts`, `trivial` (a part whose assert
folded to true after its own optimize: not run, unsat), `to-solve`
(the parts run), and `solve-time` (the parts' solver time, summed)
apart from `time` (wall time of the runs, mostly process and encoding
overhead).

## A-INB and the premises

With placement's disjoint objects, A-INB of every access implies A-SEP and
A-NULL (SeaM.md). It implies A-NOWRAP for accesses at offsets below
2^(w-1): A-NOWRAP reads the offset as a signed number, and an in-bounds
offset of 2^(w-1) or more reads as negative. Only an object of 2^(w-1)
units or more has such offsets. So the job lists `a-nowrap` among the
premises an unsat discharges only when every object is smaller than
2^(w-1) units, w the pointer width. `sea-check-inb` records the size of
the program's largest object as placement sizes it
(`sea.check_inb_largest_object`): a constant size, or for an allocation
of non-constant size the room placement reserves for it (4096 units,
`kPlaceMaxSymbolicSize`; the size is assumed to fit, and `under=` says
so). The program is the one after the box lowering and before the
split, so every part's objects are among its objects. Otherwise the job
warns `check-inb.nowrap-not-implied` with the reason and leaves
`a-nowrap` out (`test/VC/check-inb-nowrap.mlir`: one object of 2^31
units at 32 bits). At 64 bits no placed object is that large.

The two premises also read an access differently. A-INB reads the whole
span of the access, `[off, off + n)`. The A-NOWRAP of the C++ rules
(SeaM.md; used by the stride rules) reads only its start address,
`obj + off`. A-INB is the stronger of the two readings, so its discharge
covers both.

## Not done

- `--split-asserts` does not run the range fold before its split; with
  `--range-fold=on` each part's lowering runs it (a part whose assert it
  settles is `folded=part`), and the parts' `wrap-flags` are summed on
  the `split-asserts.split` line. The job's position would fit too.

- Tiers (b) and (c) of the static discharge.
- Grouping parts, running them in parallel, and stopping at the first
  failure.
- The Ackermann lowering in the job.
- A combined report of this job and the original one.
