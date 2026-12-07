# Reference

- [Background: SeaM](seam.md): the memory rewriter, the assumption it
  uses, and its sources.
- [The sea dialect](dialect.md): every operation, type and attribute,
  generated from the dialect's definitions.
- [Formal semantics (sea-bed)](semantics.md): the core of the sea
  dialect in Lean, and where its manual explains each operation.
- [The seaimp dialect](seaimp.md): variables and memory regions written
  over sea and lowered to it ([design](../design/SeaImp.md)).
- [Command line](cli.md): each installed tool and its main options (sea-vc and sea-run: overviews of the [sea-vc reference](../agents/sea-vc/index.md) and the [sea-run reference](../agents/sea-run/index.md)).
- [Output formats and exit codes](output-formats.md): the text lines, the
  JSONL records, and the exit status of each tool.
- [Logging](logging.md): log tags and levels, `--log`, `SEA_LOG`, and the
  event format.
- [Fuzzing](fuzzing.md): `sea-run --fuzz`, its corpus files and its
  output.
- [Counterexample notation](print.md): print operations, and how values,
  pointers and memory are shown.
- [Profiles](profiles.md): option files for `sea-vc`.
- [The reducer](reducer.md): `sea-reduce` and `sea-reduce-test`.
- [Verifier benchmarks and gates](benchmarks.md): the benchmark suites, their
  manifests, and the gate.
- [SeaM export](seam-export.md): `sea-seam-export` and its JSON format.
- [Known limitations](limitations.md).

The `--agent` guide of each tool is the most current reference for its
options and output lines. These pages do not repeat every option.
