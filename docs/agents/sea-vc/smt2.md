# sea-vc: The query as SMT-LIB

The details behind the `sea-vc --help` category `smt2` and the workflow topics of `sea-vc --agent`, which point here. Sections: the reference text of the area, its commands with their notes, its output lines and jsonl records, and every option of the category with its full description (`--help` shows one line each). [sea-vc reference](index.md) lists the pages.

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

Kind, then fields (`--format=jsonl`).

```text
  smt2          (--smt2) the query in text (its header, the query, its
                `; sea.block-ids` lines); the statistics follow as records on stdout (text
                mode: stderr)
  terms         (--terms) the query as a term file in text; the statistics
                follow as records on stdout (text mode: stderr)
```

## Options

The full descriptions; `sea-vc --help` shows one line each.

- `--smt2`: Print the query as SMT-LIB and exit
- `--terms`: Print the query in the arena term format (docs/design/ArenaFormat.md) and exit: the query --smt2 prints, pure bit-vector / Boolean or an error (vc.terms-not-bv); read it with sea-terms
- `--smt2-dialect=<value>`: The SMT-LIB of --smt2, --split-smt2 and --ack-relax-smt2 (z3's printer; include/sea/Expr/Smt/Smt2Dialect.hh)
    - `=z3`: the query z3 solves, under z3's names (default); a construct Yices or Bitwuzla does not read is named in the header and warned (smt2.nonportable.\<name\>)
    - `=portable`: for z3, Yices and Bitwuzla: z3-only predicates (mul overflow, bvredor / bvredand) expanded exactly; what has no portable form is warned
- `--vcgen-only`: Stop once the VC is generated (after the solver boundary and the checks of the query): print the statistics and `result: none`, run no solver
