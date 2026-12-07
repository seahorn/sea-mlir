# sea-vc: Discharge jobs and named assumptions

The details behind the `sea-vc --help` category `checks` and the workflow topics of `sea-vc --agent`, which point here. Sections: the reference text of the area, its commands with their notes, its output lines and jsonl records, and every option of the category with its full description (`--help` shows one line each). [sea-vc reference](index.md) lists the pages.

## Commands

```text
  sea-vc p.mlir --lower --check-align      # discharge jobs of trusted
  sea-vc p.mlir --lower --check-ptr-index  #   front-end facts: assert every
                                 #   `align` / every used GEP no-wrap
                                 #   promise, drop the program's asserts;
                                 #   unsat = they hold (one job at a time)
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
                                 #   --ro-arrays=uf (check-inb.solver:)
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
  sea-vc p.mlir --lower --range-fold=check  # its paranoid job: assert
                                 #   every fold instead, drop the
                                 #   program's asserts; unsat = every
                                 #   fold valid (docs/design/RangeFold.md)
```

## Output lines

```text
  check-inb: checks= static= left= zero-length=
                                  (--check-inb: the bounds checks, those
                                  proved statically, those left, ranges of
                                  constant length 0)
  check-inb.solver: <name> (<reason>) ro-arrays=<mode> (<reason>)
                                  (--check-inb: the parts' solver: --solver=
                                  wins; else z3 if a z3-only option is
                                  given (--z3-tactic ...: reason is the
                                  option); else yices if the binary has it
                                  (default), else z3 (no yices in this
                                  build). z3 gets --ro-arrays=uf unless
                                  given; with --z3-logic without UF,
                                  --ro-arrays=array (reason --z3-logic),
                                  or the job is refused when the logic has
                                  no arrays either (check-inb.z3-logic).
                                  The lowering follows it.)
  check-inb.split: folded= parts= trivial= to-solve=
                                  (checks the optimize stages removed
                                  before the split; parts; parts folded to
                                  true in their own optimize; parts run)
  check-inb.ptr-meta: addr=check checked= unchecked= aligned-ptr-writes=
                                  (--ptr-meta-addr=check: the bounds checks
                                  of loaded pointers that check the
                                  metadata's address; the program's own
                                  sea.ptr.base / dereferenceable of loaded
                                  pointers, which do not: under= then names
                                  ptr-meta-intact; the pointer stores and
                                  memmoves of pointer memory whose align
                                  (trusted) says they cover whole pointer
                                  cells; under= names ptr-int-copy-inb as
                                  in assume.ptr-int-copy-inb.
                                  --ptr-meta-root=zero (default): followed
                                  by root=zero int-writes=
                                  partial-ptr-writes= intact=syntax|assumed
                                  (syntax when both are 0: the unchecked
                                  queries need no ptr-meta-intact)
                                  unwritten-loads= (the pointer loads
                                  warned fat.ptr-load-unwritten: a
                                  discharge that needs an assume about
                                  such a pointer is vacuous there); also
                                  with addr=off when there are unchecked
                                  queries)
  check-inb-dir: <path>           (a kept job directory: --check-inb-dir,
                                  --check-inb-keep, --vcgen-only)
  check-inb.manifest: <path> parts=<k>
                                  (--check-inb --vcgen-only: parts and
                                  manifest written, none run)
  check-inb.part: <i> id= at= result= status= time= [solve-time=]
                  [fail-at=] [error=<kind>]   (one per part, as it ends)
  check-inb.part-error: <i> <first error line>  (a part that failed)
  premise.failed: <name> size= room= at= part=<i>   (after a part with
                                  result=premise-failed: its run failed a
                                  premise assert, --symbolic-size=assert;
                                  the job then exits 4, also with a sat
                                  part, and says result: unknown)
  check-inb.parts: total= unsat= sat= unknown= other= skipped= premise=
                  median-time= max-time= solve-time= time=
  check-inb.part-diags: none | <kind>=<parts> ...
  check-inb.discharges: a-inb a-sep a-null [a-nowrap] | none
                  under=<name>,... | none   (the premises an unsat
                                  discharges; under= the assumptions the
                                  result rests on; docs/design/CheckInb.md)
  assume.ptrint-provenance: select=<n> mask=<n>   (--ptr-int-idiom: the
                                  pointer selects written through integers
                                  rewritten, by form; each result has the
                                  object of the pointer behind the integer,
                                  an assumption no check discharges)
  assume.ptr-meta-intact: unchecked=<n> loads=<n>   (the fat-pointer
                                  lowering: n sea.ptr.base / dereferenceable
                                  of pointers loaded from memory read the
                                  cell's metadata without checking that it
                                  belongs to the loaded address; an integer
                                  store or a partial pointer store over a
                                  pointer leaves the old one; with
                                  --ptr-meta-root=free a cell no pointer
                                  was stored to has a free one.
                                  --ptr-meta-addr=check checks it for the
                                  --check-inb bounds checks)
  vc.ptr-meta-root: zero intact=syntax unchecked=<n> aligned-ptr-writes=<n>
                                  (--ptr-meta-root=zero, the default: a
                                  cell no pointer was stored to has
                                  metadata 0, and the program has no
                                  integer write and no partial pointer
                                  write into a pointer-holding memory: the
                                  n queries need no ptr-meta-intact. The
                                  rule relies on the trusted align of the
                                  aligned-ptr-writes pointer stores and
                                  memmoves that cover whole pointer cells)
  assume.ptr-int-copy-inb: checked=<n> int-loads=<n> partial-ptr-writes=<n>
                                  (--ptr-meta-addr=check: n bounds checks
                                  compared a loaded pointer's address with
                                  its metadata's; they rest on pointer
                                  bytes that reach another pointer's cell
                                  other than whole coming from pointers in
                                  their object or one past their end. Made
                                  with int-loads integer loads from a
                                  pointer-holding memory and an integer
                                  write into one, or partial-ptr-writes
                                  pointer stores / memmoves into one that
                                  may cover part of a stored pointer (no
                                  align or align below the pointer's size,
                                  or a memmove length that is not a
                                  constant multiple of it); not
                                  discharged)
  assume.unroll-bound: cuts=<m> bound=<k> [at=<head>:<k>,...]
                                  (m > 0: --unroll=k left m cut
                                  blocks, counted as sea-unroll made them,
                                  before the lowering's folds: an unsat
                                  holds only for executions in which every
                                  loop head runs at most k times per
                                  context (at=: the loops with a bound of
                                  their own, --unroll-at /
                                  --unroll-bounds); it may be vacuous when every
                                  execution reaches a cut. Read from the
                                  program's sea.unroll attribute, so a
                                  dumped unrolled program reports it too;
                                  every job prints it (--check-inb also in
                                  under=; --smt2 / --split-smt2 queries
                                  start with `; sea.assume unroll-bound
                                  cuts=<m> bound=<k>`). Discharged by
                                  --unroll-check-cuts, which drops it)
  assume.memhavoc-null-noop: vc sites=<n>   (n > 0: --lower of an abstract
                                  program guarded or dropped n memhavocs
                                  whose pointer may be null: guarded
                                  (sea-guard-null-memhavoc), the VC runs
                                  them only when it is not null, as the
                                  interpreter; dropped
                                  (sea-drop-fresh-memhavoc), the object is
                                  fresh; --memhavoc-null=error: neither,
                                  the VC havocs from address 0)
  assume.memhavoc-null-noop: uses=<n>   (after replay.original or
                                  seam.inb-violation, n > 0: memhavocs of
                                  null its run executed as no-ops, an open
                                  semantics decision; BRUNCH_STAT
                                  assume.memhavoc-null-noop-uses;
                                  --memhavoc-null=error: a memory-safety
                                  error)
  assume.addr0-is-null: uses=<n>   (after replay.original, n > 0: steps
                                  of its run that rested on the named
                                  assumption addr0-is-null, address 0 is
                                  null: zero bytes loaded as a pointer,
                                  null's bytes as an integer, ptr.to_int
                                  of null; --addr0-is-null=false: they
                                  stop the run, undetermined)
  assume.addr0-is-null: vc null-uses=<n>   (--lower: placement puts the null
                                  object at address 0, so the VC
                                  identifies null with address 0; n: the
                                  uses of its segment. A fact about the
                                  target, discharged by no check; the
                                  replays' own uses: `uses=<n>` lines)
  assume.a-sep: seam=<n> [drop-fresh-memhavoc=<m>]
  assume.a-null: seam=<n>
  assume.a-nowrap: seam=<n>       (--seam with the premises: the SeaM
                                  rewrites that rest on each named premise,
                                  0: the answer does not; A-SEP: no cell is
                                  accessed through two different objects in
                                  one execution; A-NULL: no access of
                                  positive width through an object of size
                                  0, such as null; A-NOWRAP: an access
                                  address base + offset does not wrap. A
                                  bounds check of the program (A-INB)
                                  discharges all three.
                                  drop-fresh-memhavoc=<m>, m > 0: --lower of
                                  an abstract program dropped m memhavocs of
                                  fresh objects whose no-op rests on A-SEP:
                                  a run through the memhavoc may access the
                                  memory as it was before it (any pointer,
                                  any order), or its range is not provably
                                  in its object; also without --seam and
                                  with --seam-premises=0, then the only
                                  field)
  assume.a-inb: narrow-reads=<n> narrow-pairs=<m>   (--narrow-offsets, on:
                                  n reads whose index was narrowed rest on
                                  the A-INB of their access (each stays in
                                  its object), m pairs of them compared at
                                  k bits; a bounds check of the program
                                  discharges it)
  assume.memset-bound: count=<n> bound=<K>   (n > 0: --lower without --seam
                                  expanded n symbolic-length memsets /
                                  memmoves with assume(len <= K), counted
                                  where sea-expand-memset made them (the
                                  program attribute sea.memset_bound: it
                                  may include bounds a later fold proved
                                  redundant or whose memset the lowering
                                  erased); an unsat holds only for lengths
                                  <= K; K the largest bound; with --smt2 on
                                  stderr)
  assume.symbolic-size-bound: allocs=<n> room=<r>   (n > 0: --lower of an
                                  abstract program placed n allocations of
                                  non-constant size in r units of room each
                                  (--max-symbolic-size) with assume(size
                                  <= r), counted at placement (the program
                                  attribute sea.symbolic_size_bound): it
                                  may include bounds a later fold proved
                                  redundant or whose allocation the
                                  lowering erased; an unsat holds only
                                  for sizes <= r (--symbolic-size=assume,
                                  the default; =assert asserts it instead
                                  and records nothing)
```

## jsonl records

Kind, then fields (`--format=jsonl`).

```text
  check-inb     (--check-inb) checks, static, left, zero_length
  check-inb.solver solver, reason (default | --solver | --z3-<option> | no
                yices in this build), ro_arrays (uf | array),
                ro_arrays_reason (default | --ro-arrays | --z3-logic)
  check-inb.split folded (checks the optimize stages removed before the
                split), parts, trivial (folded to true in their own
                optimize: not run), to_solve
  check-inb.ptr-meta addr (off | check), checked, unchecked,
                aligned_ptr_writes, [root, int_writes, partial_ptr_writes,
                intact, unwritten_loads] (--ptr-meta-addr=check, or
                unchecked queries with --ptr-meta-root=zero)
  check-inb-dir path (a kept job directory: --check-inb-dir,
                --check-inb-keep, --vcgen-only)
  check-inb.manifest path, parts (--check-inb --vcgen-only: the parts and
                manifest.json written, none run; result: none)
  check-inb.part part, id, at, result, status, time, [solve_time],
                [fail_at], [error] (a failed part: its error kind, `-`
                without one); one per part, as it ends
  check-inb.part-error part, message (a failed part's first error line)
  check-inb.parts total, unsat, sat, unknown, other, skipped, premise,
                median_time, max_time, solve_time (summed over the parts),
                time
  check-inb.part-diags one field per diagnostic kind of the parts' stderr:
                the number of parts that reported it
  check-inb.discharges premises (`a-inb a-sep a-null[ a-nowrap]` or `none`;
                a-nowrap only when every object is below 2^(w-1) units),
                under (the assumptions the result rests on: the parts'
                assume.* names in effect but the discharged premises,
                addr0-is-null (the job's placement), the job's *-assume
                warning kinds, memhavoc-null-noop when a check passed for
                null or a memhavoc was guarded for it, ptr-meta-intact /
                ptr-int-copy-inb when a check rests on the loaded
                pointer metadata; comma-separated, or `none`)
  premise       status (failed), name, [size, room] (null: not found), at
                [at_inlined] [at_name] (premise.failed), [part] (--check-inb)
```

## Options

The full descriptions; `sea-vc --help` shows one line each.

- `--check-inb`: With --lower, --seam and --ackermannize=off, on an abstract program: the A-INB discharge job: a bounds check before every access (sea-check-inb), the program's asserts dropped, one part per check left (sea-split-asserts, the earlier checks assumed), each part an ordinary safety query in a process of its own; unsat = every access stays in its object (within the bound). docs/design/CheckInb.md
- `--check-inb-dir=<dir>`: With --check-inb: keep each part (part-\<i\>.mlir) and its output (part-\<i\>.jsonl, part-\<i\>.err) in this directory (default: a temporary one, removed)
- `--check-inb-static`: With --check-inb: the static discharge of checks proved with constants (tier (a); default on; off: every check is a part)
- `--check-inb-keep`: With --check-inb: keep the temporary job directory (parts, manifest.json, outputs) and print its path (check-inb-dir: \<path\>); for debugging
- `--check-inb-max-time=<s>`: With --check-inb: start no part after this many seconds (0: no limit); the parts not run are skipped, the verdict unknown
- `--check-align`: With --lower: the A-ALIGN discharge job: assert every `align` promise of a load / store / memset / memmove (after placement, before widening), drop the program's own asserts; unsat = every promise holds (within the bound)
- `--check-ptr-index`: With --lower: the paranoid job of the trusted GEP flags: assert the no-wrap promise (P1-P3) of every inbounds / nusw / nuw sea.ptr.index at the accesses that use it, drop the program's own asserts; unsat = every used promise holds (within the bound). Not with --check-align (docs/design/PtrIndex.md section 6)
- `--check-ptr-index-assume-asserts`: Diagnostic for --check-ptr-index, never a discharge: the program's asserts become assumes (circular with the main job)
