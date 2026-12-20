# The loops file

The loops file describes the loops of each program and the bound sea-unroll
uses for each, as JSON. It is a stable format for external tools: a tool
reads it to see the loop structure, sets bounds per loop, and passes it
back. The design is in [Unroll.md](../design/Unroll.md).

- `sea-vc --lower --unroll=k --unroll-loops-out=<file>` writes it for the
  selected programs (all of them without `--program`), before the
  unrolling. After `--unroll-check-cuts` it is written again with the
  cut check's answer and the reached cuts of each loop. Without `--unroll`
  the bounds are `null` and the run goes on as without the flag.
- `sea-opt --sea-dump-loops='out=<file> bound=<k> at=<head>=<k>,...'`
  writes it for every program of the module (`out` defaults to stdout,
  `bound` to none). `sea-opt --sea-dump-loops='format=wto'` (with
  `edges=true` for the edge queries) prints the same loop structure as the
  weak topological order, a text form for people and tests on stderr; it
  has no bounds, no version and no `out`, `bound` or `at`. `format=json` is
  the default.
- `sea-vc --unroll=k --unroll-bounds=<file>` reads the per-loop bounds
  from it.

## Format (version 1)

```json
{
  "version": 1,
  "programs": {
    "main": {
      "bound": 3,
      "cut_check": {"status": "reached", "complete": true},
      "loops": [
        {
          "head": "1",
          "loc": "prog.c:12:3",
          "depth": 1,
          "bound": 3,
          "exits": ["5"],
          "reached": [],
          "children": [
            {
              "head": "3",
              "loc": "prog.c:14:5",
              "depth": 2,
              "bound": 3,
              "exits": ["4"],
              "reached": [[0, 3], [1, 3]],
              "children": []
            }
          ]
        }
      ]
    }
  }
}
```

Keys are printed in alphabetical order; readers must not depend on the
order.

| Key | Meaning |
|---|---|
| `version` | the format version, 1. A reader refuses another version. |
| `programs` | one object per program, by its symbol name (`sea.program @main`) |
| `bound` (program) | the bound of loops without one of their own (`--unroll`), or `null` when none is set |
| `cut_check` | only after `--unroll-check-cuts`: `status` as in `unroll-cuts:` (`unreachable`, `reached`, `unknown`, `error`); `complete` is true only when the status is `unreachable` or `reached` and no round stopped the check (`incomplete=`); false for `unknown` and `error`, where other cuts may be reachable |
| `loops` | the outermost loops, in the order of the program's weak topological order |
| `head` | the loop's head id: the first entry of the head block's `sea.block_ids`, or its position in the program when the program has no block ids (the ids sea-unroll stamps). It is the id that `unroll-bound-reached: head=` and `--unroll-at` use. |
| `loc` | the location of the head block's first op, `file:line:col`, or `null` |
| `depth` | 1 for an outermost loop, 2 for a loop inside it, ... |
| `bound` (loop) | the bound the loop gets: head executions per context, inside an outer loop per outer iteration; `null` when no bound is set |
| `exits` | the ids of the blocks outside the loop that an edge from the loop reaches |
| `reached` | only after `--unroll-check-cuts`: the contexts of the loop's cuts the check reached, each an array of integers, outermost first (`ctx=[0,3]` is `[0, 3]`), ordered by context; empty when none |
| `reached_uf_model` | only after `--unroll-check-cuts`, and only on a loop with such a cut: the contexts of `reached` that the check reached only with the model's table of an uninterpreted function (`--fp-math=uf`, or a `sea.uf` function), the cuts whose `unroll-bound-reached:` line ends with ` uf=model`; same form and order as `reached` |
| `children` | the loops directly inside this one |

Loops that share a head are one loop. An irreducible CFG is described
by its WTO components too, although sea-unroll refuses it.

## Reading bounds

`--unroll-bounds` reads `programs.<name>.loops[]`, recursively through
`children`, and takes `head` and `bound` of each loop; every other key is
ignored, so the smallest file is

```json
{"programs": {"main": {"loops": [{"head": "3", "bound": 8}]}}}
```

A loop whose `bound` is `null` or absent keeps `--unroll`. `version` may be
left out; if present it must be 1.

Head ids are per program. `--unroll-at` applies to every program sea-vc
unrolls: without `--program` it must name a loop head of every selected
program (a file names heads per program).

Precedence, per loop: `--unroll-at` on the command line, then the file,
then `--unroll`. `--unroll` is required: it is the bound of the loops that
the file and the command line do not name.

Errors (`unroll.bounds-file`, status 1): the file cannot be read or is not
JSON, another version, a program that is not in the input (the message
names the input's programs), a loop without a string `head`, a head named
twice in a program, a bound that is not a positive integer. A head that
heads no loop of its program is `unroll.unknown-head`, naming the
program's loop heads.

## Raising the bounds of reached cuts

After a cut check that reached cuts (status 9), the file names the loops
whose bound was too small: raise the `bound` of each loop with a
non-empty `reached` and run again with `--unroll-bounds`. Cuts behind a
reached cut can show up only in the next run (Unroll.md, "The cut"), so
a tool repeats until the check is `unreachable`.

```console
$ sea-vc --lower --unroll=2 --unroll-check-cuts --unroll-loops-out=loops.json p.mlir
unroll-bound-reached: head=1 ctx=[2]
unroll-cuts: reached cuts=2 reached=1
$ python3 -c "import json; f = json.load(open('loops.json')); \
  [l.update(bound=l['bound'] + 2) for p in f['programs'].values() \
   for l in p['loops'] if l['reached']]; json.dump(f, open('loops.json', 'w'))"
$ sea-vc --lower --unroll=2 --unroll-check-cuts --unroll-bounds=loops.json p.mlir
unroll-cuts: unreachable cuts=2 reached=0
```

(The one-liner walks the outermost loops only; a tool walks `children`
too.) The same structure with the same bounds gives the same unrolling:
reading back an unedited file changes nothing but the report of the
bounds (`at=` lists every loop the file names).
