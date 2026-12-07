# sea-vc: The lowering and the input form

The details behind the `sea-vc --help` category `lower` and the workflow topics of `sea-vc --agent`, which point here. Sections: the reference text of the area, its commands with their notes, its output lines and jsonl records, and every option of the category with its full description (`--help` shows one line each). [sea-vc reference](index.md) lists the pages.

## Reference

<a id="input-form"></a>INPUT FORM (checked; anything else is an error, never approximated):

```text
  loop-free; one sea.halt; exactly one sea.assert immediately before it;
  no critical edges; sea.cond_br targets distinct. Also: no sea.halt and
  no sea.assert (every path ends in sea.unreachable): statically safe.
```

nsw / nuw flags are binding semantics (a front end that does not trust them strips them: sea-wrap-flags mode=drop). The VC encoding ignores them (the value wraps, as in SeaHorn: an over-approximation); --range-fold=on uses them (counted: vc.range-fold wrap-flags=). sea-wrap-flags turns them into assumes or asserts.

seaimp variables (seaimp.var / get / set, region ops on memory variables, docs/design/SeaImp.md) need --lower: sea-lower-seaimp makes them SSA values right after parsing, one program after the other (a read before any set is the nondet of the var's site; pointers start null); without --lower they are error vc.seaimp.

sea.box.all (a claim over a box of 1-2 i64 indices, docs/design/BoxAll.md) needs --lower: sea-lower-box-all replaces it by its body at one arbitrary index (nondet box.all.\<tag\>.\<d\>, assume t \<u trip count; a box that may be empty is entered only when it is not) where its result reaches sea.assert through i1 sea.and / sea.or only; any other use is an error box-all.use-\<assume\|branch\|negation\|select\|print\|value\> (no unrolling fallback). A box of constant upper bounds (the op folders reduce them to one before sccp: sea.const, arithmetic on constants; nsw / nuw only when they keep the promise) with at most K indices (--box-all-expand=K \<= 1024, untuned default 16) is expanded instead: the body at every index, and-reduced (same polarity rule). Prints vc.box-all: dead= empty= expand-max= expanded= guarded= lowered= nondets=. Use it for claims whose instances are each expensive (a read of a memory through many writes: one index replaces them all); keep a claim whose instances are each matched by an assumption instance (e.g. pairwise distinctness assumed and asserted) as explicit conjunctions: one arbitrary instance hides the match and was measured slower.

sea.box.set (cell p + stride\*t := f(t) for t \< n, a pure integer body; docs/design/BoxSet.md) needs --lower: sea-expand-box-set turns a constant count into one store per cell (arrays and --seam); a symbolic count is error vc.box-set-symbolic, more than 2^16 cells vc.box-set-large (memset's bound; above 1024 a warning). --mem=lambda keeps every set and encodes its definition (any count); a set of a pair-key shadow memory is then error shadow.box-set-pair. --check-inb checks a data memory's set as one range (n == 0 or deref(p, n)); a symbolic count is then error vc.box-set-symbolic (the job runs --seam) until the SeaM term.

## Commands

```text
  sea-vc p.mlir --sink-assumes   # one assume (the conjunction of the
                                 #   assumes on the path) before the assert,
                                 #   instead of one per site (exact; a solver
                                 #   tradeoff: vc.sink-assumes: <n moved>)
  sea-vc p.mlir --lower          # lower first (= sea-opt
                                 #   --sea-vc-lower): tracking markers,
                                 #   fold constants (sccp), scalarize
                                 #   structs; if abstract: tracking and
                                 #   fat-pointer metadata to memories, then
                                 #   place; widen (--widen-memory=k); expand
                                 #   fills into cell stores (with --seam:
                                 #   only those of word / keyed memories;
                                 #   without --lower and --seam a fill is
                                 #   refused: vc.mem-fill; an expansion
                                 #   of more than 2^16 cells is error
                                 #   vc.mem-fill-large, above 1024 a
                                 #   warning; prints
                                 #   vc.expand-mem-fill: expanded= cells=
                                 #   kept= expanded-word-layout=
                                 #   expanded-keyed= expanded-other=); expand
                                 #   symbolic memsets (not with --seam);
                                 #   merge asserts, split wide accesses
                                 #   (kept whole with --seam --seam-wide),
                                 #   expand intrinsics (z3 and bitwuzla
                                 #   keep umulo/smulo: native overflow
                                 #   predicates), split critical edges;
                                 #   cse after sccp, canonicalize + cse
                                 #   before splitting edges (--lower-opt;
                                 #   canonicalize also folds constant
                                 #   assumes / asserts, merges straight
                                 #   blocks, forwards a stored value to a
                                 #   load at the same address)
  sea-vc p.mlir --lower --lower-opt=false  # the lowering without cse /
                                 #   canonicalize: every op stays (A/B of
                                 #   the clean-up)
  sea-vc p.mlir --lower --lower-disable=canonicalize  # leave
                                 #   optimization passes out (sccp, cse,
                                 #   canonicalize, assume-fold,
                                 #   prune-edges;
                                 #   comma-separated): the A
                                 #   side of a pass validation
                                 #   (utils/cover-diff.py). Not
                                 #   sea-drop-fresh-memhavoc: it decides
                                 #   that a fresh memhavoc is no tracked
                                 #   write (a semantics decision)
  sea-vc p.mlir --lower --print-lowered=low.mlir --vcgen-only  # the program
                                 #   the VC encodes, with locations, named
                                 #   as the VC (split selectors, split.*
                                 #   lines) names it; input to sea-vc
                                 #   without --lower (same names)
  sea-vc p.mlir --lower --place-out=p.place  # write the placement (one
                                 #   object per line: name= kind= base=
                                 #   size= align=)
  sea-vc p.mlir --lower --place-in=p.place  # place the objects at the
                                 #   file's bases (another lowering's
                                 #   --place-out), checked as placement
                                 #   does (place.in-*); an object the
                                 #   file does not name is an error
                                 #   (place.in-unplaced), file objects
                                 #   the program lacks are holes. Two
                                 #   lowerings on one file: common objects
                                 #   at the same addresses (cover-diff)
  sea-vc p.mlir --lower --symbolic-size=assert  # assert, not assume,
                                 #   that each allocation of non-constant
                                 #   size fits its room: no
                                 #   assume.symbolic-size-bound; a run that
                                 #   exceeds it is premise.failed (exit 4):
                                 #   bound the size in the harness, or
                                 #   rerun with --max-symbolic-size=<n>
  sea-vc p.mlir --lower --place-slots=none  # the packed placement (each
                                 #   object at its own align, SeaHorn's);
                                 #   the default, aligned, gives each
                                 #   object a power-of-two slot (2^s >
                                 #   room, base a multiple of max(2^s,
                                 #   align)): the bits above s name the
                                 #   object. A verdict differs only if
                                 #   the result depends on address bits
                                 #   above the objects' alignment (one
                                 #   particular layout; so under either
                                 #   placement) or on an out-of-bounds
                                 #   access (packed: the next object;
                                 #   slots: padding; under --seam A-INB
                                 #   excludes it). Not with --place-in or
                                 #   a placed program
  sea-vc p.mlir --lower --place-redzone=<u>  # the free units after
                                 #   every object (default 1, at least 1):
                                 #   one past the end of an object is
                                 #   never in another (placement's
                                 #   postcondition; the slots always had
                                 #   it); more moves objects apart
  sea-vc p.mlir --lower --widen-memory=8 --widen-memory-report  # a remark
                                 #   per memory: widened (and, below k, why
                                 #   not k), or kept as bytes and the first
                                 #   reason (remark: <loc>:
                                 #   sea-widen-memory: ...)
  sea-vc p.mlir --lower --widen-memory=8  # each byte memory whose accesses
                                 #   are all aligned whole words gets the
                                 #   largest word size of 8, 4, 2 it
                                 #   qualifies for (fewer, wider array
                                 #   cells; exact). Prints vc.widen-memory:
                                 #   k= classes= widened-8= widened-4=
                                 #   widened-2= bytes= other=
  sea-vc p.mlir --lower --widen-memory=8 --widen-memory-per-class=false
                                 #   8-byte words only, one word size for
                                 #   the program (the rule before per-class
                                 #   sizes)
  sea-vc p.mlir --lower --ptr-int-idiom  # (off by default) first, a
                                 #   pointer-or-null select written through
                                 #   integers, from_int(select(c, 0,
                                 #   to_int(p))) or from_int(sext(b:i1) &
                                 #   to_int(p)), becomes a pointer select
                                 #   with p's object (sea-ptr-int-idiom);
                                 #   other from_int ops stay. Rests on
                                 #   ptrint-provenance, reported as
                                 #   assume.ptrint-provenance; the pointer
                                 #   mode is classified after it
  sea-vc p.mlir --lower --range-fold=on  # fold a sea.icmp / i1 op /
                                 #   select condition the integer ranges
                                 #   settle (InferIntRangeInterface walk,
                                 #   intersected with the simple bounds
                                 #   `icmp x, C` of dominating assumes;
                                 #   no memory reasoning: a load is a
                                 #   leaf). Off by default (untuned).
                                 #   Prints vc.range-fold: mode= bool=
                                 #   checks= depth-cap= empty= facts=
                                 #   facts-skipped= facts-used= icmp=
                                 #   no-facts= queries= select=
                                 #   wrap-flags= (folds whose walk met an
                                 #   op with nsw / nuw: they use the flag
                                 #   semantics, which the VC encoding
                                 #   over-approximates)
  sea-vc p.mlir --lower --seam --expand-memmove=K  # a memmove of a
                                 #   constant length <= K bytes as copies:
                                 #   loads of every source byte, then
                                 #   stores in address order (exact). For
                                 #   mcopy reads SeaM cannot decide (symbolic
                                 #   destination): Ackermann residue.
                                 #   Pays for short copies (up to ~16
                                 #   bytes measured), loses for long ones
                                 #   (one load + store per byte).
                                 #   Untuned default: 0 (off). Prints
                                 #   vc.expand-memmove: k= expanded= bytes=
                                 #   kept-symbolic= kept-over-k=
                                 #   kept-word-layout= kept-abstract=
                                 #   kept-tracked= kept-companion-mirror=
                                 #   kept-ptr-companion= (K in index
                                 #   units: bytes in byte memories; every
                                 #   memmove kept with --ptr-companion)
```

## Output lines

```text
  vc.assume-fold: uses=<n> by-assume=<n> by-assert=<n> by-edge=<n>
      values=<n> branches=<n> selects=<n> asserts-held=<n>
      asserts-failed=<n> blocks=<n> int-uses=<n> int-values=<n>
      rounds=<n>
                                  (--lower, when it folded a use:
                                  sea-assume-fold, on by default, exact;
                                  uses of an i1 a dominating assume or
                                  assert fixes (its condition, conjuncts,
                                  negations), or every edge into a
                                  dominating block fixes (cond_br %c: 1 on
                                  the true edge, 0 on the false one),
                                  became constants, by-*: by which kind of
                                  fact; branches / selects:
                                  ops whose condition did; asserts-held /
                                  -failed: asserts made 1 (dropped) / 0
                                  (a direct failure); blocks: no
                                  longer reachable, erased by canonicalize;
                                  int-uses / int-values: uses of an
                                  integer x replaced by K under a fact
                                  x == K (icmp eq x, K true or icmp ne
                                  false, same sources and regions; not
                                  pointers or addresses), and distinct x;
                                  rounds: rounds that replaced a use (a
                                  substitution can make a new fact);
                                  off: --lower-disable=assume-fold;
                                  docs/design/AssumeFold.md)
  vc.prune-edges: edges=<n> by-args=<n> dead-target=<n> falsified=<n>
      cond-br=<n> unreachable=<n> blocks=<n> rounds=<n> fold-uses=<n>
                                  (--lower, when it pruned an edge:
                                  sea-prune-edges, on by default, exact for
                                  the safety query, not under --reach
                                  unless --reach-fold-facts;
                                  edges on which no run reaches an assert
                                  or a halt removed: by-args: constant
                                  block arguments make the target's leading
                                  assume 0; dead-target: every path from
                                  the target blocks; falsified: such
                                  argument edges where they are; cond-br:
                                  branches made assume + br; unreachable:
                                  branches made sea.unreachable; blocks: cut
                                  off; rounds: with assume-fold /
                                  canonicalize / cse between them;
                                  fold-uses: folded in those rounds; off:
                                  --lower-disable=prune-edges;
                                  docs/design/PruneEdges.md)
  vc.assumed-branches: branches=<n> selects=<n> values=<n>
                                  (cond_br / select ops left whose condition
                                  an assume fixes: not under the assume, or
                                  the fold is off; only when there is one;
                                  each value is a split.assumed-candidate
                                  of --split-candidates)
  vc.expand-mem-fill: expanded=<n> cells=<n> kept=<n>
      expanded-word-layout=<n> expanded-keyed=<n> expanded-other=<n>
                                  (--lower of a program with sea.mem.fill:
                                  fills expanded into cell stores, the
                                  stores, fills kept as SeaM mfill terms
                                  (--seam: byte memories), and under --seam
                                  the fills expanded by kind of memory)
  vc.widen-memory: bytes=<n> classes=<n> k=<K> other=<n> widened-2=<n>
      widened-4=<n> widened-8=<n>  (--widen-memory=K: memory classes,
                                  widened to each word size, byte memories
                                  kept as bytes, classes that are not byte
                                  memories; widened-<k> per size from max(K, 8) down to 2)
  place.slots: none|aligned|fallback|file   (--lower of an abstract
                                  program: the placement's rule; fallback:
                                  --place-slots=aligned did not fit,
                                  warning place.slots-fallback; file:
                                  --place-in)
  place.objects: <n>  place.slot-bits-max: <s>  place.span-up: <bytes>
  place.span-stack: <bytes>  place.over-aligned: <n>   (the objects placed
                                  but null; the largest slot exponent s =
                                  bitwidth(max(room, 1)); lowest base to
                                  highest end of the non-stack objects and
                                  of the stack objects; objects whose base
                                  is a multiple of a power of two above
                                  their align, from the numerals, not 0
                                  under none either: compare two runs, when
                                  a verdict differs between placements;
                                  these numeric lines are BRUNCH_STAT
                                  place.<key>, place.slots is not)
  vc.box-all: dead=<n> empty=<n> expand-max=<K> expanded=<n> guarded=<n>
      lowered=<n> nondets=<n>     (--lower, a program with sea.box.all:
                                  ops erased unused, constant empty boxes
                                  (true), --box-all-expand, boxes expanded
                                  at every index, boxes entered behind a
                                  non-empty test, ops lowered to one index,
                                  index nondets made;
                                  docs/design/BoxAll.md)
  vc.ptr-load-unwritten: <n>      (--lower, --ptr-meta-root=zero, the
                                  default: n pointer loads from a memory
                                  no pointer store, memset or fill
                                  reaches (roots and memhavoc do not
                                  count); each such
                                  pointer has no object (size 0), so an
                                  assume that it is dereferenceable is
                                  false: warning fat.ptr-load-unwritten,
                                  likely a vacuous harness)
  vc.fold: assume-false=<n> assert-false=<n>   (the lowering folded an
                                  assume / assert of constant false:
                                  warnings fold.assume-false (a proved
                                  check or vacuity, not told apart) and
                                  fold.assert-false, also from
                                  sea-merge-asserts for an assert of
                                  constant 0 that is not the only assert
                                  right before the halt, or has a source
                                  location (SeaHorn's unlocated error
                                  marker `assert false; halt` is not
                                  reported), and from canonicalize for a
                                  merged assert's branch that a later
                                  lowering made constant 0; only if one
                                  fired. Not reported: an assert that
                                  becomes constant only in canonicalize's
                                  own folders (icmp ne x, x); the
                                  verdict still shows it. Counts
                                  of the whole file: every program the
                                  lowering ran on, not only --program's
  vc.statically-safe: no reachable sea.halt ...   (no path reaches the
                                  assertion: it cannot fail; the solver
                                  still answers, unsat)
  vc.goal-constant: true cause=folded|no-assert
                                  (the safety goal was decided before the
                                  solver (folds or no reachable assertion),
                                  not by it: folded = every assertion true
                                  as encoded (the lowering's folds, which
                                  may use the program's facts, or x = x);
                                  no-assert = none in a block a path
                                  reaches (vacuity, vc.statically-safe);
                                  no claim either way that the
                                  answer is the intended one; status
                                  unchanged; not under --reach; match the
                                  key at line start (the cut query's is
                                  unroll-cuts.vc.goal-constant);
                                  BRUNCH_STAT vc.goal-constant true,
                                  vc.goal-constant-cause <c>)
```

## Options

The full descriptions; `sea-vc --help` shows one line each.

- `--lower`: Run the VC lowering pipeline first (sea-opt --sea-vc-lower; lib/Transforms/Passes.cpp): sea-lower-seaimp (seaimp variables; run right after parsing), sea-verify-shadow (the shadow-memory refusals), sea-apply-tracking, sccp, sea-scalarize-structs; for abstract pointers sea-lower-shadow (pair keys of shadow memories), sea-drop-fresh-memhavoc, sea-lower-tracking, sea-lower-fat-pointers, sea-place-static; sea-widen-memory (--widen-memory=k); sea-expand-memset (not with --seam); sea-merge-asserts, sea-split-wide-access (wide accesses kept whole with --seam --seam-wide), sea-expand-intrinsics, sea-split-critical-edges; cse after sccp and canonicalize + cse before splitting edges (--lower-opt)

    Details: run the lowering first (the passes of `sea-opt --sea-vc-lower`): seaimp variables to SSA values ([SeaImp](../../design/SeaImp.md)), constant folding, struct scalarization, placement of abstract objects, memory widening, intrinsics, splitting critical edges

- `--lower-opt`: With --lower: upstream cse after sccp, canonicalize + cse after the lowerings (merge equal values, fold (constant assumes / asserts, straight blocks, a load of a just-stored value), erase dead ops and unreachable blocks; default on; =false keeps every op)
- `--lower-disable=<pass,...>`: With --lower: leave these optimization passes out of the lowering (sccp, cse, canonicalize, assume-fold, prune-edges; comma-separated): a lowering with and without one, compared by utils/cover-diff.py, validates it

    Details: with `--lower`: leave these optimization passes out of the lowering: `sccp`, `cse`, `canonicalize`, `assume-fold` (`sea-assume-fold`, [Assume folding](../../design/AssumeFold.md)), `prune-edges` (`sea-prune-edges`, [Edge pruning](../../design/PruneEdges.md); off under `--reach` unless `--reach-fold-facts`). The lowering without one against the lowering with it validates the pass (`utils/cover-diff.py`, [Pass validation](../gates.md#pass-validation)). `sea-drop-fresh-memhavoc` is refused: it is a semantics decision (a memhavoc of a fresh object is no tracked modification; without it, one after `sea_tracking_on` is)

- `--print-lowered=<file>`: Write the program the VC encodes (after the lowering and every other pass of sea-vc) to this file, with its locations, named as the VC names it: the names of --split / --split-leaves selectors and of the split.\* and other report lines (a nondet result is nd.\<site\> in the VC). The run goes on (--vcgen-only: no solver)
- `--range-fold=<value>`: With --lower: sea-range-fold before the final canonicalize: a sea.icmp, i1 and / or / xor or select condition that the integer ranges settle, with the simple bounds of dominating sea.assume ops, is folded (docs/design/RangeFold.md); prints vc.range-fold. Untuned default: off
    - `=off`: not run (default)
    - `=on`: fold
    - `=check`: the paranoid job: assert every fold instead, drop the program's asserts; unsat = every fold valid

    Details: with `--lower`: fold comparisons, i1 ops and select conditions that integer ranges settle under dominating assume bounds (`sea-range-fold`, [Range folding](../../design/RangeFold.md)); `check` asserts every fold instead (the paranoid job); off by default (untuned)

- `--expand-memmove=<K>`: With --lower: a sea.memmove of a constant length \<= K index units (bytes for byte-addressed memories) becomes loads of every source cell, then stores in address order (sea-expand-small-memmove; exact, overlap included; K \<= 1024). Every memmove is kept with --ptr-companion; a fat-pointer companion memmove is expanded only with its data memmove. For --seam, whose memmove term (mcopy) leaves Ackermann residue when the range test is undecided; prints vc.expand-memmove. Untuned default: 0 (off)

    Details: with `--lower`: a memmove of a constant length $\le K$ index units (bytes in byte memories; $K \le 1024$) becomes loads of every source cell, then stores in address order (`sea-expand-small-memmove`, exact; kept with `--ptr-companion`; a fat-pointer companion memmove only with its data memmove; [Short memmoves as copies](../../design/SeaM-memops.md#short-memmoves-as-copies-expand-memmovek)); for `--seam` reads whose range test stays open; prints `vc.expand-memmove`; pays for short copies, loses for long ones: 0 (off) by default (untuned)

- `--box-all-expand=<K>`: With --lower: a sea.box.all whose upper bounds are constants and whose trip count (the product over its dimensions) is at most K is expanded: the body at every index, and-reduced (exact); larger or symbolic boxes get one nondet index. The polarity rule is the same for both. 0: never. Prints vc.box-all expanded= (docs/design/BoxAll.md). Untuned default

    Details: with `--lower`: a `sea.box.all` whose upper bounds are constants (the op folders reduce them to one before sccp: `sea.const`, arithmetic on constants, with `nsw` / `nuw` only when the constants keep the promise; not block arguments) and whose trip count is at most $K$ ($K \le 1024$) is expanded (the body at every index, and-reduced; exact); others get one nondet index; the same polarity rule for both; 0: never; prints `vc.box-all` `expanded=`; default 16 (untuned, [sea.box.all](../../design/BoxAll.md#expansion-of-small-boxes))

- `--place-out=<file>`: With --lower: write the placement of the program's objects (sea-place-static place-out) to this file, one object per line, for another lowering's --place-in

    Details: with `--lower`: write the placement of the program's objects to a file, one object per line ([Placement files](../../reference/output-formats.md#placement-files))

- `--place-in=<file>`: With --lower: place the objects at the bases of this file (written by --place-out; sea-place-static place-in), checked as placement does; an object the file does not name is an error (place.in-unplaced)

    Details: with `--lower`: place the objects at the bases a `--place-out` file gives, checked as placement does; an object the file does not name is an error (`place.in-unplaced`). Two lowerings that share a file put their common objects at the same addresses

- `--symbolic-size=<assume|assert|refuse>`: With --lower, an abstract program: how placement bounds an allocation of non-constant size, which gets --max-symbolic-size units of room: assume (default; `assume.symbolic-size-bound: allocs=<n> room=<r>`, warning place.symbolic-size-assume), assert (a premise assert: a run whose size exceeds the room fails it, `premise.failed:`, exit 4; nothing assumed) or refuse (an error, place.symbolic-size-refused)
- `--max-symbolic-size=<N>`: With --lower, an abstract program: the units of room placement reserves for an allocation of non-constant size (default 4096, SeaHorn's; not tuned)
- `--place-slots=<aligned|none>`: With --lower, an abstract program: aligned (default; each object owns a power-of-two slot 2^s \> its room, its base a multiple of max(2^s, align); same order and windows; if the slots do not fit, the plain placement with the warning place.slots-fallback) or none (each object at its own align, packed). Given explicitly, not with --place-in. The placement is reported as place.\* lines

    Details: with `--lower`, an abstract program: `aligned` (default) gives each object a power-of-two slot, 2^s > its room, its base a multiple of max(2^s, align), in the same order and windows; `none` places each object at its own alignment, packed as SeaHorn does, plus the redzone (`--place-redzone`) after each object (the default before, then without the redzone). If the slots do not fit, every object is placed as with `none`, with the warning `place.slots-fallback`. Given explicitly, not with `--place-in` (the file gives the bases) nor on a program placed already (error `vc.place-slots-placed`). Reported as `place.*` lines ([Placement files](../../reference/output-formats.md#placement-files))

- `--place-redzone=<units>`: With --lower, an abstract program: the units of free address space placement leaves after every object (default 1, at least 1): the one-past-the-end address of an object is never in another object (sea-place-static's postcondition; a --place-in file without it is an error, place.in-redzone). The aligned slots always had 1 unit; larger values move objects apart and shrink the largest object that fits

    Details: with `--lower`, an abstract program: the free address space placement leaves after every object, at least 1 (default 1): the one-past-the-end address of an object is never in another object (placement's postcondition). The aligned slots always left at least 1 unit, so the default changes only `--place-slots=none` placements; a larger value moves objects apart and shrinks the largest object that fits. A `--place-in` file with a smaller gap is an error (`place.in-redzone`): a `--place-out` file written with `--place-slots=none` before the redzone existed (adjacent objects) is refused now

- `--widen-memory=<uint>`: With --lower: give each byte memory whose accesses are all aligned whole words the largest word size \<= k (k, k/2, ..., 2) it qualifies for (sea-widen-memory; k a power of two)

    Details: with `--lower`: each byte memory becomes a word memory of the largest size among $k$, $k/2$, ..., 2 bytes for which all its accesses are aligned whole words; counters in `vc.widen-memory`

- `--widen-memory-per-class`: With --widen-memory=k: choose the word size per memory among k, k/2, ..., 2 (default); false: k only, one word size for the program
- `--widen-memory-report`: With --widen-memory: a remark per memory, widened or kept as bytes and why (the first reason found)
- `--sink-assumes`: Before the VC: replace every sea.assume by one assume of the conjunction of the assumes on the path, right before the final assert (sea-sink-assumes, SeaHorn's UnifyAssumes; exact). A solver heuristic tradeoff, not tuned (on TX-PARSE: Yices' median over seeds 2-3x faster, z3 mixed); prints vc.sink-assumes: \<n moved\>. default: off

    Details: experimental: replace the program's assumes by one assume of their conjunction on the path, before the assertion (exact in BMC form); a solver tradeoff, off by default

- `--ptr-int-idiom`: Run sea-ptr-int-idiom on the input first: a choice between a pointer and null written through integers (from\_int(select(c, 0, to\_int(p))), from\_int(sext(b) & to\_int(p))) becomes a pointer select, with p's object. Rests on the named assumption ptrint-provenance (reported: assume.ptrint-provenance: select=\<n\> mask=\<n\>); the pointer mode is classified after it. Off by default

    Details: run `sea-ptr-int-idiom` on the input first: a choice between a pointer and null written through integers (`from_int(select(c, 0, to_int(p)))`, `from_int(sext(b) & to_int(p))` with `b` an `i1`) becomes a select of pointers, with `p`'s object; other `sea.ptr.from_int` ops stay. Rests on the assumption `ptrint-provenance` (`assume.ptrint-provenance: select=<n> mask=<n>`, [the pointer sort](../../design/PtrSort.md#removing-the-ptr-int-idiom)); `--ptr-mode=auto` classifies the rewritten program. Off by default

- `--addr0-is-null`: The named assumption addr0-is-null (default on) in the replays only: address 0 is the null pointer (zero bytes loaded as a pointer are null, null's bytes as an integer 0, ptr.to\_int of null 0; `assume.addr0-is-null: uses=<n>` when relied on); =false: such a replay stops. The VC identifies null with address 0 either way (placement; `assume.addr0-is-null: vc`, warning vc.addr0-is-null-off)

    Details: the replays only, without the named assumption that address 0 is null (default on). The VC identifies null with address 0 either way (placement; `assume.addr0-is-null: vc`), and sea-vc warns `vc.addr0-is-null-off`

- `--memhavoc-null=<value>`: sea.memhavoc of the null pointer in an abstract program, in the lowering (sea-drop-fresh-memhavoc, sea-guard-null-memhavoc) and the replays: noop (default; an open semantics decision, counted as `assume.memhavoc-null-noop: uses=<n>`, warning interp.memhavoc-null-noop) or error (a memory-safety error, as any access through null)
    - `=noop`: a no-op
    - `=error`: a memory-safety error

    Details: `sea.memhavoc` of the null pointer: a no-op (default; in the lowering, `sea-drop-fresh-memhavoc` drops the memhavocs of fresh objects whose pointer may be null and `sea-guard-null-memhavoc` guards every other memhavoc whose pointer may be null, both counted in `assume.memhavoc-null-noop: vc sites=<n>`, and in the replays, counted and warned) or a memory-safety error (no drop, no guard: such a memhavoc stays and the VC havocs from address 0)
