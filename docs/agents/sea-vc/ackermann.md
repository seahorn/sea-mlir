# sea-vc: The Ackermann lowering

The details behind the `sea-vc --help` category `ackermann` and the workflow topics of `sea-vc --agent`, which point here. Sections: the reference text of the area, its commands with their notes, its output lines and jsonl records, and every option of the category with its full description (`--help` shows one line each). [sea-vc reference](index.md) lists the pages.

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
                                 #   needs the premises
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

```text
  vc.ro-arrays: uf=<n> kept-array=<n> reads=<n> | off-ackermann
                                  (--ro-arrays=uf only: arrays stated as
                                  functions, arrays kept (used other than
                                  by select), distinct reads; off-ackermann:
                                  the eager lowering ran)
  vc.ackermann: on|off            (with on: vc.ackermann-arrays / -kept /
                                  -reads / -pairs / -numeral-pairs /
                                  -offset-pairs / -residue-pairs /
                                  -leaf-pairs (ites leaf by leaf, layout
                                  values of the objects) / -decider-pairs
                                  (--ack-decider: ranges of the cancelled
                                  difference; of them -decider-residue /
                                  -interval / -congruence / -signed by
                                  class, -decider-layout (premise LAYOUT),
                                  -decider-split (leaf by leaf);
                                  -decider-always (kept), -decider-budget
                                  (undecided, a leaf budget hit)) /
                                  -stride-pairs
                                  (--ack-stride: trusted GEP promises) /
                                  -own-reads / -own-pairs /
                                  -own-same-object / -own-not-eligible
                                  (--ack-own: reads in one known object,
                                  pairs of two objects dropped, pairs of
                                  one object and pairs with a read in no
                                  known object kept) /
                                  -arm-reads / -arm-interval-pairs /
                                  -arm-size0-pairs / -arm-cross-base-pairs
                                  (--ack-arm: reads with an ARM map; pairs
                                  dropped: one base, disjoint intervals
                                  (exact); disjoint once size-0
                                  provenances are dropped (A-INB);
                                  different bases (A-INB + A-OWN)) /
                                  -constraints: arrays lowered and kept,
                                  distinct reads, read pairs, pairs of two
                                  different numerals, pairs S + c1, S + c2
                                  with c1 != c2, and pairs whose symbolic
                                  difference is a multiple of 2^t while
                                  c2 - c1 is not (no constraint: never
                                  equal), constraints added; with vc-time,
                                  stderr with --smt2)
  vc.ack-own: on|off-no-premises|off-no-ackermann   (--ack-own: whether
                                  the ownership drop ran; on:
                                  vc.ack-own-indices / -boundary-indices:
                                  read indices in one known object, of them
                                  those with a select the boundary made
                                  (resting on a memory operation's or an
                                  expansion's A-INB); the pair counters are
                                  vc.ackermann-own-*)
  vc.ack-arm: on|exact-only|off-no-seam|off-no-ackermann|off-seam-words
                                  (--ack-arm: whether ARM separation ran;
                                  exact-only: SeaM's premises off, only
                                  the exact class; the pair counters are
                                  vc.ackermann-arm-*)
  vc.cells-plan: on|off-no-premises|off-no-ackermann|off-seam-words
                                  (--ack-cells-plan; on: vc.cells-plan-
                                  reads / -reads-arm-interval / -reads-full-
                                  object / -reads-unknown / -reads-multi-
                                  base / -reads-a-inb / -reads-inb-gap /
                                  -reads-unusable (reads by ARM source; of
                                  the unknown ones, an address whose ARM
                                  provenance no A-INB condition names, an
                                  object of size >= 2^63),
                                  -groups / -cells / -cells-marked /
                                  -groups-cells-bound / -arms / -decider-
                                  dropped / -unknown-constraints / -keep,
                                  -pairs / -arm-pairs-cross-base / -arm-
                                  pairs-size0 / -arm-pairs-interval (the
                                  constrained pairs, those ARM separates,
                                  by --ack-arm's classes),
                                  by count: -converted / -reads-converted /
                                  -removed / -added / -other-object-pairs,
                                  by bits: -bits-converted / -bits-reads-
                                  converted / -bits-removed / -bits-keep /
                                  -bits-cost / -bits-other-object-pairs)
  vc.narrow: on|off-no-premises|off-no-ackermann   (--narrow-offsets; on:
                                  vc.narrow-indices / -eligible / -skip-not-
                                  own / -skip-shared-boundary / -skip-no-
                                  object / -skip-shadow /
                                  -skip-size / -skip-many / -skip-shape /
                                  -reads / -objects / -k-max / -pairs /
                                  -pair-bits / -mixed: read indices seen,
                                  those whose every select is a program
                                  load's read at its own address into one
                                  object of known size, the others by reason
                                  (a select the boundary made, such as a
                                  memmove's read; an own read that is also
                                  such a select, one node; not one object,
                                  a shadow
                                  memory, size 0 or too large, more than 8
                                  addresses, not base + offset after the
                                  boundary), reads narrowed, their objects,
                                  the largest k, constraints compared at k
                                  bits and the sum of their k, constraints
                                  with one narrowed read and another (64
                                  bits); with vc-time, stderr with --smt2;
                                  vc.narrow-base-aligned / -unaligned: the
                                  narrowed indices whose object's base is /
                                  is not a multiple of 2^k, read from the
                                  placement, see --place-slots)
  vc.ack-relax: all|off-no-ackermann   (--ack-relax: the selector, or
                                  not run (no lowering); with a selector:
                                  vc.ack-relax-candidates: the constraints
                                  the lowering keeps; with vc-time)
  vc.ack-relax-stop: unsat|consistent|unknown|rounds|timeout   (--ack-relax,
                                  after the rounds: the last round's answer
                                  (consistent: sat, its model breaks no
                                  candidate), or rounds: the bound was hit
                                  and the whole query was solved, or
                                  timeout: --timeout, which bounds the whole
                                  loop, is gone; result unknown)
  vc.ack-relax-rounds: <n>        (relaxed solves)
  vc.ack-relax-kept: <n>          (candidates given to the last relaxed
                                  solve)
  vc.ack-relax-round: <i>|fallback kept=<n> result=sat|unsat|unknown
      broken=<n> [unevaluated=<n>] [conflicts=<n> rlimit=<n>]
      [engine=tactic|smt|sat|incremental] time=<s>
                                  (one per solve: candidates given, answer,
                                  omitted candidates the model breaks (all
                                  added to the next round; unevaluated: a
                                  term without a value, counted broken),
                                  z3's search conflicts and resource count
                                  (incremental: this check's share); engine:
                                  z3, incremental mode only, the z3 solver
                                  of the check, inferred from z3's
                                  statistics keys (incremental: no
                                  conflicts yet))
  vc.ack-relax-conflicts: <n>     (z3: conflicts of every solve, summed)
  vc.ack-relax-mode: incremental  (--ack-relax-mode=incremental only)
  vc.ack-relax-time: <s>          (--ack-relax-mode=incremental only: the
                                  rounds, the fallback and the assertions)
  vc.ackermann-stride-broken: <n>  (sat, --ack-stride with stride pairs:
  vc.ackermann-stride-idle: <n>    pairs the rule dropped that the model
                                  puts at one index with different cells;
                                  broken: both reads execute (a GEP promise
                                  broken at an access the run performs;
                                  printed before the result, the answer is
                                  sat and the replay judges it: status 4
                                  with vc.ack-stride-promise-broken if it
                                  fails; --reach: warning
                                  vc.ack-stride-reach-retry, run again
                                  without the rule); idle: a read of the
                                  pair does not execute (its block's guard
                                  is false; no promise there))
  vc.ackermann-stride-exec-unknown: 0|1  (with stride-idle: 1 if a load's
  vc.ackermann-stride-exec-overflow: <n>  walk of its reads stopped at its
                                  node bound, so every read counts as
                                  executed; overflow: read indices with
                                  more than 16 execution conditions,
                                  counted as executed)
  vc.ackermann-model: defaulted=<n> inconsistent=<n> [stride-broken=<n>]
      [own-broken=<n> own-excused=<n>]   (sat, lowering on: reads at indices the
                                  query does not read (cell 0; any value
                                  satisfies the query), and read pairs the
                                  model gives equal indices but different
                                  cells: a lowering bug, error
                                  vc.ackermann-inconsistent, status 2;
                                  own-broken, of them: pairs --ack-own
                                  (or --ack-arm across bases / size 0)
                                  dropped, the model breaks A-INB / A-OWN
                                  or a read that does not execute lands on
                                  another object, same error; own-excused:
                                  all of them, when inconsistent =
                                  own-broken and the replay fails the
                                  assertion with mismatches=0: sat, status
                                  0, warning vc.ack-own-collision-excused;
                                  stride-broken: pairs --ack-stride
                                  dropped at one index with different
                                  cells, also the line
                                  vc.ackermann-stride-broken: <n> before
                                  the result: the model breaks a GEP
                                  promise; if its replay fails, status 4)
  vc.ack-stride-promise-broken: <gep file:line:col> promise=P1|P2|P3
      what=nusw|nuw|inbounds breaks=<n> via-memory=0|1
  vc.ack-stride-promise-broken-access: <op> <file:line:col>
                                  (sat, stride-broken > 0, the replay
                                  fails: the first access of the run whose
                                  address carries a broken GEP promise
                                  (interp.ptr-index-promise) and that GEP:
                                  the part of the promise broken, the
                                  flag, how many (access, broken promise)
                                  pairs the run has, whether the pointer
                                  went through memory; error
                                  vc.ack-stride-promise-broken, status 4,
                                  also with replay: no-clobber-violated.
                                  Any such access counts, not only the
                                  colliding reads'. No such access in the
                                  run: the other replay errors
                                  (vc.replay-mismatch /
                                  vc.replay-no-failure name the colliding
                                  pairs))
```

## Options

The full descriptions; `sea-vc --help` shows one line each.

- `--ackermannize=<value>`: Lower reads of read-only array constants (initial memories, memhavoc arrays) to fresh constants with functional-consistency constraints, after the solver boundary (docs/design/Ackermann.md)
    - `=auto`: on when the query has no store, except with --solver=bitwuzla (default)
    - `=on`: always (arrays used other than by select are kept)
    - `=off`: never

    Details: replace reads of read-only arrays by fresh constants with consistency constraints

- `--ro-arrays=<value>`: How the query states the read-only array constants the Ackermann lowering would lower (used only under select) when it does not lower them (--ackermannize=off, or auto that does not lower): as arrays, or as uninterpreted functions of their own index and cell sorts, uf.\<A\>(i) for select(A, i), consistency left to the solver (docs/design/Ackermann.md, "Read-only arrays as functions")
    - `=array`: arrays (default)
    - `=uf`: uninterpreted functions
- `--ack-stride`: The stride rule in the Ackermann lowering (with --seam): two reads whose addresses are sea.ptr.index nodes with a promise (inbounds / nusw / nuw, trusted), over one base, whose offsets can never be equal as integers (the gcd of the strides does not divide the constant difference) get no constraint (docs/design/PtrIndex.md section 5); counted vc.ackermann-stride-pairs; default on, --ack-stride=false off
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
