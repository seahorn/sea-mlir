# sea-vc: The query as SMT-LIB

The details behind the `sea-vc --help` category `smt2` and the workflow topics of `sea-vc --agent`, which point here. Sections: the reference text of the area, its commands with their notes, its output lines and jsonl records, and every option of the category with its full description (`--help` or the help page shows one line each). [sea-vc reference](index.md) lists the pages.

## Reference

Names in the query are the names `sea-opt --mlir-use-nameloc-as-prefix` prints (%x, ^bb1); nondet constants are nd.\<site\>; with --seam an object base is obj.\<segment name\>: obj.\<kind\>.\<site or name\>, obj.nondet.\<site\> for a ptr.nondet, and obj.null (size 0, address 0) for sea.ptr.null (docs/design/SeaM-null.md). A site with a context (an unrolled copy, `[7] ctx [3, 0]`) appends the entries: nd.7.3.0, obj.stack.7.3.0; the replay's nondet: / memread: lines add ctx=\[3,0\].

## Commands

```text
  sea-vc p.mlir --smt2           # print the query (SMT-LIB) only: a
                                 #   header (; sea.smt2-dialect, one
                                 #   ; sea.smt2-nonportable <name> line per
                                 #   construct Yices or Bitwuzla does not
                                 #   read, warned smt2.nonportable.<name>),
                                 #   (set-logic ALL | --z3-logic), the query
                                 #   z3 solves, under z3's names
  sea-vc p.mlir --smt2 --smt2-dialect=portable  # for z3, Yices 2.8 and
                                 #   Bitwuzla 0.9: mul overflow (z3's
                                 #   bvumul_noovfl, ...) and bvredor /
                                 #   bvredand expanded exactly; z3 then solves
                                 #   another (equivalent) query. No portable
                                 #   form: const-array (not Yices), lambda,
                                 #   quantifiers, array-map/-default, as-array
  sea-vc p.mlir --lower --seam --terms > q.terms  # the query --smt2
                                 #   prints, in the arena term format
                                 #   (docs/design/ArenaFormat.md; atoms =
                                 #   the VC's symbol names; mul overflow /
                                 #   bvredor / bvredand in the portable
                                 #   form, terms.expanded: <name> on
                                 #   stderr; terms.nodes: <n>). Pure bit-
                                 #   vector / Boolean only: arrays (memory
                                 #   without --seam, a read --seam leaves
                                 #   to an array, --mem=lambda), lambdas,
                                 #   uninterpreted functions stop with
                                 #   vc.terms-not-bv naming them. Solve,
                                 #   rewrite or convert it with sea-terms
                                 #   (sea-terms --agent)
  sea-vc p.mlir --vcgen-only     # generate and check the VC, print its
                                 #   statistics and result: none; no solver
                                 #   of the query; --eq-audit runs (its own
                                 #   z3 checks); --vcgen-only skips
                                 #   --seam-check
                                 #   (warning vc.vcgen-only-check-skipped);
                                 #   not with
                                 #   --smt2
```

## jsonl records

The records of this area (`--format=jsonl`): `smt2`, `terms`. Their fields: [Output formats and exit codes](../../reference/output-formats.md#jsonl).

## Options

The full descriptions; `sea-vc --help` (the main ones) or `sea-vc --help-page=<category>` shows one line each.

- `--smt2`: Print the query as SMT-LIB and exit. With z3 (the default solver), z3's printer starts with a header: `; sea.smt2-dialect <dialect>`, one `; sea.smt2-nonportable <name>: read by <solvers>; <fix>` line per construct that Yices 2.8 or Bitwuzla 0.9 does not read (also the warning `smt2.nonportable.<name>`), `; sea.z3-logic <L>` when `--z3-logic` set the in-process logic, and `(set-logic ALL)` (z3 sets up for ALL as for no logic; Yices reads no query without a logic). Other solvers print their own query: `--solver=bitwuzla` gives Bitwuzla's `(set-logic QF_BV)` (or its logic, `QF_BVFP` with float ops) and no header; there the bits of each float result are a constant `fp.bits!<n>`, declared, with its definition asserted, `(assert (= ((_ to_fp e p) fp.bits!<n>) <FP term>))` (Bitwuzla has no `fp.to_ieee_bv`); `--solver=yices` prints nothing (warning `yices.smt2-unimplemented`)
- `--terms`: Print the query in the arena term format (docs/design/ArenaFormat.md) and exit: the query --smt2 prints, pure bit-vector / Boolean or an error (vc.terms-not-bv); read it with sea-terms
- `--terms-arrays`: With --terms: bit-vector arrays (select, store, const-array) in the arrays layer, header `sea-terms 2 bv arrays`, instead of the error vc.terms-not-bv; sea-terms reads them. Default off
- `--smt2-dialect=<value>`: The SMT-LIB of `--smt2`, `--split-smt2` and `--ack-relax-smt2` (z3's printer: needs `--solver=z3`; include/sea/Expr/Smt/Smt2Dialect.hh). Its logic is `--z3-logic`'s (else ALL); a query outside it (arrays without `A`, quantifiers under `QF_`) is warned, `smt2.logic-mismatch`. No portable form, warned in both dialects: `const-array` (Yices), `lambda` (z3's, `--mem=lambda` without its simplifier), `quantifier` (Yices), `array-map`, `array-default`, `as-array`, `fp.to_ieee_bv` (z3 only; the float ops of [floating point](../../design/FloatingPoint.md))
    - `=z3`: the query z3 solves, under z3's names (default); the mul-overflow predicates `bvumul_noovfl`, `bvsmul_noovfl`, `bvsmul_noudfl` are z3's only; a construct Yices or Bitwuzla does not read is named in the header and warned (`smt2.nonportable.<name>`)
    - `=portable`: for z3, Yices and Bitwuzla: the mul-overflow predicates become the product at twice the width and a range test, `bvredor` / `bvredand` a comparison, all exact (z3 then solves a different but equivalent query); what has no portable form is warned
- `--vcgen-only`: Stop once the VC is generated (after the solver boundary and the checks of the query): print the statistics and `result: none`, run no solver of the query (`--eq-audit` still runs its own checks; `--seam-check` is skipped: warning `vc.vcgen-only-check-skipped`)
