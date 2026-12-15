# sea-run: Runs driven over stdin

The details behind the `sea-run --help` category `serve` and the workflow topic `sea-run --agent=serve`, which points here. The reference, with the request and response fields, is [Driving the fuzzer from Python](../../reference/fuzzing.md#driving-the-fuzzer-from-python); `sea-fuzz-driver` (`utils/fuzz-driver.py` in a source checkout) is the reference driver. [sea-run reference](index.md) lists the pages.

## Reference

`--fuzz-serve` parses the program once, then reads one JSON request per stdin line and writes one JSON response per stdout line, flushed; EOF ends it, after a summary line (exit 0). Each request is one run, a trial of `--fuzz` on the values it gives (one value per site or cell per run); coverage is kept across requests. It takes `--program`, `--missing` (the requests' default), `--seed` (the random values of requests without a seed), `--max-steps` and `--defer-memory-errors`; not `--fuzz`, `--fuzz-time`, `--fuzz-out`, `--fuzz-dict`, `--fuzz-sites`, `--keep-going`, `--input`, `--input-file`, `--corpus`, `--trace` or `--format` (it always writes JSON lines). The program is a file: stdin holds the requests. The object names of abstract memories (`stack.1`) in request keys come from the `input` and `reads` of earlier responses.

## Commands

```text
  sea-run p.mlir --fuzz-serve < reqs.jsonl  # runs on given inputs
  sea-fuzz-driver p.mlir --strategy=strategy.json
```

## Output lines

`response`, `error` and `summary` records: [Responses](../../reference/fuzzing.md#responses).

## Options

The full descriptions; `sea-run --help` shows one line each.

- `--fuzz-serve`: Serve runs: read one JSON request per line on stdin, write one JSON response per line (docs/reference/fuzzing.md)
