# sea-run: Inputs and the run

The details behind the `sea-run --help` category `run` and the workflow topics of `sea-run --agent` that point here (`run`, `replay`). Sections: the reference text of the area, its commands, its output lines and jsonl records, and every option of the category with its full description (`--help` shows one line each). [sea-run reference](index.md) lists the pages.

## Reference

<a id="inputs"></a>INPUTS:

```text
INPUTS: a module with sea.program ops (seaimp ops: run elaborated,
every seaimp.call inlined (seaimp.proc procedures, numbered as in sea-vc)
and sea-lower-seaimp on each program first, then the run of the result;
docs/design/Procedures.md), sea.func macros
(docs/design/PureFunctions.md) and sea.lemma lemmas (docs/design/Lemmas.md:
a sea.apply checks requires and ensures on the run's values, status
lemma-violated); any other top-level op is error
input.top-level-op (seaimp.proc procedures are admitted). --link=<file> (repeatable) links a side file of
sea.func macros before the run (link.side-op, link.symbol-clash,
link.fp-env-mismatch, link.module-attr-mismatch; the merged module is
verified once; a definition replaces a body-less
declaration of its signature, link.signature-mismatch; a call of an
undefined declaration is interp.call-undefined). A sea.call runs the macro's body on the operands,
one step per op (a step limit inside it stops at the callee's op). Loops run with the context of each
site: the iteration indices of its enclosing loops (WTO components),
outermost first, as sea-unroll names its copies (`[7] ctx [3, 0]`); a
site has one value per (site, context). An irreducible CFG (which
sea-unroll refuses) runs without contexts: one value per site, no ctx=.
docs/design/Unroll.md. A sea.loop (docs/design/PureLoops.md) runs its
body per iteration: a site in iteration n of a loop in context c reads
(site, c+[n]); a memory input must be the current version of its chain
(else error interp.loop-input-version); a loop that never exits stops at
--max-steps (step-limit, a cut-off, not a verdict).
--input values are decimal, negative decimal, or 0x-hex, and must fit
the nondet's width (a negative v means
2^w + v); a float nondet (f64, f32, f16, bf16) takes the bits of its format
(0x3FC00000 is 1.5 : f32; docs/design/FloatingPoint.md, 5.1), and float
ops need the module's sea.fp_env (fp.env-missing; the run prints fp.env:). The key is the site number in `sea.nondet "<callee>" [<site>]`,
or a callee that names exactly one value site (a cell key: a
sea.mem.nondet name of one memory site), in --input and in --input-file
lines (`pick=3`, `m@5=1`); a key of decimal digits is always a site
number; an unknown or ambiguous name is an error listing the sites or
names. --input-file's `nondet:` lines (a saved run) match by site=; one
whose callee= is not that site's callee is warned
interp.input-callee-mismatch (a run of another program; the value is still
used). --input-match=callee matches them by callee= instead (one value
site per callee; memread: lines are an error then; two sites of the run
onto one site here are an error);
<site>@[<i>,<j>,...] gives a site in one context only (wins over
<site>, which holds in every context; `[]` is the empty context, and
`<site>@[]` holds there only; an entry `*` is the summary context of a
summarized sea.loop, `<site>@[*]`, docs/design/PureLoops.md D6); a site
given twice in --input, in
--input-file or between them is an error (`interp.input-duplicate`),
except that the `nondet:` / `memread:` records of a saved run may repeat a
key in --input-file: the last one wins (for the output of `sea-vc --split-asserts`, one model per
part, lines tagged `part=<i>`, keep one part's lines);
for a memory cell, <site>@<addr> with the site of `sea.mem.nondet` or
`sea.memhavoc` (the cell's initial or havocked value), or
<site>@<object>+<offset> for abstract memories (objects are named as in the
segment map: stack.<site>, heap.<site>, global.<name>; in a context
stack.<site>.<i>.<j>), and <site>@[<ctx>]@<addr> for a cell of a memory
made in one context. Cells are asked
lazily, only when read; --missing applies to them too.
fn.<name>@<arg>[,<arg>...]=<value>: the value of the sea.uf function
<name> (a body-less sea.func marked sea.uf, docs/design/
UninterpretedFunctions.md, section 7) at those argument bits (unsigned
decimal or 0x hex, no sign; a float argument is its bits); a comma
between the arguments of a row does not split --input's list. A call
asks once per argument tuple in a run (equal arguments, equal values);
a tuple without a row takes --missing (error: interp.uf-value). A row
naming no sea.uf declaration, of another arity, or with an argument
wider than its type is interp.input-fn. The run prints each value as a
`fnval:` line, which --input-file reads back. A key starting with `fn.`
is always such a row: a nondet whose callee starts with `fn.` is given
by its site number (by name it is a malformed row, an error).
The same rows give the table of a math op with a declared bound
(`sea.fp.sqrt upward %x ulp 1`, docs/design/FpMath.md 6.2): <name> is its
function, `sea.fp.<op>.<type>.<mode>.ulp<n>` (mode rne, rtn, rtp, rtz,
rna), one argument. A row's value must be within the bound
(interp.fp-bound: the reference and the distance); a row of a math op
without ulp is interp.fp-exact (its only value is the reference); a
name no op of the module has is interp.input-fn. Without a row the
value is the reference, under --missing=random a value drawn within the
bound (special inputs: the reference); the fuzzer draws within the bound
too. Values other than the reference print as `fnval:` lines, and
`fp.table: fn= rows= input= random=` counts each function's values.

With `--link=<file> --link-override-uf`, a definition replaces the `sea.uf`
declaration of its name and the run computes that function by its body. A
counterexample of sea-vc carries `fnval:` rows of the function; they are
still accepted: each row of an overridden function is compared with the
body's value at its argument when the run reaches it, and the run uses the
body's value. A row that differs warns
`interp.fn-row-overridden-differs` (the function, the argument, both values;
with the float forms for float types, as `fnval:` shows them): the
counterexample relied on a table value the body does not compute. A row that
agrees is silent. The line `fnrows: overridden=<f>[,<g>...] agree=<n>
differ=<n> unused=<m>` counts them (`unused`: rows whose argument the run
did not reach); it is printed when a row of an overridden function was
given (jsonl kind `fnrows`). Without `--link-override-uf` a row of a
function that is not a `sea.uf` declaration is `interp.input-fn`, as before.
Rows of bounded math ops are not affected (they are not overridable). The
fuzzer does not compare rows (it accepts them and ignores them for an
overridden function).

```

A corpus file (`--input-file`, `--corpus`, the files `--fuzz-out` and `--reach-witness` write) holds one input, one assignment per line in the `--input` syntax, or the `nondet:` / `memread:` lines of a saved `sea-run` or `sea-vc` text output: [Corpus files](../../reference/fuzzing.md#corpus-files).

<a id="replay-sources"></a>Replaying the inputs of another tool's run. `sea-run p.mlir --input-file=<file>` reads:

- the text output of `sea-vc` on `sat` (its `nondet:`, `memread:` and `fnval:` lines; `ctx=` kept). `sea-vc --split-asserts` prints one model per part that printed one, each line ending in ` part=<i>`: keep one part's lines (`grep 'part=<i>$'`), since the lines of several parts are merged silently, the later part's value winning;
- the `failure-<trial>.txt` and `cov-<trial>.txt` files of `--fuzz-out`;
- the `reach-<k>.txt` witnesses of `sea-run --reach-witness` and `sea-vc --reach-witness` (their header says on which program, the input or the lowered one);
- a saved `sea-run` text run.

How two of these are read:

- A `sea-vc --lower` counterexample of an abstract program comes from the placed program, and `sea-run --input-file` (or `--corpus`) keys its `memread:` lines by their `obj=` (the rule: [Corpus files](../../reference/fuzzing.md#corpus-files)). A line it cannot key so is an error naming the cause: no `obj=` (an address in no object), or a `width=` that is not the memory's cell width (`sea-vc --widen-memory`). The lowering may also not read a cell the input program reads (a read it removed, or one at another site: a `sea.memhavoc` of a fresh object is dropped, its cells read from the memory's root) and gives a pointer stored in memory as address bytes: the run then stops (`no input for cell ...`, `load of a pointer from cells that do not hold one whole pointer`), and the error says that the inputs came from a placed run. In every case run the program sea-vc encoded instead (`sea-vc p.mlir --lower --print-lowered=low.mlir`, then `sea-run low.mlir --input-file=out.txt`), or let `sea-vc --replay-original` run the input program on the model.
- `--input-file` reads text: a JSON object line (a `--format=jsonl` run) is an error (`bad corpus line ..., a JSON line`). Convert with `jq -r .text run.jsonl > run.txt`.

## Commands

```text
  sea-run p.mlir --input=0=5,1=-1           # nondet site 0 := 5, site 1 := -1
  sea-run p.mlir --input=2@16=7             # cell 16 of the memory at site 2 := 7
  sea-run p.mlir --missing=zero             # unlisted sites read 0
  sea-run p.mlir --missing=random --seed=7  # unlisted sites random, reproducible
  sea-run p.mlir --trace                    # also print every computed value
  sea-run m.mlir --program=main             # pick one of several programs
  sea-run p.mlir --input-file=f.txt         # inputs from a corpus file
  sea-run p.mlir --input=pick=1             # by callee (one site of that name)
  sea-run p.mlir --input-file=run.txt --input-match=callee  # another program's run
```

## Output lines

`program:`, `nondet:`, `memread:`, `value:` (with `--trace`), `status:` and the lines after it, `steps:`: [Output and prints](output.md#output) lists them; the status values are `halted`, `assert-failed`, `assume-blocked`, `step-limit`, `lemma-violated` (a `sea.apply` whose lemma's requires holds and ensures does not: a counterexample to the lemma, [Lemmas.md](../../design/Lemmas.md); for an axiom (its guard `when` holds and ensures does not; a false requires is `assert-failed`, as for a theorem), or a lowered axiom instance that is false, the axiom is false for the function the run computes; an axiom marked `trigger` is checked at each application of its function, message `axiom violated: @A (trigger) ...`: [Lemmas.md](../../design/Lemmas.md#axioms)), `memory-error` and `error`.

## jsonl records

`program`, `nondet`, `memread`, `value`, `status`, `stat`: [Output formats](../../reference/output-formats.md#jsonl).

## Options

The full descriptions; `sea-run --help` shows one line each.

- `--program=<name>`: Program to run (default: the only one); several programs and no `--program` is an error.
- `--link=<file>`: A side file of sea.func macros (docs/design/PureFunctions.md, section 4), linked into the input before the run; repeatable, in order, text or bytecode. A side file holds sea.func ops only (error `link.side-op`); a symbol defined twice (input and side file, two side files, one file twice) is error `link.symbol-clash`, naming both positions; a side file states the module's `sea.fp_env` or none; with none it has no FP op (error `link.fp-env-mismatch`); any other module attribute of a side file is the module's, same name and value (error `link.module-attr-mismatch`, never carried into the module; the side module's name is not linked). The merged module is verified once: calls may name macros of any file, recursion across files is `call.recursive`. The macros keep their side-file positions. A body-less `sea.func private @f(...) -> i1` in the input is a declaration: a side file's definition of the same signature replaces it (`link.signature-mismatch` otherwise); a call of a declaration left undefined anywhere in the module (any program or macro, selected or not) is error `interp.call-undefined`, exit 1, checked once before any run, fuzz loop or served request (sea-vc: `call.undefined`, the same rule). A `--reach-witness` file's `replays on:` names the `--link` options.
- `--link-override-uf`: With `--link`: a definition replaces a `sea.uf` declaration of its name (same signature; the attribute dropped, warning `link.uf-overridden`), so the function is its body; without it such a definition is `link.uf-defined` ([UninterpretedFunctions](../../design/UninterpretedFunctions.md), section 7). Default off
- `--input=<site[@addr]=value>`: Value of a nondet site (\<site\>=\<value\>) or of a memory cell (\<site\>@\<addr\>=\<value\>); the site may be a callee (memory: a sea.mem.nondet name) that names one site; `fn.<name>@<args>=<value>`: a value of a sea.uf function. A comma-separated list; a comma inside a context (`7@[3,0]=v`) or between a row's arguments (`fn.f@1,2=3`) is not a separator. Keys and values: [Reference](#inputs).
- `--input-file=<file>`: Read inputs from a corpus file (one --input assignment, or nondet: / memread: line, per line); a directory is an error (give one corpus file).
- `--input-match=<value>`: How --input-file's nondet: lines name their site; only with `--input-file`
    - `=site`: by site= (default; a callee= that differs from the site's is warned)
    - `=callee`: by callee=, which must name one value site (a saved run of another program; memread: lines are an error)
- `--missing=<value>`: What a site, cell or sea.uf call without an input gets
    - `=error`: stop with an error (default)
    - `=zero`: zero
    - `=random`: a random value (see --seed)
- `--seed=<ulong>`: Seed for --missing=random and --fuzz (default 0)
- `--max-steps=<ulong>`: Step limit (default 1000000); a run past it ends with status `step-limit`; under `--fuzz`, the limit of each trial.
- `--trace`: Print every computed value (`value:` lines)
- `--max-poison-sets=<ulong>` (hidden): Most distinct sets of broken ptr.index promises a run tracks (at most 65535; past it: a limit error); default 65535. A test knob, lowered to reach the limit error cheaply.
