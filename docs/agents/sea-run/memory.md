# sea-run: Abstract programs and memory safety

The details behind the `sea-run --help` category `memory` and the workflow topic `sea-run --agent=memory`, which points here. Sections: the reference text of the area, its commands, its output lines, and every option of the category with its full description (`--help` shows one line each). [sea-run reference](index.md) lists the pages.

## Reference

<a id="abstract-programs"></a>ABSTRACT PROGRAMS:

```text
ABSTRACT PROGRAMS (!sea.ptr) run directly: pointers are (object, offset);
null, freed and out-of-bounds accesses, double free and a free of a
pointer that is not a heap object's start (memory safety) stop the run with
an error (--defer-memory-errors: see DEFERRED); ptr.to_int, ptr.from_int of
non-zero, and reading a pointer cell as an integer stop it too (no
addresses before placement: limits, never deferred), except for null under
addr0-is-null (default on: address 0 is null; zero bytes read as a pointer
are null, null's bytes read as an integer are 0, ptr.to_int of null is 0).
A sea.memhavoc of the null pointer (offset 0) is a no-op by default (an open
semantics decision: counted, warned interp.memhavoc-null-noop;
--memhavoc-null=error makes it a memory-safety error).

```

<a id="deferred"></a>DEFERRED (`--defer-memory-errors`): what the run does past a violation, how it ends, what a finding means and why it is not a VC counterexample past the violation: [Deferred memory errors](../../reference/fuzzing.md#deferred-memory-errors). Under `--fuzz`: [Failures, memory-safety checks and limits](../../reference/fuzzing.md#failures-memory-safety-checks-and-limits).

<a id="memory"></a>MEMORY:

```text
MEMORY: executed in place. Every memory update must be marked `inplace`
and consume the current version of its chain, else status: error.
Loads, memmove sources and is_modified may read earlier versions: they
see the current contents (a Mem-SSA no-clobber claim, Memory.md), with the
warnings interp.load-earlier-version, interp.memmove-earlier-version,
interp.is-modified-earlier-version.
Word layouts (`!sea.mem<..., iC, aligned|unaligned>`): a cell is k bytes;
an input cell is keyed by its start byte. aligned: an access off a word
boundary, or to an object aligned below k, is an error; unaligned: an
access overlapping a cell that starts elsewhere is an error (accesses must
match), in any order: every cell touched counts (inputs, stores, the
mem.const fill, each cell of a memhavoc). Range-op lengths must be whole
cells.
Shadow memories (a chain from `sea.mem.const ... shadow` or
`sea.mem.nondet ... shadow`): no bounds, null or liveness check of their
accesses (interp.shadow-outside counts those outside their object). An
arbitrary one's cells are inputs like a data nondet memory's, for any key:
<site>@<object>+<offset> past the end, of null (null+<offset>) or of a
freed object (docs/design/ShadowMemories.md, section 11).
```

<a id="box"></a>CLAIMS OVER AN INDEX BOX:

```text
CLAIMS OVER AN INDEX BOX: `sea.box.all` (docs/design/BoxAll.md) is
evaluated at every index of its box (unsigned, upper bound exclusive; an
empty box is 1), each body op one step: a box too large to run ends at the
step limit. The lowered program (sea-vc) checks one arbitrary index
instead (nondet `box.all.<tag>.<d>`); both are runnable.
`sea.box.set` (docs/design/BoxSet.md) runs its body once per written cell,
t = 0 .. min(n, 2^(w-a)) - 1 (the clamp), each body op one step; a data
memory's run is checked whole first, as memset (nothing when n = 0), at
most 2^20 cells; a shadow memory's is not checked.
```

<a id="ptr-index"></a>GEP PROMISES: `interp.ptr-index-promise` is a warning at an executed access whose address carries the poison of a `sea.ptr.index` whose no-wrap promise broke (LLVM poison: through every value op and through memory; other uses are silent); more than 65535 distinct sets of such promises in one run is status: error (a limit; `--max-poison-sets`, hidden, lowers the cap).

Programs that need addresses (`ptr.to_int`, `ptr.from_int` of non-zero) run after placement: [Programs that do not run](../../reference/fuzzing.md#programs-that-do-not-run).

## Commands

```text
  sea-run p.mlir --defer-memory-errors      # classify memory errors (DEFERRED)
  sea-run p.mlir --fuzz=10000 --defer-memory-errors --fuzz-out=o1
                                            # fuzz.memory-safety findings, exit 4
  sea-run p.mlir --memhavoc-null=error      # memhavoc of null: a memory-safety error
  sea-run p.mlir --addr0-is-null=false      # address 0 is not the null pointer
```

## Output lines

`reached:`, `message:`, `deferred:`, `interp.shadow-outside:`, `assume.addr0-is-null:`, `assume.memhavoc-null-noop:`: [Output and prints](output.md#output).

## Options

The full descriptions; `sea-run --help` shows one line each.

- `--defer-memory-errors`: Go on past a memory-safety violation (null, out of bounds, freed, bad free); it is a finding (status memory-error, exit 4) only if the run then reaches the end or a failing assert, not if an assume blocks it, nor at the step limit or an interpreter limit ([Deferred memory errors](../../reference/fuzzing.md#deferred-memory-errors)). Not with `--reach-targets` or `--fuzz-reachable`.
- `--addr0-is-null`: The named assumption addr0-is-null (default on): address 0 is the null pointer, so all-zero bytes loaded as a pointer are null, null's bytes loaded as an integer are 0, ptr.to_int of null is 0 (`assume.addr0-is-null: uses=<n>` when relied on); =false: those stop the run (false in some embedded and kernel environments) ([Memory-Step2](../../design/Memory-Step2.md))
- `--memhavoc-null=<value>`: sea.memhavoc of the null pointer in an abstract program: noop (default; an open semantics decision, counted as `assume.memhavoc-null-noop: uses=<n>`, warning interp.memhavoc-null-noop) or error (a memory-safety error, as any access through null)
    - `=noop`: a no-op
    - `=error`: a memory-safety error
