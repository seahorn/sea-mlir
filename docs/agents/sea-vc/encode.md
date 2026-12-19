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

User-declared uninterpreted functions (no option; [UninterpretedFunctions](../../design/UninterpretedFunctions.md), section 7): a body-less private `sea.func` with the unit attribute `sea.uf` (`sea.func private @f(i32, f32) -> i8 attributes {sea.uf}`: integer or float arguments, at least one, one result; symbol of letters, digits, `_ . $ -`, not starting with `sea.`) is a function the module does not define (an external operator, a function the client supplies). Each `sea.call` of it stays a call (sea-inline-calls keeps it) and is the application `fn.<symbol>(args)`, lowered as the math ops' under `--fp-math=uf`: one constant `ack.fn.<f>.<k>` per distinct argument tuple, `ack.fn.<f>.<k>.arg` (1-ary) or `.arg.<i>` (n-ary) per argument, a pair dropped when one component is decided apart (`vc.ackermann-uf:` per function). The answer rests on `assume.uf-function: funcs= calls= names=` (each declaration trusted to be a deterministic, total function of its argument bits). A `sat` is a counterexample for the model's function, marked UF-dependent (the tools take no side on which function is meant): replayed with the model's table (validated; status 2 keeps its meaning), `fnval: fn=<f> arg=<a>[,<b>...] value=<v> origin=model` per value used (sea-run `--input-file` replays from these lines), `uf-cex: model model-only=<f,...>`, `result: sat`, status 0 (no second run; with math ops under `--fp-math=uf` run B takes their declared values and the sea.uf values from the table, its `uf-cex:` line ending with `model-only=`). `--reach`: a target reached after a sea.uf value is `uf=model` (UF-dependent). sea-run runs a call with input rows `fn.<f>@<args>=<v>`, `--missing` or the fuzzer's values ([sea-run inputs](../sea-run/run.md)); `--link` refuses a definition of it (`link.uf-defined`) unless `--link-override-uf` (the body replaces the declaration, warning `link.uf-overridden`; an axiom over it is then refused, `link.uf-axiom-overridden`, sea-run checks it on the body). Axioms over a sea.uf (`sea.lemma ... axiom`, manual applies and `trigger`) work as for exp, with no run B: the module has no implementation. Refused as for exp: `lemma.uf`, `vc.uf-arena`, `vc.uf-binder`; two functions whose fresh constants share a name: `vc.uf-name-clash`.

## Output lines

The lines of this area; what each means is in [Output formats and exit codes](../../reference/output-formats.md):

- [`cases.<counter>`](../../reference/output-formats.md#lines-of-encode)
- [`vc.fold-top-eqs-status`](../../reference/output-formats.md#lines-of-encode)
- [`vc.fold-top-eqs`](../../reference/output-formats.md#lines-of-encode)
- [`vc.model-trail`](../../reference/output-formats.md#lines-of-encode)
- [`vc.defs`](../../reference/output-formats.md#lines-of-encode)
- [`vc.solver-nary-sums`](../../reference/output-formats.md#lines-of-encode)
- [`vc.canonical-sums`](../../reference/output-formats.md#lines-of-encode)
- [`vc.ackermann-uf`](../../reference/output-formats.md#lines-of-ackermann)
- [`vc.uf-model`, `uf-cex`, `uf.value`](../../reference/output-formats.md#text) (records `uf-cex`, `uf-cex-at`, `uf-value`)

## Options

The full descriptions; `sea-vc --help` shows one line each.

- `--vc-join=<value>`: How joins define block arguments
    - `=ite`: ite over the incoming edges (default)
    - `=eq`: fresh constant, guarded equality per edge
- `--vc-join-cases`: Experimental prototype, default off: build each ite join (block arguments, values and memories, and the pointer companions of `--ptr-companion`) as a `cases` term, expanded at once to the same ite chain: the query does not change. Prints `cases.<counter>: <total> scalar=<n> memory=<n> companion=<n>` lines (stderr with `--smt2`): the joins, their arity, the repeated values among the joined values, the ones adjacent (a sequential merge folds them; `ite-folded-pairs` are those the ite chain already folds) and the ones only a reordering could fold (`nonadjacent-redundant`). Needs `--vc-join=ite`. The join order is the predecessor use-list order, so the default (last) value is the edge from the branch created first
- `--vc-cases-reorder`: Experimental, default off, needs `--vc-join-cases`; changes the query: a pair of a join whose value is an earlier pair's value merges into that pair, with the condition `c_i | (c_j & !c_(i+1) & ... & !c_(j-1))` (moving a pair ahead conjoins the negations of the conditions it skips; first-match semantics, no exclusivity of the edges used). Adds the `cases.reorder-*` counters: `reorder-joins` (joins changed), `reorder-merged-pairs` (of which `reorder-merged-adjacent` skip no pair), `reorder-merge-negations`, `reorder-pairs` (pairs left)
- `--vc-cases-drop-default`: Experimental, default off, needs `--vc-join-cases`; changes the query: a pair of a join whose value is the default is dropped, and the negation of its condition is conjoined into the later pairs (`cases.reorder-dropped-default`, `cases.reorder-drop-negations`). Combines with `--vc-cases-reorder`
- `--vc-typecheck`: Type-check the whole query before the solver (Expr's TypeChecker): an ill-typed term is the error vc.ill-typed, a bug in the VC (PtrSort rev 5, S0: the check the pointer sort relies on). Default on: 2.3 s over vcc-pi2's 228 queries, against ~19 s of VC time; --vc-typecheck=false off
- `--vc-typecheck-plant`: Test hook: conjoin an ill-typed term to the query (an 8-bit and a 16-bit numeral compared), so a test shows --vc-typecheck catches it
- `--simplify`: Normalize every term of the VC (side conditions and query) with the bit-vector and Boolean rules of include/sea/Expr/BvRules.hh (extract / concat, linear equalities, argument order of bvadd / bvmul / bvand / bvor / bvxor / and / or, Boolean ite), each valid over plain bit-vectors. Not with --seam (it has this on by default; --seam-simplify=0 turns it off)
- `--simplify-arrays`: With --simplify, without --seam: the flat array rules (include/sea/Expr/FlatArrayRules.hh), select / store / const-array as the SMT-LIB array theory, premise-free, no object reasoning: every read walked down to a read of a base array (hit and skip by an index fact, the linear difference of the erased indices; an undecided write expanded to ite(i = j, v, select(a, j)), no size guard; a read of an ite of arrays split), overwrite and squash, store over a const-array of its value, store of the own read, const-array = const-array. Labels row.store-hit, row.store-skip, row.store, row.ite, wow.collapse, wow.squash, wow.const-same, wow.self, arr.const-eq: each a step of the class array under --rewrite-log-arrays (docs/design/RewriteLog.md, "Arrays"). Default off
- `--simplify-ackermann`: With --simplify-arrays: after the pass, every base array that occurs only as the array of reads is replaced by its reads: one fresh constant `ack.<array>.<k>` of the cell sort per cell (reads whose indices the index decision of --simplify-arrays finds equal share one), and `not(J_c = J_d) or V_c = V_d` for each pair of cells of one array it does not find distinct (J the index with the reads below it replaced). Equisatisfiable; the query is then free of the arrays it reduced (others kept: warning `vc.ack-reduction-kept`). A sat model rebuilds the arrays from the cells (`ackred.model: inconsistent=<n>`, error `vc.ack-reduction-inconsistent`, status 2, if not a function). A fresh name already taken by a constant of the query is error `vc.ack-reduction-name-clash`, status 1. Counters `ackred.*` (arrays, reduced, kept, selects, cells, shared, nested, pairs, distinct, lemmas, max-cells, max-lemmas). With --rewrite-log it is the log's last step, `ack` (needs --rewrite-log-arrays; docs/design/ArrayAckermann.md). Default off
- `--simplify-fixpoint-check`: With --simplify: rewrite the simplified query again with a fresh rewriter; `simplify.fixpoint: yes|no`, `simplify.fixpoint-firings: <n>` (the rule calls that changed a term), `simplify.fixpoint-counters: <name>=<k>...` (the second pass's nonzero counters; a counter can count a test that changed nothing). Needs --simplify (an error otherwise). Default off
- `--vc-fold-top-eqs`: Substitute the top-level facts of the query after the rewriting (T = c, the parts of concat(a, b) = c, Boolean constants; the defining conjunct stays), then simplify again, to a fixpoint, before the solver boundary and the Ackermann lowering; after the lowering, eliminate the top-level definitions x = c of constants (the Ackermann reads among them) into a model trail that extends the solver's model. Exact; needs --simplify (on under --seam); not with --reach or --ack-relax; counted vc.fold-top-eqs, vc.model-trail. Default: on where it applies (simplify on, no --reach, no --ack-relax; also under --smt2 / --split-smt2: the written query is equisatisfiable with the VC, not equivalent), else off, the reason in vc.fold-top-eqs-status; =true where it does not apply is an error, =false turns it off (docs/design/FoldTopEqs.md)
- `--vc-fold-concat-ite=<value>`: With the fold of --vc-fold-top-eqs on: the concat-ite hoist of each round, concat of numerals and ites on one condition -\> ite of concats (counted vc.fold-top-eqs concat-ite=, refused concat-ite-refused=; docs/design/FoldTopEqs.md, "The concat-ite hoist")
    - `=off`: no hoist
    - `=numeral`: only when every leaf is a concat of numerals and it makes no more ites than the parts have (default)
    - `=all`: wherever it applies (leaves of any kind)
- `--x-fold-top-eqs-no-base-skip`: Test only: the fold of --vc-fold-top-eqs also substitutes a fact whose term mentions an object (skipped-base= counts 0; docs/design/PtrSegment.md, "What F2 does then")
- `--x-model-trail-plant-skip`: Test only: with --vc-fold-top-eqs, the model is not extended by the trail (a replay that needs it diverges)
- `--model-trail-out=<file>`: With the fold of --vc-fold-top-eqs on: write the model trail to this file (not stdout; with --split, \<file\>.part\<N\> per part), JSON lines, one elimination per line in order, terms in SMT-LIB over the symbols of the query (--smt2) (docs/design/FoldTopEqs.md, "Model trail")
- `--vc-defs=<value>`: Name or share the address sums of the query, after the Ackermann lowering ([SumNames](../../design/SumNames.md)): the index sums that share a prefix get fresh constants `def.<k>`, each address is `def.<k>` + c or a parent's name plus the rest
    - `=inline`: no names: the flat sums (default; not tuned)
    - `=nest`: no names: each shared sum is one node, its parent's sum plus the rest (z3's simplifier flattens it again)
    - `=eq`: names defined by top-level equations (a solver's variable elimination may substitute them back)
    - `=hidden`: names defined by two bvule atoms each, no top-level equation
- `--vc-canonical-sums`: Canonical linear forms of the query, the last encoding step before the solver ([CanonicalSums](../../design/CanonicalSums.md)): every maximal bit-vector sum as P + ~N + c over one leaf order, equalities with a sum side balanced; exact, no assumption. Off by default (not tuned); not with `--vc-defs`
- `--solver-nary-sums`: Give the solvers an n-ary bit-vector add, mul, and, or and xor of the query as one n-ary term (z3: one app, what z3's SMT-LIB parser builds from --smt2; Yices: one yices\_bvsum, the same term) instead of a right-nested chain of binary ones; Bitwuzla always gets the left-associated chain. Every solver of the run's configuration (verdict, --smt2, --split-smt2, --seam-check, --narrow-check, --reach; not the words, split or eq-audit checks). Off by default (not tuned)
- `--vc-canonical-sums-neg=<value>`: With `--vc-canonical-sums`: how a sum's negative leaves N are written ([CanonicalSums](../../design/CanonicalSums.md#the-negation---vc-canonical-sums-neg))
    - `=bvnot`: (P + ~N) + (c+1): one adder chain (default; not tuned)
    - `=sub`: (P + c) - N: the subtraction kept, for a solver's polynomial view of sums
    - `=auto`: by the solver the query goes to (--solver; also for --smt2): sub for Yices, bvnot for z3 and Bitwuzla
- `--vc-canonical-sums-eq=<value>`: With `--vc-canonical-sums`: which equalities with a sum side are balanced ([CanonicalSums](../../design/CanonicalSums.md#balancing-equalities---vc-canonical-sums-eq))
    - `=balance`: every one (default; not tuned)
    - `=unshared`: only one with a side that is a sum used once in the query (no other use): an equality of shared sums keeps its canonical sides
    - `=keep`: none: each side's sum canonical on its own
- `--vc-canonical-sums-inner=<value>`: With `--vc-canonical-sums`: what a sum inside a sum is ([CanonicalSums](../../design/CanonicalSums.md#shared-inner-sums---vc-canonical-sums-inner))
    - `=flatten`: merged into its parent's form: one flat form per maximal sum (default; not tuned)
    - `=shared-leaf`: a sum used more than once in the query is canonical on its own, one node, and a leaf of its parents
- `--fp-math=<value>`: the sea.fp math ops without an exact encoding in the VC: `sea.fp.exp`, `log`, `rsqrt`, and `sqrt` / `reciprocal` with a declared bound `ulp n` (without one they are exact, `fp.sqrt` / `fp.div`, no switch) ([FpMath](../../design/FpMath.md), [UninterpretedFunctions](../../design/UninterpretedFunctions.md))
    - `=refuse`: error `vc.fp-op-unsupported` (default)
    - `=uf`: an uninterpreted function of its argument's bits per (op, type, mode, n), bit-vector to bit-vector: `fn.sea.fp.<op>.<type>` without `ulp` (`fn.sea.fp.exp.f32`), `fn.sea.fp.<op>.<type>.<mode>.ulp<n>` with one (`fn.sea.fp.sqrt.f16.rtp.ulp1`; mode rne, rtn, rtp, rtz, rna). The Ackermann step lowers its applications eagerly whatever `--ackermannize` says and for every solver: one fresh constant `ack.<fn>.<k>` per distinct argument (equal linear forms share one) and one `ack.<fn>.<k>.arg` naming the argument, and `not(a_k = a_l) or u_k = u_l` for each pair the premise-free rules do not separate (numerals, offsets, residues, ites leaf by leaf, `--ack-decider`; no layout value, stride, ownership or ARM premise): no function reaches the solver's query (`vc.ackermann-uf:` per function; the validation queries of `--seam-check`, `--words-check` and `--narrow-check` go to z3 with native `fn.` applications, which is sound for them; warning `vc.uf-pairs-large` above `--uf-pairs-warn`). The rewriting (`--simplify`, `--seam`) takes an application for an atom. A `sat` is replayed twice: run A with the model's tables, validated as any replay (status 2 keeps its meaning); run B with the same inputs, not validated, each op taking the model's value where its declaration allows it (within its bound; without `ulp`, the reference) and the reference elsewhere: an execution of the declared semantics. Run B fails its assert: `uf-cex: confirmed path=same|diverged`, `result: sat`, status 0, the line ending ` table=<f,...>` when run B took values of bounded ops other than the reference (within their bounds): those values print before it as `fnval:` lines (`origin=model`), which sea-run `--input-file` replays, and the answer is marked as depending on those tables, no side taken (the cut check and the `--split-asserts` / `--check-inb` parts mark it `uf=model`, as `--reach` a target run B reaches after such a value); else `uf.value:` lines (the values the declaration does not allow, with `ulp=` / `steps=` for a bounded op) and `uf-cex: unconfirmed`, `result: unknown`, status 10. A premise assert is judged on run B (status 4). Under `--reach` an unreachable answer holds for every function that agrees with the reference at the constant arguments the lowering folds (ops without `ulp`; bounded ops never fold) (vacuity checks stand); a reachable one carries `uf=real` (run B reaches it too) or `uf=model` (only for the model's tables). The cut check of `--unroll-check-cuts` (without `--reach`) is a safety job: a cut reached only under the model's tables is its status 10. Refused: an application under a binder (`vc.uf-binder`), `--terms` / `--rewrite-log` / `--solver=arena` (`vc.uf-arena`), a lemma over an abstracted op (`lemma.uf`). Axioms (`sea.lemma @A axiom`, no body; [Lemmas](../../design/Lemmas.md#axioms)): an application asserts its requires R(t) (the call site's obligation) and is the instance `R(t) & G(t) -> E(t)`, G its guard `when` (true when absent), a local assume at the application, guarded by its block as any assume (program axioms are never global VC facts); the answer rests on them (`assume.uf-axiom: lemmas= instances=`, `uf.axiom: <A> instances= check=none`); run B finding an instance false is error `uf.axiom-violated`, status 4. `--split-asserts` and `--check-inb` pass it to their parts
- `--uf-axioms-consistency`: With `--fp-math=uf` or `sea.uf` calls, after an unsat whose query has axiom instances: the query's facts without the negated property, on the program's own branch (the lemma obligation branches, which have no instance, left out), solved once more (and, if unsat, once more without the instances): `uf.axioms-consistency: consistent|vacuous-with-axioms|vacuous|unknown|skipped`; `vacuous-with-axioms` (unsat with the instances, sat without: every execution falsifies an instance on its path, the axioms contradict each other or the program's facts) is warning `uf.axioms-vacuous`; the unsat stands, as a vacuity finding (it holds for every function satisfying the axioms and says nothing of the property). Default on; `=false` skips it ([UninterpretedFunctions](../../design/UninterpretedFunctions.md#as-implemented-axioms)) (hidden)
- `--uf-instantiate=unary|none`: The instances of the axioms marked `trigger` (`sea.lemma @A axiom trigger`; its requires / when / ensures apply one uninterpreted function to the axiom's arguments in order, the trigger; its requires must be constant true, else error `lemma.trigger-requires`: a triggered instance asserts nothing, so a precondition goes in `when`). `unary` (default): before the lowering of lemmas, after the inlining of macros, a `sea.apply @A(args)` right after each application of the trigger function in a program (`sea-instantiate-axioms`), one round (the instances' own applications get none); `uf.instances: lemma=<A> n=<n>` per trigger axiom; the instances are then lowered, unrolled and replayed as manual ones. An application in a `sea.loop` body (`uf-instantiate.region`) is refused. `none`: manual instances only, warning `uf.trigger-unused`. Axioms without `trigger` are never instantiated by it ([UninterpretedFunctions](../../design/UninterpretedFunctions.md#as-implemented-triggers)) (hidden)
- `--uf-instances-warn=<n>`: Warn `uf.instances-large` when the triggered instances exceed `n` in all; 0 never; default 1000, an untuned tripwire (hidden)
- `--uf-instance-size-warn=<n>`: Warn `uf.instance-size-large` for a triggered axiom whose requires / when / ensures have more than `n` ops (each instance copies them); 0 never; default 64, an untuned tripwire (hidden)
- `--uf-pairs-warn=<n>`: With `--fp-math=uf` or `sea.uf` calls: warn `vc.uf-pairs-large` when the functional-consistency constraints of the uninterpreted functions exceed `n`; default 10000, an untuned tripwire (hidden)
