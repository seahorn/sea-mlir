# sea-run reference

`sea-run --agent` prints a map of the tool: what it is for, which workflow answers which goal, the exit status codes and the list of workflow topics; `sea-run --agent=<topic>` prints one workflow. `sea-run --help` lists every option in one line, grouped in categories named as the pages below; `--help-hidden` adds the rarely used ones. These pages hold the details: the reference text of each area (or the section of the reference docs that has it), its commands, its output lines, and the full description of every option.

sea-run is the concrete interpreter for one `sea.program`: the golden semantics of the sea dialect. Values are computed by sea's op table (SMT-LIB bit-vector semantics), so its answer is the reference for what a program does on given nondet values; sea-vc replays its models in it. Evaluating bit-vector ops by hand gets the edge cases wrong (division by zero, the sign of srem, shifts by the width or more, wrap-around at the width), and tracing block arguments through a CFG by hand is slow: run it.

With `--fuzz` it runs the program many times on generated inputs. A failing trial is a concrete run that replays; a campaign without failures says nothing about the inputs it did not try, which `sea-vc` checks. Fuzzing is the cheap first step on a new program and a cross-check of a sea-vc answer ([Fuzzing campaigns](fuzz.md#with-sea-vc)).

| `--help` category | Page |
|---|---|
| `run` | [Inputs and the run](run.md) |
| `memory` | [Abstract programs and memory safety](memory.md) |
| `output` | [Output, prints, logs](output.md) |
| `fuzz` | [Fuzzing campaigns](fuzz.md) |
| `steer` | [Corpus, strategy, model coverage](steer.md) |
| `reach` | [Reach targets](reach.md) |
| `serve` | [Runs driven over stdin](serve.md) |
| (no options) | [Exit status codes](status.md) |
