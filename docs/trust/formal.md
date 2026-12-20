# Formal developments

Three repositories formalize parts of sea-mlir in Lean. Each is separate
from sea-mlir and is not part of a sea-mlir release. [Why trust
it](index.md) says where they fit among the other checks.

## seam-lean: the SeaM rewriter

[seam-lean](https://github.com/seahorn/seam-lean) is a Lean model of SeaM,
the memory rewriter. It defines the meaning of SeaM terms in two readings,
a flat memory indexed by address and a memory per object, and proves the
rewrite rules sound: rewriting a term and then lowering it to bit-vectors
gives the same value as lowering it directly, whenever the premises of the
rule hold. The manual maps each rewrite label of the C++ code to its
theorems, or to an exclusion with the reason.

Connection to sea-mlir:

- `sea-seam-export` prints the terms that the C++ implementation builds
  ([SeaM export](../reference/seam-export.md)).
  seam-lean imports them. A conformance check confirms that each term, and
  its translation to bit-vectors, evaluates to the same value as the
  interpreter `sea-run`.
- seam-lean pins one sea-mlir commit, recorded in its
  `conformance/pin.json`, and `just coverage` there lists the rewrite
  labels that no theorem covers.
- The design documents in the repository cite seam-lean theorems by name,
  for example `docs/design/MemFill.md`.

Not covered: the C++ code that applies the rules, and the rest of the
pipeline. The rules are proved; the match with the code rests on the
conformance checks and on a review of the guards.

## sea-bed: the semantics of the sea dialect

[sea-bed](https://github.com/seahorn/sea-bed) states what a program of the
`sea` dialect means, in Lean. It gives a shallow and a deep embedding, a
passive form, and a certifying translation: for a loop-free program it
produces Lean code together with a kernel-checked proof that the code
means the same as the program. Undefined behavior and the ways a run can
end (a failed assert, a memory error, a blocked path) are written out.

Connection to sea-mlir: the interpreter `sea-run` is the reference. sea-bed
is checked against it by running both on a corpus of benchmark programs and
comparing the outcomes ([Formal semantics](../reference/semantics.md)).

sea-bed also proves rules of the loop write design
([Loops that write memory](../design/LoopWriteRules.md)): the memory at the
exit of a loop that writes tiles, the pairwise disjointness of the updates
of an iteration, and the universal assumptions at instances. The theorems
are in
[`SeaBed/Shallow/LoopWrite.lean`](https://github.com/seahorn/sea-bed/blob/main/SeaBed/Shallow/LoopWrite.lean),
[`SeaBed/Shallow/LoopWriteMask.lean`](https://github.com/seahorn/sea-bed/blob/main/SeaBed/Shallow/LoopWriteMask.lean)
(the memory at the exit, `tile_effect`)
and
[`SeaBed/Shallow/LoopWriteMulti.lean`](https://github.com/seahorn/sea-bed/blob/main/SeaBed/Shallow/LoopWriteMulti.lean);
the sea-bed manual describes them in
["Loops that write memory"](https://seahorn.github.io/sea-bed/).
The free-memory premise of the instances is proved for pointer-indexed
memories and, in
[`SeaBed/Shallow/AMem.lean`](https://github.com/seahorn/sea-bed/blob/main/SeaBed/Shallow/AMem.lean),
for address-indexed ones (shallow model only; the deep embedding does not
read `!sea.addr` yet).
In the deep embedding,
[`SeaBed/Deep/NoPtr.lean`](https://github.com/seahorn/sea-bed/blob/main/SeaBed/Deep/NoPtr.lean)
proves that a program without a pointer store has no pointer piece in
any memory a run reaches, which the effect rule uses with the summary
refusal D8.
Program-level forms of some of them are not proved yet; the note says which.

Not covered: the core of the dialect only, not every op. It does not
cover the encoding into SMT or the SeaM rewriter.

## sea-arena-lean: certificates for rewrites

[sea-arena-lean](https://github.com/seahorn/sea-arena-lean) is a certified
checker for the arena rewriter, a DAG-aware term rewriter that is not
trusted. The rewriter logs each step with a certificate. The checker
`sea-arena-vcheck`, written and proved in Lean, decides every step; its
theorem `V.check_sound` says that when it accepts, the input and output
queries are equivalent under every interpretation. The repository also
has a certified bit-vector back end (`sea-arena-solve`) and untrusted
tools that elaborate and replay the log.

Connection to sea-mlir: the term files and arena logs come from the arena
rewriter of sea-mlir, together with its reference checker `arena-check.py`.
The release installs the arena rewriter's tools (`sea-terms`,
`sea-arena-check`, `sea-arena-certify`, `sea-qfbv`, `sea-qfabv`;
[Release.md](../Release.md#certified-workflow)); checking their
certificates with the Lean checker needs the separate sea-arena-lean
binary release. No `sea-vc` option runs this check yet.

Not covered: the rewriter and the elaborator are untrusted by design.
Trusted are the Lean compiler and runtime, the semantics of the term
language, the term-file reader and the glue code, as for `bv_decide`.
