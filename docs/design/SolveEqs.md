# Solving equations: one engine for solve-eqs and QEL

Status: design, nothing implemented. Statements marked
[HYP] are hypotheses that the experiments under "Milestones" test.
Everything else describes code that exists (sea-mlir, z3 at the pin
`bbd46c9` of docs/Release.md; z3 line numbers refer to that commit).

Related: Arena.md, "Root elimination" (the pass this design generalizes),
"Linear sums" (the `lin` class and the `lin.sum` rule), "Per-rule costs"
and "Speculation"; ArenaFormat.md (the claim of a certificate).

## The problem

Two preprocessing steps eliminate symbols through equations:

- solve-eqs: a root conjunct `x = t` with x not in t lets every other
  occurrence of x become t. The result is equisatisfiable; a model of the
  result extends to a model of the input by evaluating t. Elimination is
  optional: a symbol may stay when keeping it is cheaper.
- QEL (quantifier elimination "lite", the equality part of model-based
  projection): given a conjunction and a set V of symbols to project, find
  for each v in V a term without V that v equals, substitute and drop.
  Elimination of each v in V is required; the rest of the formula is kept.

Both are the same problem. The root equalities of a formula induce
equivalence classes of terms (a congruence closure over the root
conjuncts). Each class with more than one member offers several ways to
express its members by each other; choosing, for every class, which
member stays and which members are replaced is the extraction problem of
an e-graph. The constraints are acyclicity (no symbol defined through
itself) and the tags of the client (which symbols must, may or must not
go). The objective is the cost of the whole formula after substitution,
with sharing. The two steps differ only in their tags and their cost.

What sea-mlir has today is the root-elimination pass of the arena
(Arena.md, "Root elimination"): one candidate per root conjunct,
orientation by fixed rules (constant side is the value, atom side is the
symbol, two atoms by uses), one checked `subst` step per definition, the
definition kept so that the output is equivalent to the input. On the
corpus of 311 pure bit-vector queries, the root equations after the size
rules are `x = c`, `x = y` and `T = c` only, and no `x = t` with t not a
constant fires (Arena.md, "Results: the trial estimate and T = t";
"Linear sums", "With the trial estimate"). The non-trivial part of this
design therefore needs workloads of its own ("Workloads").

## Two greedy instances in z3

z3 has both steps, each with a fixed choice rule and no cost.

### solve_eqs

`src/ast/simplifiers/solve_eqs.cpp`, `extract_eqs.cpp`, `extract_eqs.h`:

- Candidates come from extraction plugins (`extract_eq`,
  `extract_eqs.h:42-50`), each producing `dependent_eq` records
  (`extract_eqs.h:30-38`: original formula, variable, term, dependency,
  proof). The plugins are registered in the order arith, basic, bv,
  array, ff (`extract_eqs.cpp:642-648`).
- The basic plugin offers x := t for each side of `x = t` that is an
  uninterpreted constant (`extract_eqs.cpp:89-92`). The bv plugin offers,
  for `s1 + ... + sn = y`, every summand that is a constant or an odd
  multiple of one, with the term `y - s1 - ... - sn` (without s_i) built
  as a chain of subtractions per summand, multiplied by the inverse of an
  odd coefficient (`extract_eqs.cpp:156-187`). n summands build n chains
  of n - 1 nodes. The arith plugin does the same with Int coefficients
  +-1 only (`extract_eqs.cpp:277-341`), and eliminates `u mod r = y` by a
  fresh symbol (`extract_eqs.cpp:252`).
- Selection (`extract_subst`, `solve_eqs.cpp:93-181`): a depth-first walk
  over the variables in the order of their first candidate assigns levels;
  each variable takes the first of its candidates whose term mentions no
  variable of a lower level (`solve_eqs.cpp:123-177`). There is no cost,
  no use count and no comparison between candidates; which of x := a + b,
  a := x - b, b := x - a is taken for `x = a + b` depends on the plugin
  order and on the variable order. `solve_eqs.max_occs` bounds the
  occurrences of a variable (`solve_eqs.cpp:327-334`; the QF_BV preamble
  sets it, `qfbv_tactic.cpp:52`).
- Substitution (`apply_subst`, `solve_eqs.cpp:220-243`) runs the
  rewriter on every changed formula (`solve_eqs.cpp:235`), and the
  definition moves to the model converter (`solve_eqs.cpp:345-348`).
  Rounds repeat up to 20 times (`solve_eqs.cpp:260-274`).

### QEL

`src/qe/mbp/mbp_term_graph.cpp`, `mbp_solve_plugin.cpp`:

- The term graph is an e-graph of its own over the literals. `qel`
  (`mbp_term_graph.cpp:1627-1643`) picks representatives and writes the
  literals over them.
- `pick_repr` (`mbp_term_graph.cpp:901-926`) chooses, bottom-up, per
  class, the least member under `term_lt` (`mbp_term_graph.cpp:821-853`):
  leaves before applications, among leaves non-values before values,
  applications by their internalized size (the comment at 848 notes that
  this is not the size with the new representatives). The comment at 820
  says that the preference should be under the client's control.
- `refine_repr` (`mbp_term_graph.cpp:964-970`) replaces a representative
  that is a variable to project by the first member of its class that is
  not one and does not make a cycle (`makes_cycle`, 947-962).
- Solve plugins (`mbp_solve_plugin.h:29-43`) rewrite a literal into a
  solved form; the term graph registers basic and arith
  (`mbp_term_graph.cpp:442-443`). The arith plugin solves for a variable
  with coefficient +-1 over Int (`mbp_solve_plugin.cpp:114-126`), the
  first one it finds. A bv plugin (an extract of a variable,
  `mbp_solve_plugin.cpp:415-464`) is used by the qe-lite tactic, not by
  the term graph.

Both factor the theory at the same seam (a plugin proposes solved forms)
and neither has a cost or compares candidates. In the terms of this
design, solve_eqs is the greedy extraction "first safe orientation in
list order" and QEL is the greedy extraction "least under `term_lt`,
then the first acyclic non-variable".

## The model

### Classes

The engine builds, per phase, a congruence closure over the root
equalities: `x = t`, `t = x`, `T = t` and `iff` as unions of their two
sides, `l` and `not l` as unions with `true` and `false`. The closure
lives beside the arena in side arrays indexed by node id; it makes no
arena node and is discarded at the end of the phase. Its size is linear
in the nodes it touches; without saturation it adds no terms.

The classes are uncommitted: a class with several live members has not
chosen which member stays. Congruence also finds merges before anything
is built: with `x = y` in the root, `f(x)` and `f(y)` are in one class,
so the gain of x := y includes that merge.

The closure is built in batch at the start of a phase, not maintained
incrementally. Incremental maintenance would have to follow the arena's
speculations (rollback), kills and patches; a batch closure is never live
across any of them.

### Orientation nodes

An orientation of an equation is a solved form x = t: the equation, a
pivot (the occurrence of x it solves for), a unit u and the term t, with
u * (l - r) = x - t as linear forms. For an original `x = t` the
orientation is the equation itself (u = 1). For `a + x = b` with x the
pivot it is x = b - a (u = 1), for `a - x = b` it is x = a - b
(u = -1). For `3 * x + a = b` at width w it would be x = 3^-1 * (b - a)
(u = 3^-1 mod 2^w); the first BV version takes units +-1 only
("Decisions"), so odd units other than +-1 are reserved.

Orientation nodes are virtual. A candidate is a record (equation, pivot,
unit, tier, ...; "Interface"), costed by planning its term with
`Arena::lookupShared` (find without make), and its term is built only
when the candidate is selected. z3's bv plugin builds every summand's
chain eagerly, which is quadratic in the summands of one equation.

The set of candidates is bounded: one per (equation, pivot), pivots only
where the theory can solve, and the tiers above T1 enumerated lazily.

| tier | candidates |
|---|---|
| T0 | x = c, c = x, a Boolean literal, T = c (constants) |
| T1 | an original x = t or x = y, in its written orientation |
| T2 | T = t, neither side an atom or a constant (both orientations) |
| T3 | a solved form with a unit coefficient (BV v1 and Int: +-1; BV later: odd) |
| T4 | other coefficients (BV odd other than +-1 in v1, BV even, Int other): counted, not taken |

### Extraction

A plan is a set of selected orientations. It is admissible when

- each symbol has at most one selected orientation, and each equation is
  used for at most one;
- the graph "the term of x mentions y", over the selected orientations and
  read through the class representatives, is acyclic;
- every symbol tagged must-eliminate has an orientation, and no symbol
  tagged keep has one.

Its value is the cost of the whole formula after the substitution, with
sharing (a node that exists or is built twice counts once), as the
client's cost oracle computes it. Finding the plan of least cost is
DAG-cost extraction from an e-graph, which is NP-hard. The engine is
greedy, as both z3 instances are, but costed:

1. T0 orientations are always selected (constants propagate).
2. T1 orientations in their written orientation are selected unless the
   symbol is tagged keep.
3. Strongly connected components (Tarjan) of the mention graph: in each
   non-trivial one, orientations are removed until it is acyclic, the
   symbol with the fewest uses first; a removed equation stays a
   conjunct. Choosing the feedback set by the cost oracle is later work
   ("Decisions").
4. Improvement: for each T2 and T3 candidate and each alternative
   orientation of a selected one, the trial gain of the plan with the
   candidate (and without what it conflicts with) is computed; a move of
   positive gain is taken; repeat to a fixed point or a budget.
5. A must-eliminate symbol left without an orientation is reported
   (diagnostic); a fallback (model-based projection) is the QEL client's
   business, not the engine's.

Ties keep the written orientation of the input. z3's solve_eqs often
solves for a symbol inside t instead (the bv plugin offers every summand
of the sum side), which changes the formula without a measured reason.

When extraction is trivial: if every candidate is an original definition
(T0, T1), the cost is node-additive and no rewriting follows, a
substitution at the root makes at most one node per ancestor and the old
ancestors die. Then eliminating every acyclic original definition is
never worse under adderCost, and the plan needs no cost. This no longer
holds with solved forms (T3 changes the terms), with a theory-aware cost
under which keeping x is cheaper (the NIA example below), or with hard
constraints (QEL's variable-free representatives). The cost oracle is
for those cases.

### Commit

A selected plan is committed as certified arena steps (Arena.md,
"Primitives and their log steps"), in this order:

1. Orientation: for each selected T3 candidate, one `e` step of class
   `lin` replaces the conjunct `l = r` by `x = t`, with the unit as hint.
   The step's claim is u * (l - r) = x - t as linear forms. With units
   +-1 (BV v1) this is the `lin` class as it is (up to sign).
2. Substitution: one batch `subst` step rebuilds the root with every
   selected substitution at once, in the order of the mention graph (the
   term of x is rebuilt over the terms of the symbols it mentions), with
   `mkShared` (an existing node is reused). The defining conjuncts stay at
   their positions; the step's witness lists them (`adv [k1 ... km]`).
3. Drop: under the drop-def option ("Decisions"), for each eliminated
   symbol, a drop-def step removes its defining conjunct once the symbol
   occurs nowhere else.
4. `collect` of the old root.

The substitution is pure: no folding inside it. The size rules of the
next size phase fold what it exposes, as after root elimination today
(Arena.md, "Rounds and the other phases"). The arena has no
distribution rule, so a product over a substituted sum stays factored.

Each committed step eliminates at least one symbol, so the phases of a
run are bounded by the number of symbols.

## Interface

The interface has two axes: what a theory knows about solving, and what
a client wants. The engine between them knows neither.

### Theory

- `owns(sort)`: whether equations of this sort are its business.
- `solve(eq)`: the candidates of one equation, lazily (cheap tiers first).
  A candidate is the record

  | field | meaning |
  |---|---|
  | eq | the equation (node id of the conjunct) |
  | var | the symbol solved for |
  | pivot | the occurrence of var in eq |
  | unit | u with u * (l - r) = var - t (BV v1 and Int: +-1; BV later: odd) |
  | tier | T0 ... T4 |
  | exact | whether var = t is equivalent to eq without side conditions |
  | side conditions | reserved: conjuncts that must be added (BV even coefficients: low bits of t zero; Int: divisibility) |
  | fresh symbols | reserved: symbols the solved form introduces (Int mod, BV high bits of an even solve, array witnesses) |

  The term t is not part of the record; the theory plans it for the cost
  oracle and builds it when the candidate is selected.
- `certify(candidate)`: the checker class and hints of the orientation
  step (BV: class `lin`, hint u).

### Client

- Per-symbol tags: must-eliminate, may-eliminate, keep. For solve-eqs,
  every free symbol is may-eliminate (soft: elimination is a choice the
  cost makes) except those the client keeps (symbols a later step reads
  by name). For QEL, the projected symbols are must-eliminate (hard) and
  every other symbol is keep.
- The cost oracle `gain(plan)`: the gain of a plan, computed over the
  planned substitution. It is search side only and never in a
  certificate, as `RuleDef::cost` (Arena.md, "Per-rule costs"). In the
  arena the client is the root elimination's trial estimate (Arena.md,
  "The trial estimate") under adderCost. The oracle sees, besides the
  planned DAG, the occurrence positions of each symbol to eliminate: the
  operator and argument slot of every user (a linear sum, a nonlinear
  product, an uninterpreted function, a comparison, an array index), so
  a client can price an elimination by where the symbol occurs and not
  only by DAG size ("The NIA example").
- The tie-break: the written orientation first, then the term order.

The cost belongs to the client, not to the theory: one bit-vector query
may be solved by bit-blasting (adder cost), by int-blasting (where
products of sums cost more than products of symbols, as in NIA), or by
an SMT core with theory combination, where a symbol shared between
theories costs differently from a compound shared term ("The NIA
example").

### Engine

Theory-free: the congruence closure, the occurs check and SCC
acyclicity, selection, the sharing lookups (`lookupShared`), the batch
substitution and drop-def. The engine never reads a width or a
coefficient: units, pivots and side conditions come from the theory. It
reports occurrence positions (operator and slot, from the use lists) to
the cost oracle without interpreting them.

### Instances

| instance | where | units | status |
|---|---|---|---|
| Bool | sea-mlir | none (T0 literals, T = c) | with BV |
| BV | sea-mlir | +-1 | first instance |
| BV odd coefficients | sea-mlir | odd, inverse multiply | reserved |
| BV even coefficients | | 2^k * odd: low-bit slice, side condition, fresh high bits | reserved |
| Int | z3 port | +-1 | deferred |
| Int divisibility, mod | z3 port | side conditions, fresh symbols | deferred |
| arrays, datatypes | z3 port | fresh witnesses | deferred |

Deferred with the z3 port: the Int sort in the arena, its term format and
the Lean checker; model-based projection as QEL's completion when a
must-eliminate symbol has no orientation; a sharing-gated rewriter after
substitution (rewrite a shared node only when all its users are
rewritten, or when the gain with sharing is positive); an incremental
closure; a cost for nonlinear arithmetic.

## The NIA example

```
x = a - b  and  x * y ~ 0  and  f(x)        (Int, or BV under int-blasting)
```

Here `~` is any comparison and f an uninterpreted function (or any term
of another theory that takes x as an argument).

z3's basic plugin offers x := a - b; once z3's simplifier has written
a - b as a + -1 * b, the arith plugin also offers a := x + b and
b := a - x. The first safe one in variable order is taken. With x := a -
b the substitution gives `(a - b) * y ~ 0` and `f(a - b)`.

The product is still one node with a factored sum. Its expansion into
`a * y - b * y` comes from the rewriter that runs afterwards with `som`
(sum of monomials) set: in QF_NIA the simplify steps set it
(`qfnia_tactic.cpp:109`, `:120`), in QF_BV the second simplify of the
preamble (`qfbv_tactic.cpp:60`). solve_eqs itself runs the rewriter on
every changed formula (`solve_eqs.cpp:235`), with the parameters of its
tactic. So rewriting after the substitution, not the substitution, is
what expands the product, and this design substitutes without rewriting
(the arena has no distribution rule).

Keeping the product factored is not enough, because of `f(x)`. A solver
with theory combination (arithmetic and EUF over shared terms, as z3's
SMT core) abstracts terms: the arithmetic solver allocates a variable (a
slack) for the term a - b, and the same term now also sits under f, in
another theory. Before the substitution x was a variable shared between
the theories; after it, the interface term between the theories is the
compound a - b, and x no longer exists. For the solver's term
abstraction that is a different and harder problem, although the DAG
did not grow.

Consequences for the design:

1. The cost of eliminating x is not DAG size. It depends on the positions
   x occurs in: an argument of a nonlinear product, of an uninterpreted
   function, or of any term across a theory boundary. The client's cost
   oracle therefore sees occurrence positions ("Client"), and "keep x" is
   the plan to choose when x is shared between theories or occurs under a
   nonlinear operator. With x tagged may-eliminate, keeping x is a plan
   of the search; a QEL client that must eliminate x does not have it.
2. For the bit-blasting back end of our pipeline (G-CERT) the same
   substitution is a rename in the DAG: a - b stays one shared node, and
   its bits are its bits whoever uses them. The effect is specific to
   solvers with term abstraction (G-Z3: z3's SMT core with arithmetic,
   EUF and its nonlinear solver). One substitution has two costs on two
   back ends, which is why the cost belongs to the client and not to the
   theory.
3. The workloads include such occurrences: W3 and the Int selection gate
   have queries in which the solved variable also occurs under an
   uninterpreted function or a nonlinear product ("Workloads").

[HYP] On z3's SMT core, keeping x beats both the factored and the
expanded substitution when x also occurs under an uninterpreted function
or a nonlinear product; on our bit-blasting back end the three plans
differ only by the size rules' folds. The in-house proxy and the Int
selection gate test it.

## Certification

The arena's search is untrusted; a certificate is the arena log, checked
by the Python reference checker and by the Lean checker (Arena.md,
"Checkers"). The congruence closure of this design is search only: no
step needs the checker to close under the root equalities. A checker
that reads the arena log without congruence closure (each merge checked
locally on the current structure) is in progress; the steps below are
compatible with it, because each compares current structure, hypothesis
pairs and node identity.

What exists:

- `subst` with one hypothesis (Arena.md, "Rule classes": a = and(a_1 ..
  a_n), b = and(b_1 .. b_n), `adv [k]`, every other pair equal under the
  hypothesis by `eqh`).
- `lin` for equations: the linear forms of l - r on both sides agree up to
  sign (`utils/arena-check.py`, the `lin` class).

What is new:

- `lin` in unit form, reserved for odd units: b's l' - r' equals u * (l
  - r) as linear forms for a unit u given as hint (BV: odd u, checked
  odd; the inverse is not needed). Up to sign is the case u = -1, so the
  first BV version (units +-1) needs no change of the class.
- Batch `subst`: `adv [k1 ... km]`, hypotheses H = {(x_j, t_j)} read from
  the conjuncts at those positions. `eqh` gets a chain case: x_j is equal
  to q under H when t_j is (the substitution rebuilt x_j's term over the
  other substitutions). Acyclicity of H is checked: a pair met again while
  it is in progress is rejected. Soundness: if every hypothesis holds,
  congruence gives each pair; if one is false, a and b are both false
  (each a_kj and b_kj in one class). About 30 trusted Python lines, and in
  Lean the soundness of `subst` over a set of hypotheses. `eqh` stays
  memoized per node pair, so the chain case is linear in the pairs met.
- drop-def: remove the conjunct `x = t` (or `t = x`) when x is a symbol,
  x does not occur in t, and x occurs in no other conjunct of the current
  root (a syntactic occurrence check over the current structure). About 20
  trusted Python lines and one Lean lemma.
- A second kind of claim. The claim of a certificate today is
  equivalence under every interpretation (`Claim` in the sea-arena-lean
  repository, `ArenaReplay/Sem/Denote.lean`: for every I, the input holds
  under I iff the output does). After drop-def the files are equivalent
  only up to the dropped symbols X:

  - every interpretation that satisfies the input satisfies the output
    (dropping a conjunct weakens), and
  - every interpretation I that satisfies the output extends to one that
    satisfies the input and agrees with I outside X: assign the dropped
    definitions in the reverse order of their drops (each t is evaluated
    before its x is needed, since x is not in t and not in the output).

  The extension is the model converter: a sat answer on the output gives
  a model of the input by evaluating the dropped definitions. Fresh
  symbols (reserved) need the symmetric form, with symbols hidden on both
  sides.

The engine works without the new pieces: a batch can be committed as a
chain of single-hypothesis `subst` steps, and the definitions kept (the
claim stays equivalence). The batch class shortens the log; drop-def and
the second claim are what make the output smaller than the input.

## Workloads

The corpus exercises only T0 and T1 ("The problem"). The workloads are
built as a term-file transformer in `tools/sea-terms`, so that they apply
to every query of the corpus with the original query as ground truth:

- W1, full naming: every internal node v := op(args) becomes a symbol
  with a root conjunct `v = op(args')`. Acyclic, one orientation each, no
  choice. Measures throughput and recovery, and how robust a solver is to
  the named form.
- W2, `sea-vc --vc-defs=eq`: shared sums named by root equations, an
  existing sea-vc output; z3 is known to do worse on some of these than
  on the inline form.
- W3, adversarial: W1 with orientations reversed (`op(args') = v`), linear
  equations rearranged (`v + b = a` for `v = a - b`, odd multiples),
  cyclic pairs (two equations each defining one symbol through the
  other) and redundant equations, and queries in which a solved symbol
  also occurs under an uninterpreted function or a nonlinear product
  ("The NIA example"). The only workload that exercises T2, T3, the SCC
  step and the occurrence positions of the cost oracle.

Outside the term format:

- The Int selection gate: z3py over SMT-LIB QF_LIA and QF_NIA. Three
  selection policies (first safe as z3 does, written orientation first,
  costed by shared size) implemented in Python over z3's terms;
  substitution without rewriting; then z3 with its solve_eqs off. The
  set includes queries in which the solved variable also occurs under an
  uninterpreted function (QF_UFLIA, QF_UFNIA) or a nonlinear product, and
  the costed policy prices those positions ("keep x"). Decides whether
  costed selection matters on Int before any Int work in the arena.
- The in-house NIA proxy: W3-style BV queries `x = a - b`, `x * y = 0`
  (and more products of x) under z3's int-blasting, in three arms: keep
  x, substitute, substitute and expand.

## Measurement

Two goals, measured separately:

- G-CERT (our pipeline): the arena's output (DAG nodes, adderCost), the
  certified back end's CNF clauses and LRAT steps, time, log size; every
  log accepted by both checkers, with the Lean SAT-fallback count; no
  verdict change. On W1 and W3, the recovery ratio: output size over the
  size of the rewritten original query.
- G-Z3 (z3 with the pass in front against stock z3 on the same input):
  rlimit counts (deterministic), three seeds and the median, as z3's
  seed noise is large; CNF clauses after z3's bit-vector pipeline; the
  kinds of variables z3's solve_eqs eliminates on our output. Also z3 with
  its preamble solve_eqs off after the pass. Queries with variables
  shared between theories or under nonlinear products are reported
  apart: the effect of keeping x is expected there and on G-Z3 only
  ("The NIA example").

## Milestones

Estimates in working days.

1. Smallest falsifying experiment, about 2 days, no checker code: the
   W1 and W3 transformer in sea-terms; on the 311 queries the existing
   root elimination (`--rewrite-root-elim --root-elim-estimate=trial
   --rewrite-lin-sums`) and stock z3. Record recovery ratio, rounds, time,
   log size, z3's eliminated-variable kinds and CNF. Reading:
   - sequential root elimination recovers W1 at acceptable rounds, time
     and log size: the batch engine is not needed for W1;
   - z3 recovers W1 and W3 as well: no G-Z3 argument beyond W2;
   - W3 shows no effect of T3: build only "eliminate every original
     definition, in batch" (with drop-def) and stop there.
   Root elimination keeps definitions, so W1 recovery is read as the
   number of symbols left only in their definition.
2. Gate experiments, in parallel, 1-3 days each: a census on root
   elimination's outputs (classes with two or more live members; atoms
   with a constant or variable-free member not substituted); the Int
   selection gate; the NIA proxy.
3. BV engine, untrusted search only, about 3-4 days: the closure, T0 and
   T1 candidates, SCC, commit as chains of single `subst` steps.
   Gate: on the 311 queries the engine's output equals the sequential
   root elimination's output.
4. Batch `subst` in both checkers, about 2-3 days.
5. drop-def and the second claim (Python, Lean, and the model extension
   for sat answers), about 3-4 days.
6. T3 solved forms with units +-1 (no checker change), trial-gain
   selection, occurrence positions in the cost oracle, W3, about 3-4
   days. Odd units (`lin` in unit form in both checkers) later.
7. The z3 port (deferred items under "Instances"): not scheduled.

[HYP] Milestone 1 shows that W1 is recovered by today's pass and that
the open question is W3 and W2; steps 3 to 6 depend on its outcome.

## Decisions

- drop-def is an option. It is off when the rewritten term file is the
  output (the claim stays equivalence, as for root elimination today),
  and on when the output goes straight to our solver (the claim is the
  second kind, with the model extension for sat answers).
- BV units in the first version are +-1 only. Odd units need a
  multiplication by the inverse, which adderCost prices at w whatever the
  constant (Arena.md, "Linear sums", Open); they stay reserved.
- Cycles are broken by fewest uses first; a feedback set chosen by the
  cost oracle is later work.

## Hypotheses

- [HYP] Costed selection beats first safe on some Int and BV workloads
  (the Int gate, W3).
- [HYP] Solved forms (T3) matter on some workload; the corpus has none.
- [HYP] Word-level elimination with drop-def lowers the CNF of a
  bit-blaster, beyond what the SAT solver recovers by itself.
- [HYP] After root elimination the corpus has classes with two or more
  live members (the census).
- [HYP] For T0 and T1 the costed plan gains little over "eliminate
  every acyclic original definition".

## Open questions

- The format rule a checker without congruence closure needs (bottom-up
  merges, hash-consed import) and whether batch `subst` must state it.
- The form of a solved term: `P + c - N` as `lin.sum` emits it, or the
  theory's own.
- Bit-level blindness: a word-level gain can be a bit-level loss (the
  query whose CNF after z3's full pipeline grows 1.7x under root
  elimination, Arena.md, "Root elimination", Open).
- A root of 1e5 conjuncts: one batch step rebuilds it once, but its `d`
  step is that size.
- Root elimination's future: the engine's T0 and T1 slice is root
  elimination; it stays until the gate of milestone 3 holds.
- Contextual elimination under guards (or, =>, ite) is out of scope;
  on the corpus the definitions with arithmetic sides are all under
  guards.
- The form of the occurrence positions the oracle sees (operator and
  slot only, or a theory tag per user) and how the z3 client prices a
  symbol shared between theories.
- sea-mlir has no QEL client; the must-eliminate path is exercised only
  by tests until the z3 port.
