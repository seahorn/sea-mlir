# sea-run: Exit status codes

Every exit status of sea-run, with its condition, its meaning and the next step; `sea-run --agent=status` prints the same as a table. The other tools' codes are in [Output formats](../../reference/output-formats.md#exit-codes). [sea-run reference](index.md) lists the pages.

| code | condition | meaning | next step |
|---|---|---|---|
| 0 | a run ended with status `halted`, `assert-failed`, `assume-blocked` or `step-limit` (any status but `error` or `memory-error`) | read `status:`: `assert-failed` is a bug if the inputs are feasible (the run reached a failing `sea.assert`), `assume-blocked` an infeasible input (not a bug), `step-limit` a cut-off (`--max-steps`), not a verdict | for `assert-failed`: `assert-at:` and `assert-path:` say where |
| 0 | `--fuzz`: the trials ran, assertion failures included | a failure is a `fuzz.failure` line (and the first one is printed as a plain run), not an exit status; no failure proves nothing | replay the failure's file with `--input-file`; no failure: `sea-vc` |
| 0 | `--fuzz-serve`: stdin ended | the summary line is the last | |
| 4 | status `memory-error` (`--defer-memory-errors`): a memory-safety violation on a run that then reached the end or a failing assertion; `--fuzz`: a memory-safety finding (`fuzz.memory-safety`) | a memory-safety bug of the program, like `sea-vc`'s 4 (A-INB), plus double free and bad free | replay its file with `--defer-memory-errors`; `at:` is the violation, `reached:` what made it reachable |
| 1 | error: bad input (e.g. `input.top-level-op`: a top-level op other than sea.program / sea.func; `link.side-op` / `link.symbol-clash` / `link.signature-mismatch`: a bad `--link` side file; `interp.call-undefined`: a call of a declaration no side file defines) or flags, a missing input value, an unsupported operation, a limit, a memory-safety violation without `--defer-memory-errors` | stderr names the kind (`Error: ... [kind]`; jsonl: diag records on stdout); a memory violation without the flag is not classified: a later assume may block the run | fix the input or the flags; classify a memory violation with `--defer-memory-errors` |
| 1 | `--fuzz`: a bad option or corpus file, an unwritable `--fuzz-out` or `--fuzz-coverage-out`, a bad `--fuzz-reachable` file | nothing was fuzzed, or the output was not written | fix the file or directory |
| 1 | `--fuzz`: a failure that does not replay (`fuzz.replay-mismatch`) | a bug in sea-mlir | reduce ([Minimizing a problem](../minimizing.md)) and report |
| 1 | `--fuzz-reachable`: a covered block that the `sea-vc --reach=blocks` file calls unreachable (`fuzz.reach-inconsistent`) | a bug of one of the two tools | reduce and report |
