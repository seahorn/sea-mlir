# sea-vc: The lowering and the input form

The details behind the `sea-vc --help` category `lower` and the workflow topics of `sea-vc --agent`, which point here. Sections: the reference text of the area, its commands with their notes, its output lines and jsonl records, and every option of the category with its full description (`--help` or the help page shows one line each). [sea-vc reference](index.md) lists the pages.

## Reference

<a id="input-form"></a>INPUT FORM (checked; anything else is an error, never approximated):

```text
  loop-free; one sea.halt; exactly one sea.assert immediately before it;
  no critical edges; sea.cond_br targets distinct. Also: no sea.halt and
  no sea.assert (every path ends in sea.unreachable): statically safe.
```

nsw / nuw flags are binding semantics (a front end that does not trust them strips them: sea-wrap-flags mode=drop). The VC encoding ignores them (the value wraps, as in SeaHorn: an over-approximation); --range-fold=on uses them (counted: vc.range-fold wrap-flags=, an upper bound: every fold whose range walk passed a flagged op, whether or not the flag changed the result). sea-wrap-flags turns them into assumes or asserts.

<a id="speed-passes"></a>SPEED: a client that needs speed runs the MLIR-to-MLIR passes, in particular `--range-fold=on` on the normal lowering (it stays off by default). It folds a `sea.icmp`, an i1 op, a select condition or an address compare that the integer ranges settle, with the simple bounds of the dominating assumes and asserts as facts, so branches, selects and Ackermann constraints that depend on them disappear before the VC is built. It rests on no premise except the counted `nsw` / `nuw` flags (`vc.range-fold: wrap-flags=`, an upper bound). `sea-vc p.mlir --lower --range-fold=check` checks the folds the same run would make, under the flags: unsat means every fold is valid ([Range folding](../../design/RangeFold.md)).

The module holds sea.program ops, sea.func macros (docs/design/PureFunctions.md), sea.lemma lemmas (docs/design/Lemmas.md) and seaimp.proc procedures (docs/design/Procedures.md); any other top-level op is error input.top-level-op. Procedures are inlined first, right after parsing and linking (sea-inline-procs: each seaimp.call a copy of the procedure's lowered body, located callsite(<procedure op> at <call>), its sites fresh program sites numbered after the program's largest; the procedures dropped), before the axioms, the lemmas, the macros and any copy kept for --replay-original; sea-run does the same. Lemmas are lowered next, before the macro inlining (sea-lower-lemmas): each sea.apply becomes assert requires / assume ensures, and every program gets each lemma's obligation as a branch, so one run checks them all (`lemmas:` line; --check-inb, --check-align and --check-ptr-index, which drop the program's asserts, lower each application to assume (requires => ensures) with no obligation branch instead, sea-lower-lemmas{mode=assume-implication}: their answers rest on the obligations, assume.lemma-obligations, checked by the program's own run; --recover-asserts refuses lemmas, and the three check jobs a program lowered before (sea.lemmas), lemma.job; --reach runs on the lowered program, its unreachable answers resting on the obligations, assume.lemma-obligations; lemmas need --lower, lemma.lower; under --split-asserts-only, split-asserts.under lists lemma.<L> for each obligation not checked whole). An axiom (sea.lemma @A axiom, no body; docs/design/Lemmas.md, "Axioms") has no obligation: each application asserts its requires (apply.A.k.requires, the call site's obligation as for a theorem; none when requires is the constant true, none under the jobs that drop asserts), then one assume of !requires | !when | ensures, the instance of the fact requires & when -> ensures (when: the axiom's guard region, absent = true) marked sea.axiom, a local assume at the application (the mark is bookkeeping: assume.uf-axiom; --sink-assumes leaves instances in place); axioms marked `trigger` get an application after each application of their function (--uf-instantiate=unary, the default: sea-inline-calls, then sea-instantiate-axioms, before the lemmas are lowered; uf.instances: lines). Macros may come from side files, --link=<file> (repeatable; --agent=solve, docs/agents/sea-vc/solve.md), linked right after parsing. sea-vc inlines every sea.call (sea-inline-calls) in every program after the procedures are inlined and the lemmas lowered, before any other step: the lowering, the summaries, the unrolling and --replay-original see the macros' ops, located callsite(<macro op> at <call>), so assert-at and prints name the macro with inlined-at= the call.

seaimp variables (seaimp.var / get / set, region ops on memory variables, docs/design/SeaImp.md) need --lower: sea-lower-seaimp makes them SSA values right after parsing, one program after the other (a read before any set is the nondet of the var's site; pointers start null); without --lower they are error vc.seaimp.

sea.box.all (a claim over a box of 1-2 i64 indices, docs/design/BoxAll.md) needs --lower: sea-lower-box-all replaces it by its body at one arbitrary index (nondet box.all.\<tag\>.\<d\>, assume t \<u trip count; a box that may be empty is entered only when it is not) where its result reaches sea.assert through i1 sea.and / sea.or only; any other use is an error box-all.use-\<assume\|branch\|negation\|select\|print\|value\> (no unrolling fallback). A box.all assumption over a root input memory (a precondition) is instantiated by sea-opt --sea-instantiate-assumes='manifest=<file>' before sea-vc: its instances at the cells the program reads, and a manifest that labels each assumption complete (a sat is a run of the source) or incomplete (docs/design/LoopWriteRules.md, 5.6). A box of constant upper bounds (the op folders reduce them to one before sccp: sea.const, arithmetic on constants; nsw / nuw only when they keep the promise) with at most K indices (--box-all-expand=K \<= 1024, untuned default 16) is expanded instead: the body at every index, and-reduced (same polarity rule). Prints vc.box-all: dead= empty= expand-max= expanded= guarded= lowered= nondets= [witness=]. With --merge-witnesses the index goes into the claim instead of an assume and the indices of all claims share one nondet (docs/design/WitnessMerge.md). Use it for claims whose instances are each expensive (a read of a memory through many writes: one index replaces them all); keep a claim whose instances are each matched by an assumption instance (e.g. pairwise distinctness assumed and asserted) as explicit conjunctions: one arbitrary instance hides the match and was measured slower. What is supported, refused and why, with examples: [Quantified claims](../../guide/quantifiers.md).

sea.box.set (cell p + stride\*t := f(t) for t \< n, a pure integer body; docs/design/BoxSet.md) needs --lower: with arrays (the default) sea-expand-box-set turns a constant count into one store per cell and a symbolic count is error vc.box-set-symbolic; any expansion of more than 2^16 cells is vc.box-set-large (memset's bound; above 1024 a warning). --mem=lambda keeps every set and encodes its definition (any count), --seam keeps the sets of shadow memories (pointer-indexed ones over pair keys, the count clamped by sea-lower-shadow) and of exact data memories with a 64-bit index or a key index as one mgen term, constant counts too (--seam-box-set=all, the default; =symbolic expands a constant count); a set mgen does not take is expanded (constant count) or error vc.box-set-symbolic; arrays and --seam-box-set=symbolic expand a pointer-indexed shadow set after sea-lower-shadow, over its pair keys (its offsets do not wrap); a set on a hand-written key whose run may carry into its base is error shadow.key-step. --check-inb checks a data memory's set as one range (n == 0 or deref(p, n); stride 1, one-unit cells, 64-bit pointers, else error check-inb.unsupported), then lowers it as --seam does (the job runs --seam; docs/design/BoxSet.md, Encodings); shadow sets get no check.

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
                                 #   prune-edges, normalize-bool;
                                 #   comma-separated): the A
                                 #   side of a pass validation
                                 #   (utils/cover-diff.py, source
                                 #   checkout). Not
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
                                 #   op with nsw / nuw: an upper bound of
                                 #   the folds that used the flag
                                 #   semantics, which the VC encoding
                                 #   over-approximates; =check checks the
                                 #   folds under the flags)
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

The lines of this area; what each means is in [Output formats and exit codes](../../reference/output-formats.md):

- [`vc.assume-fold`](../../reference/output-formats.md#text)
- [`vc.prune-edges`](../../reference/output-formats.md#text)
- [`vc.assumed-branches`](../../reference/output-formats.md#text)
- [`vc.expand-mem-fill`](../../reference/output-formats.md#text)
- [`vc.widen-memory`](../../reference/output-formats.md#text)
- [`place.slots`](../../reference/output-formats.md#text)
- [`place.objects`](../../reference/output-formats.md#text)
- [`place.span-stack`](../../reference/output-formats.md#text)
- [`vc.box-all`](../../reference/output-formats.md#text)
- [`vc.merge-witnesses`](../../reference/output-formats.md#text)
- [`vc.ptr-load-unwritten`](../../reference/output-formats.md#text)
- [`vc.fold`](../../reference/output-formats.md#text)
- [`vc.statically-safe`](../../reference/output-formats.md#text)
- [`vc.goal-constant`](../../reference/output-formats.md#text)

## Options

The full descriptions; `sea-vc --help` (the main ones) or `sea-vc --help-page=<category>` shows one line each.

- `--lower`: Run the VC lowering pipeline first (`sea-opt --sea-vc-lower`; lib/Transforms/Passes.cpp): `sea-lower-seaimp` (seaimp variables to SSA values, [SeaImp](../../design/SeaImp.md); run right after parsing), `sea-verify-shadow` (the shadow-memory refusals), `sea-apply-tracking`, sccp, `sea-normalize-bool` (the i1 normal forms, [Fact folds, K8](../../design/FactFolds.md#i1-normal-forms-k8)), `sea-scalarize-structs`; for abstract pointers `sea-lower-shadow` (pair keys of shadow memories), `sea-drop-fresh-memhavoc`, `sea-lower-tracking`, `sea-lower-fat-pointers`, `sea-place-static` (placement of abstract objects); `sea-widen-memory` (`--widen-memory=k`); `sea-expand-memset` (not with `--seam`); `sea-merge-asserts`, `sea-split-wide-access` (wide accesses kept whole with `--seam --seam-wide`), `sea-expand-intrinsics`, `sea-split-critical-edges`; cse after sccp and canonicalize + cse before splitting edges (`--lower-opt`)
- `--lower-opt`: With --lower: upstream cse after sccp, canonicalize + cse after the lowerings (merge equal values, fold (constant assumes / asserts, straight blocks, a load of a just-stored value), erase dead ops and unreachable blocks; default on; =false keeps every op)
- `--lower-disable=<pass,...>`: With `--lower`: leave these optimization passes out of the lowering (comma-separated): `sccp`, `cse`, `canonicalize`, `assume-fold` (`sea-assume-fold`, [Assume folding](../../design/AssumeFold.md)), `prune-edges` (`sea-prune-edges`, [Edge pruning](../../design/PruneEdges.md); off under `--reach` unless `--reach-fold-facts`), `normalize-bool` (`sea-normalize-bool`, the early run of the i1 normal forms, [Fact folds, K8](../../design/FactFolds.md#i1-normal-forms-k8); canonicalize still applies them later). The lowering without one against the lowering with it, compared by `utils/cover-diff.py` (in a source checkout), validates the pass ([Pass validation](../gates.md#pass-validation)). `sea-drop-fresh-memhavoc` is refused: it is a semantics decision (a memhavoc of a fresh object is no tracked modification; without it, one after `sea_tracking_on` is)
- `--print-lowered=<file>`: Write the program the VC encodes (after the lowering and every other pass of sea-vc) to this file, with its locations, named as the VC names it: the names of --split / --split-leaves selectors and of the split.\* and other report lines (a nondet result is nd.\<site\> in the VC). The run goes on (--vcgen-only: no solver)
- `--range-fold=<value>`: With `--lower`: `sea-range-fold` before the final canonicalize: a `sea.icmp`, i1 and / or / xor or select condition or address compare (a pointer's null test) that the integer ranges settle, with the simple bounds of dominating `sea.assume` and `sea.assert` ops, is folded ([Range folding](../../design/RangeFold.md)); prints `vc.range-fold`. Untuned default: off
    - `=off`: not run (default)
    - `=on`: fold
    - `=check`: the paranoid job: assert every fold instead, drop the program's asserts; unsat = every fold valid
- `--expand-memmove=<K>`: With `--lower`: a `sea.memmove` of a constant length \<= K index units (bytes in byte memories; K \<= 1024) becomes loads of every source cell, then stores in address order (`sea-expand-small-memmove`; exact, overlap included). Every memmove is kept with `--ptr-companion`; a fat-pointer companion memmove is expanded only with its data memmove. For `--seam` reads whose range test stays open: the memmove term (mcopy) leaves Ackermann residue when the range test is undecided ([Short memmoves as copies](../../design/SeaM-memops.md#short-memmoves-as-copies-expand-memmovek)); prints `vc.expand-memmove`. Pays for short copies, loses for long ones: untuned default 0 (off)
- `--merge-witnesses`: With `--lower`: `sea.box.all` claims in witness form (the bound in the claim, `or(t outside the box, body(t))`, no assume; the index nondets marked `sea.witness`), then `sea-merge-witnesses`: nondets whose values reach only assert conditions (checked per nondet: no assume, store, branch condition, call, strong print or no-wrap promise in the cone) share one nondet per type, never two in one conjunct of an assert, and an address `ptr.add(ptr.add(b, o), w)` becomes `ptr.add(p, c)` with `w = c - o`, p the deepest pointer of the chain that the merged claims over the same object share (a row base `ptr.add(obj, s)` they all start from stays, so s still cancels; a claim alone on its object keeps its address), so the claims read one address. Exact for the safety query (the program fails iff the original does; which assert fails first may differ: `replay.original:` `match=other-assert` when the original first fails a claim over a box). Not run with `--split-asserts`, `--check-inb`, `--check-align`, `--check-ptr-index`, `--check-shadow-start`, `--range-fold=check`, `--ptr-companion=check`, `--seam-check-inb-premise` or `--reach` (warning `vc.merge-witnesses-job`), nor in the `--unroll-check-cuts` query. Prints `vc.merge-witnesses: candidates= merged= refused= [refused-<why>=] reindexed= shared= unused= witnesses=` (a CFG cycle: `cyclic=1 merged=0`) and `vc.box-all` `witness=`. Off by default. Sets `--box-all-expand=0` unless `--box-all-expand` is given (an expanded claim has no index to merge; an explicit value wins); in the jobs that run without the merge the expansion default stays ([witness merging](../../design/WitnessMerge.md))
- `--box-all-expand=<K>`: With `--lower`: a `sea.box.all` whose upper bounds are constants (the op folders reduce them to one before sccp: `sea.const`, arithmetic on constants, with `nsw` / `nuw` only when the constants keep the promise; not block arguments) and whose trip count (the product over its dimensions) is at most K (K \<= 1024) is expanded: the body at every index, and-reduced (exact); larger or symbolic boxes get one nondet index. The polarity rule is the same for both. 0: never. Prints `vc.box-all` `expanded=`. Untuned default 16; 0 under `--merge-witnesses` unless given ([sea.box.all](../../design/BoxAll.md#expansion-of-small-boxes))
- `--place-out=<file>`: With `--lower`: write the placement of the program's objects (`sea-place-static` place-out) to this file, one object per line, for another lowering's `--place-in` ([Placement files](../../reference/output-formats.md#placement-files))
- `--place-in=<file>`: With `--lower`: place the objects at the bases of this file (written by `--place-out`; `sea-place-static` place-in), checked as placement does; an object the file does not name is an error (`place.in-unplaced`). Two lowerings that share a file put their common objects at the same addresses
- `--symbolic-size=<assume|assert|refuse>`: With --lower, an abstract program: how placement bounds an allocation of non-constant size, which gets --max-symbolic-size units of room: assume (default; `assume.symbolic-size-bound: allocs=<n> room=<r>`, warning place.symbolic-size-assume), assert (a premise assert: a run whose size exceeds the room fails it, `premise.failed:`, exit 4; nothing assumed) or refuse (an error, place.symbolic-size-refused)
- `--max-symbolic-size=<N>`: With --lower, an abstract program: the units of room placement reserves for an allocation of non-constant size (default 4096, SeaHorn's; not tuned)
- `--place-slots=<aligned|none>`: With `--lower`, an abstract program: `aligned` (default) gives each object a power-of-two slot, 2^s \> its room, its base a multiple of max(2^s, align), in the same order and windows; `none` places each object at its own alignment, packed as SeaHorn does, plus the redzone (`--place-redzone`) after each object (the default before, then without the redzone). If the slots do not fit, every object is placed as with `none`, with the warning `place.slots-fallback`. Given explicitly, not with `--place-in` (the file gives the bases) nor on a program placed already (error `vc.place-slots-placed`). Reported as `place.*` lines ([Placement files](../../reference/output-formats.md#placement-files))
- `--place-redzone=<units>`: With `--lower`, an abstract program: the units of free address space placement leaves after every object, at least 1 (default 1): the one-past-the-end address of an object is never in another object (`sea-place-static`'s postcondition). The aligned slots always left at least 1 unit, so the default changes only `--place-slots=none` placements; a larger value moves objects apart and shrinks the largest object that fits. A `--place-in` file with a smaller gap is an error (`place.in-redzone`): a `--place-out` file written with `--place-slots=none` before the redzone existed (adjacent objects) is refused now
- `--widen-memory=<uint>`: With `--lower`: each byte memory becomes a word memory of the largest size among k, k/2, ..., 2 bytes (k a power of two) for which all its accesses are aligned whole words (`sea-widen-memory`); counters in `vc.widen-memory`
- `--widen-memory-per-class`: With --widen-memory=k: choose the word size per memory among k, k/2, ..., 2 (default); false: k only, one word size for the program
- `--widen-memory-report`: With --widen-memory: a remark per memory, widened or kept as bytes and why (the first reason found)
- `--sink-assumes`: Experimental, before the VC: replace every `sea.assume` by one assume of the conjunction of the assumes on the path, right before the final assert (`sea-sink-assumes`, SeaHorn's UnifyAssumes; exact in BMC form). A solver heuristic tradeoff, not tuned (on TX-PARSE: Yices' median over seeds 2-3x faster, z3 mixed); prints `vc.sink-assumes: <n moved>`. Default off
- `--ptr-int-idiom`: Run `sea-ptr-int-idiom` on the input first: a choice between a pointer and null written through integers (`from_int(select(c, 0, to_int(p)))`, `from_int(sext(b) & to_int(p))` with `b` an `i1`) becomes a select of pointers, with `p`'s object; other `sea.ptr.from_int` ops stay. Rests on the named assumption `ptrint-provenance` (`assume.ptrint-provenance: select=<n> mask=<n>`, [the pointer sort](../../design/PtrSort.md#removing-the-ptr-int-idiom)); `--ptr-mode=auto` classifies the rewritten program. Off by default
- `--addr0-is-null`: The named assumption addr0-is-null (default on) in the replays only: address 0 is the null pointer (zero bytes loaded as a pointer are null, null's bytes as an integer 0, `ptr.to_int` of null 0; `assume.addr0-is-null: uses=<n>` when relied on); `=false`: such a replay stops. The VC identifies null with address 0 either way (placement; `assume.addr0-is-null: vc`), and with `=false` sea-vc warns `vc.addr0-is-null-off`
- `--memhavoc-null=<value>`: `sea.memhavoc` of the null pointer in an abstract program, in the lowering and the replays: `noop` (default; an open semantics decision: in the lowering, `sea-drop-fresh-memhavoc` drops the memhavocs of fresh objects whose pointer may be null and `sea-guard-null-memhavoc` guards every other memhavoc whose pointer may be null, both counted in `assume.memhavoc-null-noop: vc sites=<n>`; in the replays counted, `assume.memhavoc-null-noop: uses=<n>`, and warned, `interp.memhavoc-null-noop`) or `error` (a memory-safety error, as any access through null: no drop, no guard, such a memhavoc stays and the VC havocs from address 0)
    - `=noop`: a no-op
    - `=error`: a memory-safety error
