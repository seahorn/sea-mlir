# Firedancer: HPACK

An HTTP/2 header can occupy more bytes after Huffman decoding than it did
on the wire. A caller that reserves twice the encoded length is relying
on a precise decoder contract. That contract must hold for every byte
sequence and every valid continuation state, including a call that ends
halfway through a header.

Firedancer uses nghttp2's Huffman decoder in its HPACK implementation.
We check the expansion bound and state transitions on the decoder's C
code, then use that contract to check the surrounding header reader and
skip logic. The results catch deliberately broken bounds and two reverts
of a historical HPACK fix. They also expose where the extraction relies
on a model rather than the real decode table.

## The contract

The harness calls the decoder once, from an arbitrary valid state, on an
input whose length $n$ is arbitrary up to `NMAX`, and asserts five claims:

- the decoder reads exactly the input range;
- the decoder writes at most $2n$ bytes;
- the state after the call is valid;
- the call returns $n$, or an error only if it is the final call;
- on an empty input the state is unchanged.

These are buffer and state-management claims. They do not establish that
each decoded string is the one specified by HPACK, or that splitting a
header across calls produces the same result as decoding it in one call.
The input length is arbitrary within the harness capacity `NMAX`; the
proof does not stop after a fixed number of decoder iterations.

## From decoder source to a check

See [Firedancer source and extraction](index.md#firedancer-source-and-extraction)
for the pinned revision, harnesses and shared frontend pipeline.

The harness supplies arbitrary bytes and a valid starting decoder state.
It checks the writes and return value against the contract above. To cover
the input loop, the agent supplies an invariant relating bytes consumed
to bytes produced; the verifier checks that each iteration preserves it.
The detailed invariant appears in the verification section below.

One extraction limitation matters to the result: the exported job leaves
the large Huffman decode table symbolic. It assumes each table entry leads
to a valid state, a property checked separately over every entry of the
real table. The result is conditional on that table property and the
reported in-bounds memory assumption. A replay checks the extracted model,
not the fidelity of the extraction to the original library.

## What the checks found

The decoder contract passes, and a planted change that writes an extra
byte per input byte fails. One byte of input is enough to expose the
change. The decoder proof took about half a second in the recorded run;
the surrounding reader proof took about 16 seconds. These are individual
observations at the benchmark snapshot, not a CI timing guarantee.

## The other HPACK jobs

The family has 22 HPACK jobs: the Huffman decoder (`hpack-huff-*`), the
skip function `fd_hpack_skip_feed` (`hpack-skip-*`), and the reader
`fd_hpack_rd_next` (`hpack-rd-*`), each with a proof, reach jobs and
mutants. Two jobs revert parts of Firedancer commit `791176436`; both give
counterexamples.

## Where a regression gate would help

We would pilot a gate on the buffer and returned-length contracts when
updating the decoder integration or changing HPACK parsing. The caller
allocates space and advances pointers using those contracts; a locally
plausible change can violate an assumption in the next layer. The two
historical reverts give concrete evidence that the exact-length claims
protect behavior that has needed fixing, rather than a property chosen
only because it was easy to prove.

The experiment's costs support trying these checks on relevant changes.
Use the [application CI workflow](../agents/index.md#5-regenerate-and-check-in-ci),
keeping the real-table check beside the symbolic proof. Integration tests
of actual decoded headers cover behavior beyond this contract.

---

## For verification developers

The remaining sections explain the loop proof, the meaning of its
counterexample, and the table abstraction. Commands run from the benchmark
checkout; [Applications](index.md) identifies the recorded snapshot.

### Cutting the loop

The decoder loops over its input, and the input has any length up to
`NMAX`, so unrolling the loop to the export bound would not cover it. The
proof jobs replace the loop by an
[inductive cut](../guide/proof-controls.md#inductive-cuts). With $r$ the
read position, $w$ the write position, and $r_0$, $w_0$ their values at
entry, the invariant is

$$
r_0 \le r \le \mathit{end}, \qquad
w \ge w_0, \qquad
w - w_0 \le 2\,(r - r_0),
$$

the decoder state is valid, and it is the initial state while $r = r_0$.
The code after the loop sees an arbitrary state that satisfies the
invariant and has $r = \mathit{end}$.

### The proof

```console
$ sea-vc firedancer/hpack-huff-proof.mlir --lower --seam --widen-memory=4
...
object: name=obj.global.hp_in order=6 kind=global base=134520832 size=4096 align=16
object: name=obj.global.hp_out order=7 kind=global base=134529024 size=8192 align=16
object: name=obj.global.huff_decode_table order=8 kind=global base=134545408 size=16448 align=16
vc-time: 0.021
...
seam.premises: assumed accesses=40 conditions=9
solve-time: 0.424
result: unsat
```

The contract holds for every input length up to `NMAX`, under the
assumption that the 40 reported accesses stay in their objects.

### A mutant

The mutant `hpack-huff-mut-extra` makes the decoder write an extra zero
byte for each input byte, three bytes where the original writes at most
two.

```console
$ sea-vc firedancer/hpack-huff-mut-extra.mlir --lower --seam --widen-memory=4
...
seam.premises: assumed accesses=41 conditions=10
solve-time: 0.210
result: sat
...
memread: site=5 addr=134520832 width=8 value=1 obj=&global.hp_in[0]
...
nondet: site=9 callee=nd_ulong width=64 value=4096
...
replay: assert-failed
replay: assert-at: OUT/nghttp2_hd_huffman.c:50:3
...
validate: checked=161 mismatches=0 dontcare=1
```

One iteration is enough. The solver chose $n = 4096$, and the cut starts
the iteration at the first input byte ($r = r_0$, $w = w_0$), with
`hp_in[0]` = `0x01`; both table entries that the byte's two halves select
emit a symbol. The replay fails at line 50 of the copy of
`nghttp2_hd_huffman.c` that carries the cut (`OUT/` is the export's output
directory, where the modified sources are written): the loop head, where
the cut asserts its invariant again after the iteration. The claims are in
the harness, so the failing check is the cut's invariant: after one input
byte the mutant has written three, and $w - w_0 \le 2\,(r - r_0)$ no
longer holds. This is a run of the cut program, which starts the
iteration from a havocked state that satisfies the invariant.
[Counterexamples](../guide/counterexamples.md#reading-a-counterexample)
reads this output line by line.

![The decoder reads the n input bytes and writes at most two output bytes per input byte through the decode table; the mutant writes three, and the cut's invariant fails](../img/firedancer-hpack-huffman.svg)

*Each input byte selects two table entries and writes at most one symbol
for each, which the cut's invariant $w - w_0 \le 2\,(r - r_0)$ states; the
mutant's extra zero byte makes three bytes from one, and the invariant
fails at the loop head.*

### The same run as JSON

An agent asks for JSON and selects what it needs. `--config=seam` loads
the shipped profile that sets `--lower --seam`:

```console
$ sea-vc firedancer/hpack-huff-mut-extra.mlir --config=seam --widen-memory=4 --format=jsonl > run.jsonl
$ jq -r 'select(.kind=="stat" and .key=="vc.config").value' run.jsonl
.../profiles/seam.cfg
$ jq -c 'select(.kind=="stat" and .key=="seam.premises") | {value, accesses, conditions}' run.jsonl
{"value":"assumed","accesses":41,"conditions":10}
$ jq -r 'select(.kind=="result").value' run.jsonl
sat
$ jq -c 'select(.kind=="replay") | {status, at}' run.jsonl
{"status":"assert-failed","at":"OUT/nghttp2_hd_huffman.c:50:3"}
$ jq -c 'select(.kind=="validate") | {checked, mismatches}' run.jsonl
{"checked":161,"mismatches":0}
```

The run records which profile file it loaded (`vc.config`).

### The decode table

The model in the counterexample also chose entries of
`huff_decode_table`:

```text
memread: site=7 addr=134545413 width=8 value=128 obj=&global.huff_decode_table[5]
```

The table is a constant in nghttp2, but the exporter used for this
tutorial dropped initializers over 16 KiB, and the table has 16448 bytes.
(SeaHorn from dev18 commit 67474bf6 on exports such initializers as
`sea.mem.fill`.) The exported program leaves
the table unconstrained. The proof assumes, at each read, the one property
of an entry that it needs: the entry's next state is valid. This property
was checked natively over all entries of the real table. The proof
therefore holds for any table with that property, and a counterexample
may use entries that differ from nghttp2's. This is an exporter gap
([Known limitations](../reference/limitations.md)).
