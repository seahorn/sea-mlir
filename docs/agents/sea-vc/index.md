# sea-vc reference

`sea-vc --agent` prints a map of the tool: what it is for, which workflow answers which goal, the exit status codes and the list of workflow topics; `sea-vc --agent=<topic>` prints one workflow. `sea-vc --help` is the main page, kept short (agent harnesses cut long output): the options the common workflows run, in one line each, grouped in categories named as the pages below, and the list of help pages. Every other option is on the help page of its category, `sea-vc --help-page=<category>` (`sea-vc --help-page` lists them; `config` has none: its one option is in `--help`); each option is on exactly one of the two. `--help-hidden` lists every option, internal and test ones too. These pages hold the details: the reference text of each area, its commands with their notes, its output lines and jsonl records, and the full description of every option. The complete jsonl schema is in [Output formats and exit codes](../../reference/output-formats.md).

sea-vc verifies a sea.program with a SeaHorn-style verification condition: symbolic execution of each block (OpSem) plus a VC that connects blocks (block Booleans, edge conditions, block arguments). sat means the assertion can fail; the counterexample is then replayed in the interpreter (sea-run's semantics) and every computed value is checked against the model.

Compared with testing by hand, the VC is exhaustive over all nondet values; the replay turns a solver model into a concrete run you can trust (or exposes a VC bug).

An option that acts only with another one is an error without it (`--seam-check-timeout needs --seam-check`), with exit status 1; at a value that asks for nothing (`0`, empty, the default of a flag) it is accepted. So is an option that has no effect because of the input program (`--uf-instances-warn` for a program without axioms). The errors about a command line are reported together, before the input is read.


| `--help` category | Page |
|---|---|
| `solve` | [Solvers and limits](solve.md) |
| `smt2` | [The query as SMT-LIB](smt2.md) |
| `encode` | [Shape of the VC](encode.md) |
| `lower` | [The lowering and the input form](lower.md) |
| `unroll` | [Loops](unroll.md) |
| `memory` | [Memory and pointer encodings](memory.md) |
| `seam` | [SeaM](seam.md) |
| `ackermann` | [The Ackermann lowering](ackermann.md) |
| `checks` | [Discharge jobs and named assumptions](checks.md) |
| `split` | [Case splitting](split.md) |
| `reach` | [Reachability of check sites](reach.md) |
| `replay` | [Counterexamples: replay, prints, locations](replay.md) |
| `output` | [Output formats](output.md) |
| `slow` | [Slow runs and blowups](slow.md) |
| `config` | [Config files](config.md) |
| `uf` | [Uninterpreted functions, axioms, FP math ops](uf.md) |
| (no options) | [Exit status codes](status.md) |
