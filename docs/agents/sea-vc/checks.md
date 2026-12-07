# sea-vc: Discharge jobs and named assumptions

The details behind the `sea-vc --help` category `checks` and the workflow topics of `sea-vc --agent`, which point here. Sections: the reference text of the area, its commands with their notes, its output lines and jsonl records, and every option of the category with its full description (`--help` shows one line each). [sea-vc reference](index.md) lists the pages.

## Commands

```text
  sea-vc p.mlir --lower --check-align      # discharge jobs of trusted
  sea-vc p.mlir --lower --check-ptr-index  #   front-end facts: assert every
                                 #   `align` / every used GEP no-wrap
                                 #   promise, drop the program's asserts;
                                 #   unsat = they hold (one job at a time)
  sea-vc p.mlir --check-inb --lower --seam --ackermannize=off
                                 # the A-INB discharge job (abstract
                                 #   program): a bounds check before
                                 #   every access, the program's asserts
                                 #   dropped, checks proved with
                                 #   constants removed, one part per
                                 #   check left (earlier checks assumed),
                                 #   each part a sea-vc run of its own;
                                 #   check-inb.part: per part,
                                 #   check-inb.parts: summary,
                                 #   check-inb.discharges: the premises
                                 #   an unsat discharges; unsat iff every
                                 #   part is unsat (docs/design/CheckInb.md)
                                 #   the parts' solver: Yices if built in
                                 #   (else z3), --solver= wins; z3 gets
                                 #   --ro-arrays=uf (check-inb.solver:)
  sea-vc p.mlir --check-inb ... --ptr-meta-addr=check
                                 # the fat-pointer metadata also records
                                 #   its address; a bounds check through a
                                 #   pointer loaded from memory requires
                                 #   it (an integer store over a pointer
                                 #   leaves stale metadata: the check
                                 #   fails; it rests on ptr-int-copy-inb
                                 #   when integer loads copy pointer
                                 #   memory or a pointer write may cover
                                 #   part of another). Default off: the
                                 #   discharge rests on ptr-meta-intact
                                 #   (under=)
  sea-vc p.mlir --check-inb ... --vcgen-only --check-inb-dir=d
                                 # write d/part-<i>.mlir, d/parts.cfg
                                 #   (the expanded part options) and
                                 #   d/manifest.json (each part's argv,
                                 #   run in d), run none: result: none
  sea-vc p.mlir --lower --range-fold=check  # its paranoid job: assert
                                 #   every fold instead, drop the
                                 #   program's asserts; unsat = every
                                 #   fold valid (docs/design/RangeFold.md)
```

## Output lines

The lines of this area; what each means is in [Output formats and exit codes](../../reference/output-formats.md):

- [`check-inb`](../../reference/output-formats.md#lines-of-checks)
- [`check-inb.solver`](../../reference/output-formats.md#lines-of-checks)
- [`check-inb.split`](../../reference/output-formats.md#lines-of-checks)
- [`check-inb.ptr-meta`](../../reference/output-formats.md#lines-of-checks)
- [`check-inb-dir`](../../reference/output-formats.md#lines-of-checks)
- [`check-inb.manifest`](../../reference/output-formats.md#lines-of-checks)
- [`check-inb.part`](../../reference/output-formats.md#the-a-inb-discharge-job)
- [`check-inb.part-error`](../../reference/output-formats.md#the-a-inb-discharge-job)
- [`premise.failed`](../../reference/output-formats.md#text)
- [`check-inb.parts`](../../reference/output-formats.md#the-a-inb-discharge-job)
- [`check-inb.part-diags`](../../reference/output-formats.md#the-a-inb-discharge-job)
- [`check-inb.discharges`](../../reference/output-formats.md#the-a-inb-discharge-job)
- [`assume.ptrint-provenance`](../../reference/output-formats.md#text)
- [`assume.ptr-meta-intact`](../../reference/output-formats.md#text)
- [`vc.ptr-meta-root`](../../reference/output-formats.md#text)
- [`assume.ptr-int-copy-inb`](../../reference/output-formats.md#text)
- [`assume.unroll-bound`](../../reference/output-formats.md#text)
- [`assume.memhavoc-null-noop`](../../reference/output-formats.md#text)
- [`assume.addr0-is-null`](../../reference/output-formats.md#text)
- [`assume.a-sep`](../../reference/output-formats.md#text)
- [`assume.a-null`](../../reference/output-formats.md#text)
- [`assume.a-nowrap`](../../reference/output-formats.md#text)
- [`assume.a-inb`](../../reference/output-formats.md#lines-of-checks)
- [`assume.memset-bound`](../../reference/output-formats.md#text)
- [`assume.symbolic-size-bound`](../../reference/output-formats.md#text)

## jsonl records

The records of this area (`--format=jsonl`): `check-inb`, `check-inb.solver`, `check-inb.split`, `check-inb.ptr-meta`, `check-inb-dir`, `check-inb.manifest`, `check-inb.part`, `check-inb.part-error`, `check-inb.parts`, `check-inb.part-diags`, `check-inb.discharges`, `premise`. Their fields: [Output formats and exit codes](../../reference/output-formats.md#jsonl).

## Options

The full descriptions; `sea-vc --help` shows one line each.

- `--check-inb`: With `--lower --seam --ackermannize=off`, on an abstract program: the A-INB discharge job: a bounds check before every access (`sea-check-inb`) instead of the program's assertions, which are dropped; one part per check left (`sea-split-asserts`, the earlier checks assumed), each part an ordinary safety query in a process of its own; `result: unsat` iff every part is unsat: every access stays in its object (within the bound). The parts run with `--solver=yices` when the binary has Yices (else z3, said in `check-inb.solver:`), an explicit `--solver=` wins, and with z3 `--ro-arrays=uf` unless `--ro-arrays=` is given (`--ro-arrays=array` under a `--z3-logic` with arrays but no `UF`; a logic with neither is refused) ([The A-INB discharge job](../../design/CheckInb.md))
- `--check-inb-dir=<dir>`: With `--check-inb`: keep the parts (`part-<i>.mlir`), `parts.cfg`, `manifest.json` and the outputs (`part-<i>.jsonl`, `part-<i>.err`) in this directory, self-contained (paths relative to it); default: a temporary one, removed. With `--vcgen-only`: write the parts and the manifest, run none, `result: none` ([manifest](../../design/CheckInb.md#the-manifest))
- `--check-inb-static`: With --check-inb: the static discharge of checks proved with constants (tier (a); default on; off: every check is a part)
- `--check-inb-keep`: With --check-inb: keep the temporary job directory (parts, manifest.json, outputs) and print its path (check-inb-dir: \<path\>); for debugging
- `--check-inb-max-time=<s>`: With --check-inb: start no part after this many seconds (0: no limit); the parts not run are skipped, the verdict unknown
- `--check-align`: With `--lower`: the A-ALIGN discharge job: assert every `align` promise of a load / store / memset / memmove (after placement, before widening) instead of the program's own asserts, which are dropped; unsat = every promise holds (within the bound)
- `--check-ptr-index`: With `--lower`: the paranoid job of the trusted GEP flags: assert the no-wrap promise (P1-P3) of every inbounds / nusw / nuw `sea.ptr.index` at the accesses that use it, drop the program's own asserts; unsat = every used promise holds (within the bound). Not with `--check-align` (docs/design/PtrIndex.md section 6)
- `--check-ptr-index-assume-asserts`: Diagnostic for --check-ptr-index, never a discharge: the program's asserts become assumes (circular with the main job)
