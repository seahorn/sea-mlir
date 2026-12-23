# Firedancer: QUIC fragment reassembly

A fragment overlaps bytes already received. Another arrives with an end
offset just beyond the transaction buffer. Then the stream is cancelled.
The reassembly code must handle each operation without corrupting a
neighboring payload or leaving a stale map entry behind. Testing the
operations separately does not by itself establish that the next call
starts from a valid state.

We check Firedancer's `fd_tpu_reasm_frag` and `fd_tpu_reasm_cancel` by
stating what must remain true between calls. That lets one verified step
cover a sequence of any length in the modeled configuration. The study
checks byte preservation, bounds and slot bookkeeping, and catches both
planted mistakes and a historical fix reverted in the source.

## Scope of the reassembly check

The harness fixes a small configuration: five slots, with two streams
prepared in the initial state. It checks fragment and cancel operations
on the target stream while preserving the other stream. Fragment offsets,
lengths and bytes are symbolic. The proof covers arbitrarily many of
these operations, not arbitrary slot counts or the complete prepare and
publish lifecycle.

## The question

For any sequence of `fd_tpu_reasm_frag` and `fd_tpu_reasm_cancel` calls,
do the claims C1 to C6 of the harness hold?

- C1: no fatal log or failed internal check is reached;
- C2: the return codes and the slot size are the ones specified;
- C3: the payload holds the bytes that were written, at a probe position;
- C4: no byte of the data region outside the target payload changes (the
  destination bound of the copy, fixed in Firedancer commit `bb4688cd`);
- C5: after a cancel, the target slot is free and gone from the map, and
  the other stream is still found;
- C6: the library's own consistency check, `verify_state`, passes.

## How the check follows the C code

See [Firedancer source and extraction](index.md#firedancer-source-and-extraction)
for the pinned revision, harnesses and shared frontend pipeline.

The agent writes a model of the target slot and an invariant for the
queue and map membership. The harness starts from any state satisfying
that invariant, executes the real fragment or cancel code, and checks the
claims and the invariant again. Initialization is checked separately with
a native test of the fixed base state.

The slot map is replaced by a contract for a set with unique keys. This
avoids reasoning through hash calculations when the claim concerns
reassembly behavior. The map implementation itself remains a separate
verification obligation. The other assumptions are listed below; this
model boundary is part of the result, not an implementation detail to hide.

## Results

| job | expected | time when established |
|---|---|---|
| `step-claims-cancel`, `step-claims-frag` | `unsat` | 7 s, 24 s |
| `step-inv-cancel`, `step-inv-frag` | `unsat` | 7 s, 15 s |
| `step-vs-cancel`, `step-vs-frag` | `unsat` | 156 s, 239 s |
| four mutants, one revert of `071c0006` | `sat` | 1 s to 14 s |
| `step-reach-sz`, `step-reach-trim` | `sat` | 599 s, 7 s |

Directly checking executions from initialization did not finish even
for one operation within the benchmark limits. The inductive step
proves C1 to C6 for any number of the modeled fragment/cancel operations
in the fixed configuration, under the assumptions below.

## A case for a reassembly gate

We would pilot a gate around fragment trimming, destination bounds and
cancel bookkeeping. These are stateful operations on network-supplied
inputs, and a mistake can affect a different payload or a later call.
The historical revert of `071c00065` checks that reordered fragments do
not cancel reassembly. Planted off-by-one and trim mistakes also fail
the claims they were designed to challenge.

The invariant is particularly useful for maintenance. Removing a map entry
on cancel may look like bookkeeping, but leaving it behind can violate
the state needed by future operations even if the immediate return value
looks right. Checking both the operation's result and the state it leaves
protects that relationship through a refactor.

The reported costs make a focused pilot plausible, although some
consistency and reachability jobs take minutes. Follow the
[application CI workflow](../agents/index.md#5-regenerate-and-check-in-ci),
retaining the native base check and map-contract assumptions. This is a conditional gate for the
modeled operations; extending it to prepare, publish or larger layouts
requires additional work.

## What the proof rests on

- **The map contract.** The slot map implements a set of slots with
  unique keys. The step uses this contract instead of the map's code, and
  checks the contract's preconditions where the code calls the map. The
  map's own operations are a separate obligation.
- **Valid keys.** Preparing a slot for a new stream inserts a valid key
  into the map (assumption E-KEY in the harness).
- **The pointer premises** (A-SEP, A-NULL, A-NOWRAP; a bounds check
  discharges them) for the jobs whose `assume.a-*` lines count rewrites.
  `step-inv-cancel` above does not rely on it.
- **The base case**, checked natively.
- **The pointer analysis of the export.** The invariant constrains a
  pointer loaded from havocked memory, and SeaHorn's pointer analysis
  needs to be told that it aliases a known buffer
  ([Known limitations](../reference/limitations.md#programs-exported-by-seahorn)).

The controls are the four mutants and the revert of `071c0006`, each
expected `sat` against the obligation it breaks, and two reach jobs: a
fragment rejected for its size (`step-reach-sz`) and a fragment that
overlaps data already received (`step-reach-trim`). See
[Proof controls](../guide/proof-controls.md).

---

## For verification developers

These sections explain why the bounded encoding was difficult, how the
inductive step avoids it, and how to interpret the memory-model diagnostics.
Commands and timings use the snapshot in [Applications](index.md).

### Bounded runs

The bounded jobs `frag-spec-K1` and `frag-spec-K2` build a reassembly
state with the library's own initialization and then run $K$ calls. The
verifier has to tell slots apart through the map's hash of the connection
and stream ids. Neither job was solved within the benchmark limits of
900 s and 16 GB; they are in the `hard` tier with expected verdict
`unknown-ok`.

### One inductive step

The `step-*` jobs prove an invariant Inv instead. With $\mathit{Init}$
the initial states, $T$ one call of `fd_tpu_reasm_frag` or
`fd_tpu_reasm_cancel` with arbitrary arguments, and $C$ the claims:

$$
\mathit{Init} \subseteq \mathit{Inv}, \qquad
\mathit{Inv}(s) \land T(s, s') \implies \mathit{Inv}(s') \land C(s, s').
$$

The harness starts from an arbitrary state, assumes Inv, runs one
operation, and asserts the claims and Inv. The program has no loops left
to unroll, and its proof covers any number of operations. Inv says that
the slots form the library's queue and that the map holds every busy slot
with unique keys. It also ties the slots to ghost state: a model of the
target slot (its key, its length, whether it is busy) and one ghost bit
per slot for membership in the map. The base case, that Inv holds after
initialization, concerns one deterministic state and is checked by a
native test outside the benchmark.

The proof is split by operation and by obligation: the claims
(`step-claims-*`), the invariant (`step-inv-*`), and `verify_state`
(`step-vs-*`). A job that checks one of these may assume another that a
different job checks ([check classes](../guide/proof-controls.md#check-classes)).

### Running it

The invariant after a cancel:

```console
$ sea-vc firedancer/step-inv-cancel.mlir --lower --seam --widen-memory=4
Warning: assume of constant false: the rest of the block cannot execute (folded to sea.unreachable); ... at loc("firedancer/harness/reasm_inv.h":91:10) [fold.assume-false]
tool.version: sea-mlir 0.15.0 (...)
...
assume.a-sep: seam=0
assume.a-null: seam=0
assume.a-nowrap: seam=0
...
seam.premises: assumed accesses=230 conditions=63
solve-time: 9.134
result: unsat
```

The invariant loops over the 5 slots (`SLOT_CNT`), but SeaHorn unrolls
every loop to the bound 8. Iterations 5 to 7 are infeasible: the lowering
folds them away at the loop's exit test (`fold.assume-false`). No rewrite
used a pointer premise (`seam=0` on each `assume.a-*` line), so this
`unsat` rests on none.

Before that fold, those iterations held accesses past the end of `in_map`
and `ws` at constant offsets. An access that cannot be inside its object
is reported (warning `vc.seam-out-of-object`, `seam.out-of-object:` with
where each lands) and the premises stay: the `unsat` then holds only if
those accesses do not execute. The report names the accesses; it cannot
tell that their path is infeasible. (Before 0.2.0, sea-vc ran again
without the assumption; `--seam-out-of-object=fallback` still does.)

### A mutant

The mutant `step-mut-bounds-1` relaxes a size check in `fd_tpu_reasm.c`
by one byte, so that a fragment may end one byte past the payload. Its job
checks the frame claim C4 alone:

```console
$ sea-vc firedancer/step-mut-bounds-1.mlir --lower --seam --widen-memory=4
...
seam.premises: assumed accesses=152 conditions=46
solve-time: 0.896
result: sat
...
replay: assert-failed
replay: assert-at: .../reasm_step.c:284:3
replay: assert-op: firedancer/step-mut-bounds-1.mlir:1030:3
replay: assert-path: .../reasm_step.c:284:3 <- OUT/fd_tpu_reasm.c:206:3 <- OUT/fd_tpu_reasm.c:198:7 <- ...
validate: checked=424 mismatches=0 dontcare=0
```

The replay fails and agrees with the model, so this is a counterexample.
`assert-at` names the C4 check of the harness: after the copy, a byte of
the data region outside the target payload has changed. `assert-path`
lists the branches before it, most recent first. They are in the mutated
copy of `fd_tpu_reasm.c` (`OUT/` is the export's output directory), so
the run went through the relaxed check.

![One inductive step: from any state satisfying the invariant, one fragment or cancel call, then the claims and the invariant again; the mutant's fragment ends one byte past the payload and changes a byte of the data region](../img/firedancer-reasm-step.svg)

*The step starts from any state that satisfies the invariant, so its proof
covers any number of calls; in the mutant's counterexample, a fragment
ending at 4097 passes the relaxed size check, its last byte lands outside
the 4096-byte payload, and the frame check C4 sees the changed byte.*
