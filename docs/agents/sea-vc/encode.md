# sea-vc: Shape of the VC

The details behind the `sea-vc --help` category `encode` and the workflow topics of `sea-vc --agent`, which point here. Sections: the reference text of the area, its commands with their notes, its output lines and jsonl records, and every option of the category with its full description (`--help` shows one line each). [sea-vc reference](index.md) lists the pages.

## Commands

```text
  sea-vc p.mlir --lower --simplify   # the same normalization without SeaM
                                 #   (an error together with --seam, which has it on)
                                 #   (the plain VC); with --seam-stats too
  sea-vc p.mlir --seam --vc-fold-top-eqs=false  # the A/B baseline: by
                                 #   default (on where it applies: simplify
                                 #   on, no --reach, no --ack-relax; also
                                 #   under --smt2 / --split-smt2, where the
                                 #   query is equisatisfiable with the VC;
                                 #   vc.fold-top-eqs-status) the query's
                                 #   top-level facts T = c are substituted
                                 #   (concat facts by part, Boolean
                                 #   constants), simplified again to a
                                 #   fixpoint; after Ackermann the
                                 #   definitions x = c of constants leave
                                 #   the query for a model trail that
                                 #   extends the model (exact; an explicit
                                 #   --vc-fold-top-eqs with --reach,
                                 #   --ack-relax or no simplify is an error;
                                 #   --model-trail-out=<file>: the trail as
                                 #   JSON lines; --vc-fold-concat-ite=
                                 #   numeral|all|off: where the concat-ite
                                 #   hoist fires, default numeral,
                                 #   docs/design/FoldTopEqs.md)
  sea-vc p.mlir --seam --vc-defs=hidden  # named address sums, after
                                 #   Ackermann: index sums that share a
                                 #   prefix (a parser cursor) become fresh
                                 #   constants def.<k>, each defined from its
                                 #   parent's name (exact, no assumption).
                                 #   hidden: two bvule atoms per name (no
                                 #   equation: survives z3's solve-eqs);
                                 #   eq: an equation (solvers substitute it
                                 #   back); nest: no names, each shared sum
                                 #   one node (solver-neutral; z3 flattens
                                 #   it again); inline (default, not tuned):
                                 #   flat sums. docs/design/SumNames.md
  sea-vc p.mlir --vc-canonical-sums  # (off by default, not tuned) the
                                 #   last encoding step: every maximal
                                 #   bit-vector sum as P, P + c or
                                 #   (P + ~N) + c+1 over one leaf order (by
                                 #   base: x, zext x, low extract x),
                                 #   equalities with a sum side balanced
                                 #   (P + c = N), extracts kept on top of
                                 #   full-width sums, bitwise terms left
                                 #   alone. Exact; the in-process query and
                                 #   --smt2 alike. Not with --vc-defs.
                                 #   docs/design/CanonicalSums.md
  sea-vc p.mlir --solver-nary-sums  # (off by default, not tuned) an
                                 #   n-ary bvadd / bvmul / bvand / bvor /
                                 #   bvxor of the query reaches z3 as one
                                 #   n-ary app (the term z3 parses from the
                                 #   flat (bvadd a b c) of --smt2), not a
                                 #   right-nested chain of binary apps;
                                 #   Yices: one yices_bvsum (the same term);
                                 #   Bitwuzla: the left-associated chain
                                 #   either way. Every solver made with the
                                 #   run's configuration (verdict, --smt2,
                                 #   --split-smt2, --seam-check,
                                 #   --narrow-check, --reach)
  sea-vc p.mlir --vc-canonical-sums --vc-canonical-sums-neg=sub
                                 #   the negative leaves as (P + c) - N
                                 #   instead of (P + ~N) + c+1 (bvnot, the
                                 #   default, not tuned); auto: sub for
                                 #   --solver=yices, bvnot for z3 and
                                 #   Bitwuzla (also for --smt2)
  sea-vc p.mlir --vc-canonical-sums --vc-canonical-sums-inner=shared-leaf
                                 #   a sum used more than once stays one
                                 #   canonical node, a leaf of its parents
                                 #   (flatten: merged, the default, not
                                 #   tuned)
  sea-vc p.mlir --vc-canonical-sums --vc-canonical-sums-eq=unshared
                                 #   balance an equality only when a side
                                 #   is a sum with no other use (keep: none;
                                 #   balance: all, the default, not tuned)
  sea-vc p.mlir --vc-typecheck=false  # (default on) type-check the whole
                                 #   query before the solver: an
                                 #   ill-typed term is vc.ill-typed (a VC
                                 #   bug); prints vc.typecheck-time
  sea-vc p.mlir --vc-join=eq     # joins as fresh constants with guarded
                                 #   equalities (default ite: a block
                                 #   argument is ite over the incoming edges,
                                 #   as SeaHorn's --horn-vcgen-use-ite)
  sea-vc p.mlir --vc-join-cases  # experimental: each ite join built as a
                                 #   cases term and expanded at once (same
                                 #   query); prints the cases.* counters
  sea-vc p.mlir --vc-join-cases --vc-cases-reorder [--vc-cases-drop-default]
                                 # experimental, changes the query: merge
                                 #   pairs of a join with equal values (the
                                 #   moved pair's condition conjoins the
                                 #   negations of the conditions it skips);
                                 #   drop pairs equal to the default (their
                                 #   negation conjoined into later pairs)
```

## Output lines

```text
  cases.<counter>: <total> scalar=<n> memory=<n> companion=<n>
                                  (--vc-join-cases, experimental; stderr
                                  with --smt2: joins, arity.<n>, values,
                                  distinct-values, with-dup,
                                  redundant-values, all-equal,
                                  adjacent-equal-pairs, ite-folded-pairs,
                                  last-equal-default, nonadjacent-redundant,
                                  with-nonadjacent, default-not-most-frequent;
                                  with --vc-cases-reorder or
                                  --vc-cases-drop-default also reorder-joins
                                  (joins changed), reorder-merged-pairs,
                                  reorder-merged-adjacent,
                                  reorder-merge-negations,
                                  reorder-dropped-default,
                                  reorder-drop-negations, reorder-pairs
                                  (pairs left); include/sea/VC/JoinCases.h)
  vc.fold-top-eqs-status: on|off-flag|off-reach|off-ack-relax|
      off-no-simplify             (--vc-fold-top-eqs: whether the fold ran:
                                  on by default where it applies, also
                                  under --smt2 / --split-smt2 (the written
                                  query is equisatisfiable with the VC);
                                  off by =false, under --reach, under
                                  --ack-relax, without the simplifier)
  vc.fold-top-eqs: facts=<n> term=<n> split=<n> bool=<n> uses=<n>
      rounds=<n> concat-ite=<n> concat-ite-refused=<n> skipped-masked=<n>
      skipped-untyped=<n> skipped-base=<n> re-added=<n>
      re-added-const=<n>
                                  (fold on: keys substituted, by
                                  kind (T = c, concat parts, Boolean
                                  constants); operand uses replaced; rounds
                                  that changed the query; concats of ites
                                  on one condition made ites (distinct
                                  nodes), top concats the
                                  --vc-fold-concat-ite mode refused (both
                                  summed over the rounds: a concat refused
                                  in one round and still in the query is
                                  counted again); facts not
                                  used: bvand(x, m) = c, a concat part of
                                  unknown width, a term or concat part
                                  that mentions an object outside a memory
                                  read (the objects' addresses are stated
                                  at the boundary; step 2 eliminates them
                                  after it); facts re-added
                                  after the last round (a fact replaced in
                                  a round in which no conjunct stated it,
                                  and stated by none at the end: kept so
                                  the query stays equivalent; normally 0),
                                  of them over a constant (step 2 moves
                                  those to the model trail);
                                  warning
                                  vc.fold-top-eqs-rounds: the round bound
                                  stopped it)
  vc.model-trail: cells=<n> defs=<n> rounds=<n>  (fold on:
                                  constants eliminated after Ackermann into
                                  the model trail: Ackermann reads (cells)
                                  and other constants (defs))
  vc.defs: inline|nest|eq|hidden  (--vc-defs; not inline: vc.defs-sums /
                                  -index-sums / -names / -atoms / -rewritten:
                                  distinct sums of the query, those at an
                                  index, names made (nest: shared sums),
                                  definition atoms
                                  asserted, bvadd nodes replaced; with
                                  vc-time, stderr with --smt2)
  vc.solver-nary-sums: on         (--solver-nary-sums; with vc-time,
                                  stderr with --smt2)
  vc.canonical-sums: on neg=bvnot|sub neg-choice=flag|auto
                     eq=balance|unshared|keep inner=flatten|shared-leaf
                                  (--vc-canonical-sums; then
                                  vc.canonical-sums-sums / -changed /
                                  -leaves / -eqs-balanced / -eqs-changed /
                                  -eqs-kept-shared / -eqs-kept /
                                  -inner-shared: maximal
                                  sums emitted, of them changed, their
                                  leaves, balanced equalities, of them
                                  changed, equalities with a sum side not
                                  balanced (unshared: both sides shared;
                                  keep), shared inner sums kept as leaves;
                                  with vc-time, stderr with --smt2)
```

## Options

The full descriptions; `sea-vc --help` shows one line each.

- `--vc-join=<value>`: How joins define block arguments
    - `=ite`: ite over the incoming edges (default)
    - `=eq`: fresh constant, guarded equality per edge
- `--vc-join-cases`: Experimental, default off: build each ite join (block arguments, pointer companions) as a cases term, expanded at once to the same ite chain (the query does not change), and print its `cases.<name>: <n>` counters

    Details: experimental prototype, off by default: build each ite join (block arguments, values and memories, and the pointer companions of `--ptr-companion`) as a `cases` term, expanded at once to the same ite chain: the query does not change. Prints `cases.<counter>: <total> scalar=<n> memory=<n> companion=<n>` lines (stderr with `--smt2`): the joins, their arity, the repeated values among the joined values, the ones adjacent (a sequential merge folds them; `ite-folded-pairs` are those the ite chain already folds) and the ones only a reordering could fold (`nonadjacent-redundant`). Needs `--vc-join=ite`. The join order is the predecessor use-list order, so the default (last) value is the edge from the branch created first

- `--vc-cases-reorder`: Experimental, default off, needs --vc-join-cases: merge a pair of a cases join whose value is an earlier pair's value into that pair, conjoining the negations of the conditions it skips (first-match semantics; changes the query)

    Details: experimental, off by default, needs `--vc-join-cases`; changes the query: a pair of a join whose value is an earlier pair's value merges into that pair, with the condition `c_i | (c_j & !c_(i+1) & ... & !c_(j-1))` (moving a pair ahead conjoins the negations of the conditions it skips; first-match semantics, no exclusivity of the edges used). Adds the `cases.reorder-*` counters: `reorder-joins` (joins changed), `reorder-merged-pairs` (of which `reorder-merged-adjacent` skip no pair), `reorder-merge-negations`, `reorder-pairs` (pairs left)

- `--vc-cases-drop-default`: Experimental, default off, needs --vc-join-cases: drop a pair of a cases join whose value is the default, conjoining the negation of its condition into the later pairs (changes the query)

    Details: experimental, off by default, needs `--vc-join-cases`; changes the query: a pair of a join whose value is the default is dropped, and the negation of its condition is conjoined into the later pairs (`cases.reorder-dropped-default`, `cases.reorder-drop-negations`). Combines with `--vc-cases-reorder`

- `--vc-typecheck`: Type-check the whole query before the solver (Expr's TypeChecker): an ill-typed term is the error vc.ill-typed, a bug in the VC (PtrSort rev 5, S0: the check the pointer sort relies on). Default on: 2.3 s over vcc-pi2's 228 queries, against ~19 s of VC time; --vc-typecheck=false off
- `--vc-typecheck-plant`: Test hook: conjoin an ill-typed term to the query (an 8-bit and a 16-bit numeral compared), so a test shows --vc-typecheck catches it
- `--simplify`: Normalize every term of the VC (side conditions and query) with the bit-vector and Boolean rules of include/sea/Expr/BvRules.hh (extract / concat, linear equalities, argument order of bvadd / bvmul / bvand / bvor / bvxor / and / or, Boolean ite), each valid over plain bit-vectors. Not with --seam (it has this on by default; --seam-simplify=0 turns it off)
- `--vc-fold-top-eqs`: Substitute the top-level facts of the query after the rewriting (T = c, the parts of concat(a, b) = c, Boolean constants; the defining conjunct stays), then simplify again, to a fixpoint, before the solver boundary and the Ackermann lowering; after the lowering, eliminate the top-level definitions x = c of constants (the Ackermann reads among them) into a model trail that extends the solver's model. Exact; needs --simplify (on under --seam); not with --reach or --ack-relax; counted vc.fold-top-eqs, vc.model-trail. Default: on where it applies (simplify on, no --reach, no --ack-relax; also under --smt2 / --split-smt2: the written query is equisatisfiable with the VC, not equivalent), else off, the reason in vc.fold-top-eqs-status; =true where it does not apply is an error, =false turns it off (docs/design/FoldTopEqs.md)
- `--vc-fold-concat-ite=<value>`: With the fold of --vc-fold-top-eqs on: the concat-ite hoist of each round, concat of numerals and ites on one condition -\> ite of concats (counted vc.fold-top-eqs concat-ite=, refused concat-ite-refused=; docs/design/FoldTopEqs.md, "The concat-ite hoist")
    - `=off`: no hoist
    - `=numeral`: only when every leaf is a concat of numerals and it makes no more ites than the parts have (default)
    - `=all`: wherever it applies (leaves of any kind)
- `--x-fold-top-eqs-no-base-skip`: Test only: the fold of --vc-fold-top-eqs also substitutes a fact whose term mentions an object (skipped-base= counts 0; docs/design/PtrSegment.md, "What F2 does then")
- `--x-model-trail-plant-skip`: Test only: with --vc-fold-top-eqs, the model is not extended by the trail (a replay that needs it diverges)
- `--model-trail-out=<file>`: With the fold of --vc-fold-top-eqs on: write the model trail to this file (not stdout; with --split, \<file\>.part\<N\> per part), JSON lines, one elimination per line in order, terms in SMT-LIB over the symbols of the query (--smt2) (docs/design/FoldTopEqs.md, "Model trail")
- `--vc-defs=<value>`: Named address sums, after the Ackermann lowering (docs/design/SumNames.md): the index sums of the query that share a prefix get fresh constants def.\<k\>, each address is def.\<k\> + c or a parent's name plus the rest
    - `=inline`: no names: the flat sums (default; not tuned)
    - `=nest`: no names: each shared sum is one node, its parent's sum plus the rest (z3's simplifier flattens it again)
    - `=eq`: names defined by top-level equations (a solver's variable elimination may substitute them back)
    - `=hidden`: names defined by two bvule atoms each, no top-level equation

    Details: name or share the address sums of the query (default `inline`, not tuned; [SumNames](../../design/SumNames.md))

- `--vc-canonical-sums`: Canonical linear forms of the query, the last encoding step before the solver (docs/design/CanonicalSums.md): every maximal bit-vector sum as P + ~N + c over one leaf order, equalities with a sum side balanced; exact, no assumption. Off by default (not tuned); not with --vc-defs

    Details: the last encoding step of the query: every maximal bit-vector sum in one canonical linear form, equalities with a sum side balanced; exact; off by default (not tuned); not with `--vc-defs` ([CanonicalSums](../../design/CanonicalSums.md))

- `--solver-nary-sums`: Give the solvers an n-ary bit-vector add, mul, and, or and xor of the query as one n-ary term (z3: one app, what z3's SMT-LIB parser builds from --smt2; Yices: one yices\_bvsum, the same term) instead of a right-nested chain of binary ones; Bitwuzla always gets the left-associated chain. Every solver of the run's configuration (verdict, --smt2, --split-smt2, --seam-check, --narrow-check, --reach; not the words, split or eq-audit checks). Off by default (not tuned)
- `--vc-canonical-sums-neg=<value>`: With --vc-canonical-sums: how a sum's negative leaves N are written (docs/design/CanonicalSums.md, "The negation")
    - `=bvnot`: (P + ~N) + (c+1): one adder chain (default; not tuned)
    - `=sub`: (P + c) - N: the subtraction kept, for a solver's polynomial view of sums
    - `=auto`: by the solver the query goes to (--solver; also for --smt2): sub for Yices, bvnot for z3 and Bitwuzla

    Details: with `--vc-canonical-sums`: the negative leaves of a sum as `(P + ~N) + c+1` (`bvnot`, default, not tuned), `(P + c) - N` (`sub`), or by the solver (`auto`: `sub` for Yices, `bvnot` for z3 and Bitwuzla) ([CanonicalSums](../../design/CanonicalSums.md#the-negation---vc-canonical-sums-neg))

- `--vc-canonical-sums-eq=<value>`: With --vc-canonical-sums: which equalities with a sum side are balanced (docs/design/CanonicalSums.md, "Balancing equalities")
    - `=balance`: every one (default; not tuned)
    - `=unshared`: only one with a side that is a sum used once in the query (no other use): an equality of shared sums keeps its canonical sides
    - `=keep`: none: each side's sum canonical on its own

    Details: with `--vc-canonical-sums`: which equalities with a sum side are balanced: all (`balance`, default, not tuned), only those with a side that is a sum used once (`unshared`), or none (`keep`) ([CanonicalSums](../../design/CanonicalSums.md#balancing-equalities---vc-canonical-sums-eq))

- `--vc-canonical-sums-inner=<value>`: With --vc-canonical-sums: what a sum inside a sum is (docs/design/CanonicalSums.md, "Shared inner sums")
    - `=flatten`: merged into its parent's form: one flat form per maximal sum (default; not tuned)
    - `=shared-leaf`: a sum used more than once in the query is canonical on its own, one node, and a leaf of its parents

    Details: with `--vc-canonical-sums`: a sum inside a sum is merged into it (`flatten`, default, not tuned), or, when used more than once, kept as one canonical node, a leaf of its parents (`shared-leaf`) ([CanonicalSums](../../design/CanonicalSums.md#shared-inner-sums---vc-canonical-sums-inner))
