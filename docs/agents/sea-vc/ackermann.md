# sea-vc: The Ackermann lowering

The details behind the `sea-vc --help` category `ackermann` and the workflow topics of `sea-vc --agent`, which point here. Sections: the reference text of the area, its commands with their notes, its output lines and jsonl records, and every option of the category with its full description (`--help` or the help page shows one line each). [sea-vc reference](index.md) lists the pages.

## Commands

```text
  sea-vc p.mlir --ackermannize=on  # reads of read-only array constants
                                 #   (nd.<site> memories, memhavoc arrays:
                                 #   used only under select) become fresh
                                 #   constants ack.<array>.<k> with
                                 #   constraints i_k = i_l -> r_k = r_l
                                 #   (index = S + c, S the non-numeral
                                 #   summands: same S and c: one constant;
                                 #   same S, different c: no constraint).
                                 #   auto (default): on when the query (after
                                 #   the boundary) has no store, not with
                                 #   --solver=bitwuzla (slower measured);
                                 #   off: never.
                                 #   The model's arrays are rebuilt from the
                                 #   reads (0 at unread cells) for replay.
                                 #   docs/design/Ackermann.md
  sea-vc p.mlir --ackermannize=off --ro-arrays=uf  # the same arrays as
                                 #   uninterpreted functions uf.<array> of
                                 #   the array's own index and cell sorts,
                                 #   select(A, i) -> uf.<A>(i), no
                                 #   constraint (the solver's own handling
                                 #   of UF); arrays used otherwise stay
                                 #   arrays. Every backend, --smt2, --vc-defs;
                                 #   the model's arrays are rebuilt as for
                                 #   the lowering. A no-op when the lowering
                                 #   runs. Default array.
  sea-vc p.mlir --seam --ack-relax=all [--ack-relax-rounds=<n>]
      [--ack-relax-smt2=<f>]     # (off; a diagnosis mode, the eager
                                 #   lowering stays the default) lazy
                                 #   Ackermann constraints: the constraints
                                 #   left after every drop are candidates;
                                 #   the first round omits them; a sat
                                 #   model that breaks some adds them all
                                 #   and solves again on a fresh solver.
                                 #   Unsat, unknown, or a model that breaks
                                 #   none (a model of the whole query: the
                                 #   usual replay) is the answer; after
                                 #   <n> rounds (50, untuned) the whole
                                 #   query (warning vc.ack-relax-fallback).
                                 #   --timeout bounds the whole loop (each
                                 #   solve gets what is left; stop: timeout,
                                 #   result unknown, the stats still print).
                                 #   vc.ack-relax-stop / -rounds / -kept /
                                 #   -round; <f>: the last solve's query.
                                 #   Not with --smt2, --vcgen-only, --reach,
                                 #   splits. docs/design/Ackermann.md
      [--ack-relax-mode=incremental]  # one solver for every round: the
                                 #   broken candidates are asserted into
                                 #   it (default fresh: a new solver per
                                 #   round). z3: rounds 2+ run on z3's
                                 #   incremental solver, the SMT core, or
                                 #   with --z3-logic=QF_BV its incremental
                                 #   SAT solver (engine= per round)
                                 #   --timeout: checked between rounds;
                                 #   the solver's per-check limit is set
                                 #   when it is made (first round), so one
                                 #   check may run the whole timeout
  sea-vc p.mlir --seam --ack-decider=false  # (default on) the difference decider in
                                 #   the Ackermann lowering: a pair whose
                                 #   indices are never equal by ranges of
                                 #   their cancelled difference (intervals,
                                 #   congruences, signed sext readings, the
                                 #   layout values; ite / bvadd / bvsub
                                 #   leaves) gets no constraint. Exact; on the
                                 #   index compared, at its width (k bits
                                 #   under --narrow-offsets). Budgets:
                                 #   --ack-decider-leaves=<n> (256),
                                 #   --ack-decider-leaf-pairs=<n> (16384),
                                 #   untuned. vc.ackermann-decider-*;
                                 #   docs/design/Ackermann.md
  sea-vc p.mlir --seam --ack-own  # (off by default; rests on A-INB and
                                 #   A-OWN) the ownership drop in the
                                 #   Ackermann lowering: two reads of
                                 #   different objects (every address of the
                                 #   index in its object: loads' reads and
                                 #   the selects the boundary made for
                                 #   memmoves, store maps, wide loads; not
                                 #   shadow reads or loaded pointers) get no
                                 #   constraint. vc.ack-own-indices / -boundary-
                                 #   indices: the read indices in one object,
                                 #   of them those of boundary selects. Unsat needs no premise (a
                                 #   drop weakens the query); a sat model
                                 #   that puts two such reads at one index
                                 #   is vc.ackermann-inconsistent (status
                                 #   2), unless the replayed run fails the
                                 #   assertion and validates (sat on that
                                 #   run, warning vc.ack-own-collision-
                                 #   excused). No premise line: an
                                 #   unsat needs none; vc.ackermann-own-*;
                                 #   needs the premises, no --seam-words
                                 #   (else vc.ack-own: off-...).
                                 #   docs/design/Ackermann.md
  sea-vc p.mlir --seam --ack-arm  # (off by default) ARM separation in
                                 #   the Ackermann lowering: two reads whose
                                 #   ARM maps (over the addresses of their
                                 #   selects) share no value get no
                                 #   constraint. One base, disjoint
                                 #   intervals: exact, after the decider.
                                 #   Different bases or a size-0 provenance
                                 #   (with the premises; else vc.ack-arm:
                                 #   exact-only): A-INB / A-OWN, handled as
                                 #   --ack-own's pairs (own-broken, the
                                 #   excused run); after --ack-own when both
                                 #   are on. vc.ackermann-arm-*;
                                 #   docs/design/Ackermann.md
  sea-vc p.mlir --seam --ack-cells-plan  # (off by default) the cells
                                 #   plan, counts only: per group of objects
                                 #   (ARM over the reads' access addresses),
                                 #   the constraints a cell mode would remove
                                 #   against what it would add, by count and
                                 #   by bits, from a second lowering,
                                 #   discarded; the query is unchanged.
                                 #   vc.cells-plan-*; per group
                                 #   --log=vc.cells-plan:2.
                                 #   docs/design/Ackermann.md
  sea-vc p.mlir --seam --ack-stride=false   # (default on) the stride rule in the Ackermann
                                 #   lowering: reads at sea.ptr.index nodes
                                 #   with a promise (inbounds / nusw / nuw:
                                 #   trusted front-end facts) over one base
                                 #   whose offsets never meet (gcd of the
                                 #   strides does not divide the constant
                                 #   difference) get no constraint; a read
                                 #   also reached through a plain address is
                                 #   not eligible. A dropped constraint only
                                 #   weakens the query: unsat is sound with
                                 #   no premise; a sat model that breaks a
                                 #   promise is an answer: its run breaks
                                 #   the promise instead of failing an
                                 #   assertion (status 4,
                                 #   vc.ack-stride-promise-broken). Also
                                 #   turns on the K writers in SeaM: a byte
                                 #   of a wide access at a promised node is
                                 #   that node with K = k (needs A-NOWRAP).
                                 #   docs/design/PtrIndex.md sections 0b, 5
  sea-vc p.mlir --ack-dump-pairs=<f>  # with the lowering on: every lowered
                                 #   read (`read <a> <k> <index> loc=<l>`)
                                 #   and every constrained pair (`pair <a>
                                 #   <k> <l>`) to <f>, for a census of
                                 #   undecided pairs; loc= (last field) the
                                 #   loads the read came from, `;`-separated
                                 #   (- for none: a select a later stage
                                 #   made); split the line at its last
                                 #   ` loc=`
```

## Output lines

The lines of this area; what each means is in [Output formats and exit codes](../../reference/output-formats.md):

- [`vc.ro-arrays`](../../reference/output-formats.md#text)
- [`vc.ackermann`](../../reference/output-formats.md#lines-of-ackermann)
- [`vc.ack-own`](../../reference/output-formats.md#lines-of-ackermann)
- [`vc.ack-arm`](../../reference/output-formats.md#lines-of-ackermann)
- [`vc.cells-plan`](../../reference/output-formats.md#lines-of-ackermann)
- [`vc.narrow`](../../reference/output-formats.md#lines-of-ackermann)
- [`vc.ack-relax`](../../reference/output-formats.md#text)
- [`vc.ack-relax-stop`](../../reference/output-formats.md#text)
- [`vc.ack-relax-rounds`](../../reference/output-formats.md#lines-of-ackermann)
- [`vc.ack-relax-kept`](../../reference/output-formats.md#text)
- [`vc.ack-relax-round`](../../reference/output-formats.md#text)
- [`vc.ack-relax-conflicts`](../../reference/output-formats.md#text)
- [`vc.ack-relax-mode`](../../reference/output-formats.md#text)
- [`vc.ack-relax-time`](../../reference/output-formats.md#text)
- [`vc.ackermann-stride-broken`](../../reference/output-formats.md#lines-of-ackermann)
- [`vc.ackermann-stride-idle`](../../reference/output-formats.md#lines-of-ackermann)
- [`vc.ackermann-stride-exec-unknown`](../../reference/output-formats.md#lines-of-ackermann)
- [`vc.ackermann-stride-exec-overflow`](../../reference/output-formats.md#lines-of-ackermann)
- [`vc.ackermann-model`](../../reference/output-formats.md#lines-of-ackermann)
- [`vc.ack-stride-promise-broken`](../../reference/output-formats.md#text)
- [`vc.ack-stride-promise-broken-access`](../../reference/output-formats.md#text)

## Options

The full descriptions; `sea-vc --help` (the main ones) or `sea-vc --help-page=<category>` shows one line each.

- `--ackermannize=<value>`: Lower reads of read-only array constants (initial memories, memhavoc arrays) to fresh constants with functional-consistency constraints, after the solver boundary (docs/design/Ackermann.md)
    - `=auto`: on when the query has no store, except with --solver=bitwuzla (default)
    - `=on`: always (arrays used other than by select are kept)
    - `=off`: never
- `--ro-arrays=<value>`: How the query states the read-only array constants the Ackermann lowering would lower (used only under select) when it does not lower them (--ackermannize=off, or auto that does not lower): as arrays, or as uninterpreted functions of their own index and cell sorts, uf.\<A\>(i) for select(A, i), consistency left to the solver (docs/design/Ackermann.md, "Read-only arrays as functions")
    - `=array`: arrays (default)
    - `=uf`: uninterpreted functions
- `--ack-stride`: The stride rule in the Ackermann lowering (with --seam): two reads whose addresses are sea.ptr.index nodes with a promise (inbounds / nusw / nuw, trusted), over one base, whose offsets can never be equal as integers (the gcd of the strides does not divide the constant difference) get no constraint (docs/design/PtrIndex.md section 5); counted vc.ackermann-stride-pairs; default on, --ack-stride=false off; under --seam-words it does not run (`vc.ackermann-stride: off-seam-words`)
- `--ack-decider`: The difference decider in the Ackermann lowering: a pair of reads whose indices are never equal by ranges of their cancelled difference (intervals, congruences, signed representatives of sext, the layout values; through ite / bvadd / bvsub leaves) gets no constraint. Exact (premise LAYOUT, a conjunct of the query); on the index the lowering compares, at its width (k bits under --narrow-offsets). Counted vc.ackermann-decider-\*; default on, --ack-decider=false off (docs/design/Ackermann.md)
- `--ack-decider-leaves=<uint>`: --ack-decider: at most this many leaves per index node (else the node is one leaf); default 256 (untuned)
- `--ack-decider-leaf-pairs=<uint>`: --ack-decider: at most this many leaf pairs per read pair (else no leaf split, counted vc.ackermann-decider-budget); default 16384 (untuned)
- `--ack-own`: The ownership drop in the Ackermann lowering (with --seam): a pair of reads of two different objects (every address of each index a pointer into its object; a load's reads and the selects the boundary made for memory operations, not shadow reads) gets no constraint. An unsat answer needs no premise (dropping constraints only adds models); the sat answers rest on A-INB/A-OWN, shown by the vc.ackermann-own-\* counters. A sat model that puts two such reads at one index is vc.ackermann-inconsistent (status 2), unless the replayed run fails the assertion and validates (vc.ack-own-collision-excused). Off by default (docs/design/Ackermann.md, "The ownership drop")
- `--ack-arm`: ARM separation in the Ackermann lowering (with --seam): a pair of reads whose ARM maps (of the addresses the reads' selects had before the boundary) share no value gets no constraint. One base with disjoint offset intervals: exact, right after the difference decider (vc.ackermann-arm-interval-pairs). With SeaM's premises on, after the ownership drop: different bases or a size-0 provenance, resting on A-INB/A-OWN as --ack-own and handled as its pairs in the model check (own-broken, vc.ack-own-collision-excused); vc.ackermann-arm-cross-base-pairs / -arm-size0-pairs. Off by default (docs/design/Ackermann.md, "ARM separation")
- `--ack-cells-plan`: Cell representatives, the plan only (with --seam and the Ackermann lowering): a second lowering made for the plan, discarded, counts per group of objects (ARM over the reads' access addresses) the constraints a cell mode would remove (keep) against what it would add (the arms of the reads' case splits, the cells, a constraint per cell and read in no known object), by count and by bits; vc.cells-plan-\*, one line per group with --log=vc.cells-plan:2. The query is unchanged. Off by default (docs/design/Ackermann.md, "Cell representatives: the plan")
- `--ack-relax=<selector>`: Lazy Ackermann constraints, a diagnosis mode (off by default; the eager lowering stays the default): the constraints the lowering keeps after its drops are candidates; the selector picks those of the first solve (all: none of them). Each round solves on a fresh solver; a sat model that breaks omitted constraints adds them and solves again; unsat, unknown or a model that breaks none is the answer. After --ack-relax-rounds the whole query is solved (vc.ack-relax-stop: rounds). Needs the lowering; not with --smt2, --vcgen-only, --reach or a split (docs/design/Ackermann.md, "Lazy constraints")
- `--ack-relax-rounds=<uint>`: --ack-relax: at most this many relaxed solves, then the whole query; default 50 (untuned)
- `--ack-relax-mode=<value>`: --ack-relax: how the rounds solve. fresh (default): a new solver per round, with the round's whole query. incremental: one solver for every round; the first round asserts the query without the omitted candidates, each later round asserts the candidates the last model broke and checks again (z3: the second check on runs on z3's incremental solver, which --z3-logic picks; vc.ack-relax-round engine=)
    - `=fresh`: a new solver per round
    - `=incremental`: one solver; broken candidates are asserted into it
- `--ack-relax-smt2=<file>`: --ack-relax: write the query of the last solve (the round that answered, or the whole query after a fallback) as SMT-LIB to this file
- `--ack-relax-test-expire=<uint>`: Testing only: --ack-relax: the time budget of the loop counts as gone after this many solves (a deterministic --timeout)
- `--ack-dump-pairs=<file>`: With the Ackermann lowering on: write every lowered read (`read <array> <k> <index>`) and every constrained pair (`pair <array> <k> <l>`) to \<file\> (pair-class census)
