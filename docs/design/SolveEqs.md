# Solving equations: one engine for solve-eqs and QEL

Status: the engine is implemented as a library component
with the BV and Bool instances (units +-1), on by default in `sea-terms
--rewrite=dag`; it commits a phase as batch `subst` steps, and with
drop-def on (the solver path) ends with `w` steps. The W1 / W3 workload
generator exists (`sea-terms --workload`). The checker extensions (batch
`subst`, the positive drop-def) are implemented in the Python checker
and in the Lean checker (sea-arena-lean main: batch `subst` and
the `w` step, on the elaborated and the direct path).
"Implementation (v1)" says what the code does and which questions it
settled. Statements marked [HYP] are hypotheses that the experiments under
"Milestones" test. Everything else describes code that exists (sea-mlir,
z3 at the pin `bbd46c9` of docs/Release.md; z3 line numbers refer to that
commit).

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
constant fires, also under the trial estimate (Arena.md, "The trial
estimate"). The non-trivial part of this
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

With `--solve-eqs-census` (`Options::census`; off by default) the
engine builds, per phase, a congruence closure over the root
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

## Checker extensions: specification (approved)

Two extensions, specified for both checkers (approved for
implementation; the log syntax below is fixed). Fixtures:
`test/Expr/Inputs/arena-check-solveeqs.py` writes the accepted and
rejected example logs with their term files; the expected verdict of
each scenario is in its docstring.

### Batch subst

A step `e a b` of class `subst` with `adv [k_1 .. k_m]`, m >= 2 (m = 1
is today's class, unchanged).

Accept when all of:

1. a = and(a_1..a_n) and b = and(b_1..b_n) (current structure), one
   arity n.
2. The k_j are distinct, 0 <= k_j < n.
3. Each b_kj gives a hypothesis pair H_j as today's class reads a
   conjunct: (p, q) of `= p q` or `iff p q`, (l, false) of `not l`, else
   (b_kj, true). The pairs are read from b, not from a: b's definitions
   are already rewritten by the other substitutions (x_j = sigma(t_j)),
   so every occurrence of x_j in b's other conjuncts was replaced by
   exactly the other side of H_j, and eqh needs no chain case.
4. For each j: eqh(a_kj, b_kj) under {H_1 .. H_(j-1)} (the hypotheses
   before it in the witness order).
5. For each i not among the k_j: eqh(a_i, b_i) under {H_1 .. H_m}.

eqh(x, y) under a set H: one class or one class constant; or {key(x),
key(y)} equals some H_j (either order); or one head (operator,
parameters) and sort with pairwise eqh arguments of the current
structure. Keys as today (a class's constant, else its class). H is
indexed by key, so a lookup is constant time.

Memo discipline. eqh is memoized per node pair, so the check stays linear
in the pairs met, but the hypothesis set differs between the checks:
check 4 for j uses H_<j, check 5 uses all of H. A pair proved under a
larger set is not proved under a smaller one, so one memo shared without
care would be a false acceptance: a pair (u, v) proved in check 5 (or for
a later j) with the help of H_j, then found in the memo while checking
a_kj against b_kj under H_<j, would let the definition of x_j be compared
under its own hypothesis, which the least-false argument below does not
allow. The checker therefore runs check 4 in increasing j and then check
5, and memoizes successes only: the sets only grow along that order, so
a success remains a success under every later set. (Equivalently: key the
memo by (pair, prefix length).) Failures are not memoized, or only per
prefix length.

Reject otherwise: `e.subst` with the first failing conjunct, as today.

Log syntax. An ordinary `e` step of class `subst` whose `adv` has two or
more entries; the list order is the witness order (it is not sorted):

```
batch-subst := {"t":"e","id":F,"a":A,"b":B,"rule":R,"class":"subst",
                "adv":[k_1,k_2,...,k_m],"hints":[]}       m >= 2
```

`bind` may be present and empty; `hints` are earlier facts as for any
`e` step and are not read by the class. Example (x_1 := 5, then x_2 :=
x_1 + y; the definition of x_2 mentions x_1, so it comes second):

```
{"t":"d","id":0,"op":"atom","sort":"bv8","text":"x1","args":[]}
{"t":"d","id":1,"op":"atom","sort":"bv8","text":"x2","args":[]}
{"t":"d","id":2,"op":"atom","sort":"bv8","text":"y","args":[]}
{"t":"d","id":3,"op":"atom","sort":"bv8","text":"z","args":[]}
{"t":"d","id":4,"op":"num","sort":"bv8","val":"5","args":[]}
{"t":"d","id":5,"op":"=","sort":"bool","args":[0,4]}
{"t":"d","id":6,"op":"bvadd","sort":"bv8","args":[0,2]}
{"t":"d","id":7,"op":"=","sort":"bool","args":[1,6]}
{"t":"d","id":8,"op":"bvult","sort":"bool","args":[1,3]}
{"t":"d","id":9,"op":"bvult","sort":"bool","args":[0,2]}
{"t":"d","id":10,"op":"and","sort":"bool","args":[5,7,8,9]}
{"t":"d","id":11,"op":"bvadd","sort":"bv8","args":[4,2]}
{"t":"d","id":12,"op":"=","sort":"bool","args":[1,11]}
{"t":"d","id":13,"op":"bvult","sort":"bool","args":[11,3]}
{"t":"d","id":14,"op":"bvult","sort":"bool","args":[4,2]}
{"t":"d","id":15,"op":"and","sort":"bool","args":[5,12,13,14]}
{"t":"e","id":0,"a":10,"b":15,"rule":"solve-eqs.batch","class":"subst","adv":[0,1],"hints":[]}
{"t":"q","in":[10],"out":[15]}
```

H_1 = (x1, 5) from b_0 and H_2 = (x2, 5 + y) from b_1. Check 4: b_0 is
a_0; a_1 = (x2 = x1 + y) against b_1 = (x2 = 5 + y) under {H_1}. Check
5: (x2 <u z) against (5 + y <u z) by H_2, (x1 <u y) against (5 <u y) by
H_1. With `adv [1, 0]` check 4 fails at j = 1 (`e.subst`).

Soundness. If every H_j holds, eqh gives a_i = b_i for every i by
congruence (4 and 5), so a = b. Otherwise let j be the least index with
H_j false. Every hypothesis 4 used for j is true (it uses only H_<j), so
a_kj = b_kj; b_kj is false (its pair H_j is false), hence a_kj is false
and both a and b are false. So a = b under every interpretation; the
claim stays the plain equivalence. The witness order replaces an
acyclicity check: the engine lists the definitions with each after the
symbols its term mentions (its commit order), and 4 then holds by
construction. The doc's earlier "chain case" (hypotheses read from a,
eqh following x_j to t_j) is not needed with the pairs read from b and is
not proposed.

Cost: about 30 trusted Python lines (the witness loop, the prefix sets,
eqh over a set). Lean: `hypOf` per index, `eqh` over a list of pairs,
and `subst_sound` generalized: the all-true case as today, the
least-false case by induction over the witness order.

Effect on the log: one step and one root `d` for a batch instead of one
per definition; the `d` steps of the rebuilt nodes are the same. With
the v1 numbers (+1.6% steps over root elimination on the corpus) the
saving is the root `d` per elimination: on queries with large roots this
is the bulk of the log growth (the root `and` of n arguments per step).

### drop-def

A definition E = (x = t) whose atom x occurs nowhere else in the root
is replaced by `true`, at every occurrence of E, provided every path
from the root to E is positive (the positive drop; the root conjunct is
the special case). The result is equisatisfiable; the model extension is
x := t.

A new step kind (not an `e`: it states no equality, and has no fact
id). Log syntax:

```
drop-def := {"t":"w","a":A,"b":B,"e":E,"var":X}                    (one definition)
          | {"t":"w","a":A,"b":B,"defs":[[E_1,X_1],...,[E_m,X_m]]}   m >= 1
                                                   "rule": optional label
```

A is the root before, B the root after, E_j the definitions, X_j their
atoms; all node ids. Both forms are valid; a step has exactly one of
`e`/`var` and `defs`, and the first form is `defs` of one pair (kept so
that logs and checkers of the single form stay valid). Example, the definition x = y + 1 dropped from and(x = y +
1, y <u z) (a root conjunct):

```
{"t":"d","id":0,"op":"atom","sort":"bv8","text":"x","args":[]}
{"t":"d","id":1,"op":"atom","sort":"bv8","text":"y","args":[]}
{"t":"d","id":2,"op":"atom","sort":"bv8","text":"z","args":[]}
{"t":"d","id":3,"op":"num","sort":"bv8","val":"1","args":[]}
{"t":"d","id":4,"op":"bvadd","sort":"bv8","args":[1,3]}
{"t":"d","id":5,"op":"=","sort":"bool","args":[0,4]}
{"t":"d","id":6,"op":"bvult","sort":"bool","args":[1,2]}
{"t":"d","id":7,"op":"and","sort":"bool","args":[5,6]}
{"t":"d","id":8,"op":"true","sort":"bool","args":[]}
{"t":"d","id":9,"op":"and","sort":"bool","args":[8,6]}
{"t":"w","a":7,"b":9,"e":5,"var":0,"rule":"drop-def"}
{"t":"q","in":[7],"out":[9]}
```

The output file holds and(true, y <u z); the claim is `output <=>
exists x . input`. Nested (accepted): and(or(x = y + 1, p), q) ->
and(or(true, p), q).

Several definitions in one step, and(x = y + 1, u = z + 1, y <u z) ->
and(true, true, y <u z):

```
{"t":"d","id":0,"op":"atom","sort":"bv8","text":"x","args":[]}
{"t":"d","id":1,"op":"atom","sort":"bv8","text":"y","args":[]}
{"t":"d","id":2,"op":"atom","sort":"bv8","text":"z","args":[]}
{"t":"d","id":3,"op":"atom","sort":"bv8","text":"u","args":[]}
{"t":"d","id":4,"op":"num","sort":"bv8","val":"1","args":[]}
{"t":"d","id":5,"op":"bvadd","sort":"bv8","args":[1,4]}
{"t":"d","id":6,"op":"=","sort":"bool","args":[0,5]}
{"t":"d","id":7,"op":"bvadd","sort":"bv8","args":[2,4]}
{"t":"d","id":8,"op":"=","sort":"bool","args":[3,7]}
{"t":"d","id":9,"op":"bvult","sort":"bool","args":[1,2]}
{"t":"d","id":10,"op":"and","sort":"bool","args":[6,8,9]}
{"t":"d","id":11,"op":"true","sort":"bool","args":[]}
{"t":"d","id":12,"op":"and","sort":"bool","args":[11,11,9]}
{"t":"w","a":10,"b":12,"defs":[[6,0],[8,3]],"rule":"drop-def"}
{"t":"q","in":[10],"out":[12]}
```

Final phase only. After the first `w` step the log may hold only `d`,
`w` and `x` steps and then `q`; an `e` step after a `w` step is rejected
(`w.phase`). The union-find classes are therefore fixed from the first
`w` on.

Occurrence. "s occurs in n" means: some node of the cone of n (the
current structure, unless said otherwise) is an atom of the same symbol
as s: the same name and sort (the atom's signature in the congruence
closure). Two atom nodes of one symbol are one symbol; node identity is
not enough.

Polarity. Walk the current structure from a; each node is reached with
a polarity, + at a. The arguments of `and` and `or`, the consequent of
`=>` and the branches of `ite` keep it; the argument of `not` and the
antecedent of `=>` flip it (a negation); every other position (an `ite`
condition, an argument of `=`, `iff`, `xor`, `distinct` or of any other
operator) makes it mixed. E is positive when every path from a reaches
it with +: it is never reached with - or mixed.

Accept a `w` step with the definitions (E_1, X_1) .. (E_m, X_m) when
all of:

1. a and b are live; b is a with every occurrence of every E_j replaced
   by a `true` node: a parallel walk of the current structure, a pair
   (u, v) holds when u is some E_j and v is `true`, or u and v have one
   head (operator, parameters) and sort and their arguments hold
   pairwise (`w.shape`).
2. Each X_j is an atom; E_j is `= p q` or `iff p q` with p = X_j or q =
   X_j (node identity of the current structure); t_j is the other side
   (`w.def`). The E_j are distinct nodes and the X_j distinct symbols
   (`w.def`).
3. No X symbol (of any X_j) occurs in any t_j (`w.occurs`). This also
   rules out an E_i inside another E_j (its X_i would occur in t_j) and
   X_i in E_j for i != j.
4. No X symbol occurs in a outside the E_j: the cone of a without
   descending into any E_j (`w.occurs`). With 3: each X_j occurs only in
   its own E_j, as the side of the definition.
5. Every E_j is positive in a (`w.polarity`; one walk for all of them).
6. a has no users: users(a) is empty (`w.used`; its only uses are root
   slots, which the checker does not track).
7. No earlier `w` step has its a in the class of this a (`w.shape`: one
   weak edge out of a class, so the path at `q` is unique).

Linear: checks 1, 4 and 5 walk a's cone once each, check 3 walks the
union of the t_j's cones once (one visited set), check 2 is constant per
definition.

Effect: the weak edge class(a) -> class(b) labelled X_1 .. X_m; no
union, no patch. a may then be killed by an `x` step.

At `q`, for each root i: in_i and out_i are in one class (X_i empty), or
the walk from class(in_i) along weak edges (each edge leaves the class it
arrives in, by check 7 at most one) reaches class(out_i) without
revisiting a class; X_i is the set of labels on the walk. Otherwise
`q.class`, as today.

The hidden sets must also be checked across roots and premises; per root
alone they are unsound. Counterexample: in_1 = and(x = 0, p) and in_2 =
and(x = 1, p), each dropping its definition of x, give the outputs p and
p: the output is satisfiable, the input (both roots) is not; the
extension must give x one value for both roots. So at `q`, with X the
union of the X_i:

- the X_i are pairwise disjoint;
- no symbol of X_i occurs in another root's input structure (the `d`
  structure of in_j, j != i);
- no symbol of X occurs in the output file (the binding);
- no symbol of X occurs in a premise that `q` lists.

Any violation is `q.hidden`. With one root (sea-terms rewrites the
conjunction of a file's roots as one root) the first two are vacuous.
Reject kinds: `w.shape` (1, 7), `w.def` (2), `w.occurs` (3, 4),
`w.polarity` (5), `w.used` (6), `w.phase`, `q.hidden` (the checks at `q` above, each by
symbol: the X_i pairwise disjoint; no X_i symbol in the `d` structure
of another root's in_j; no X symbol in the output roots' current
structure; no X symbol in the `d` structure of the nodes of a premise
`q` lists).

Verdict lines (Python checker) when some root hides an atom (X not
empty): `hidden: <name>:<sort> ...` (the union X, names as in the term
files, sorted) and `claim: output <=> exists hidden . input` (with `
under the premises` appended as today); `verdict: ok`. Otherwise (no `w`
step, or none on a root's path) the lines are as today.

The claim with drops is the second kind (Certification): for every I,
input(I) implies output(I); and for every I with output(I) there is an
I' that agrees with I outside X and satisfies the input. Proof sketch:
every `e` step is an equivalence under every interpretation. A drop
replaces E by `true` at positive positions only, and the formula is
monotone in a positive position, so a implies b: the first half. For the
second, undo the drops in reverse order. At drop j, var_j occurs in a
only inside E_j and not in t_j; setting var_j to the value of t_j makes
E_j true, so a and b agree, and changes no other subterm of a (the
definitions dropped later included, which hold var_j nowhere). A step of
several definitions is undone at once: no t_i holds any X of the step,
so each X_i := t_i is evaluated independently and every E_i becomes
true. t_j may
mention a var dropped later; that var was set before (reverse order), so
t_j is evaluated with its final value. No dropped var occurs in the
output. The extension is the model converter.

Output: the checkers print `claim: output <=> exists X . input` with X
listed, instead of `claim: input <=> output`; `arena-certify.py`, the
Lean wrapper and `sea-terms --certify` pass the claim kind through, and
sea-terms prints it next to `certify:`. A tool that writes the output as
the rewritten term file (drop-def off) keeps the equivalence claim.

Cost: about 50-80 trusted Python lines (the step, the parallel walk,
the occurrence walks, the polarity walk of about 30 lines, the weak edges
and the hidden-set checks at `q`), the binding check of X, and in Lean the claim
`Claim2 in out X` with one lemma per drop and its composition with the
equivalence steps. The model extension for a sat answer is outside the
checker: the model converter evaluates the dropped definitions in reverse
order of the log's `w` steps (sea-terms `--model` would apply it; not
specified further here).

Decided at approval: `w` only in the final phase (above); the
positive drop (above), with the root conjunct as its special case; the
emission stays at root conjuncts for now (nested scopes later). Not done: the
hidden set in the term file header. It would make the claim readable
from the files alone, but not a model converter: the converter needs the
dropped definitions themselves (x_j = t_j, in drop order), which only
the log has.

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

## Implementation (v1)

Code: `include/sea/Expr/Arena/SolveEqs.hh`, `lib/Expr/ArenaSolveEqs.cpp`;
`runArena`'s `solveEqs` (`ArenaCompare.hh`, `SolveEqsRun`). Front end:
`sea-terms --rewrite=dag --solve-eqs` and the `--solve-eqs-*` options;
`--report-cost`; `--workload=w1|w3` (`tools/sea-terms/Workload.cpp`).
Tests: `sea-arena-solveeqs-test` (unittests/ArenaSolveEqs),
`test/Expr/arena-solve-eqs.test`.

The component is independent of sea-vc and of root elimination: a client
constructs an `Engine` over an arena with its theories and a `Client`,
and calls `phase()` until it returns 0, with whatever other phases it
wants in between (runArena runs the size rules after each phase).

### What a phase does

1. The batch congruence closure (`EqClasses`): the root equalities
   unioned (`x` with true, `not x` with false), closed under congruence
   by passes over the root's cone (a signature table per pass, at most
   64 passes). Search only; in v1 its only output is the census
   (`cc-classes`, `cc-members`, `cc-merges`, `cc-const-atoms`). It is
   built only with `--solve-eqs-census` (off by default; the counters
   then print 0): nothing reads it, and its rebuild each phase was
   14-22% of the rewrite time on some query families.
   Selection does not read it: the batch substitution composes chains
   (x := y, y := 5 gives x the term 5), and `mkShared` finds the merges
   congruence predicts.
2. Candidates from the theories (`Theory::solve`), all tiers up to
   `--solve-eqs-tier`, for every conjunct (records only: no solved term
   is built; the T3 records cost one linear reading of the equation per
   phase, not the lazy enumeration of the design). A candidate is skipped (and
   counted) when its var is tagged keep, was eliminated in an earlier
   phase, occurs in no other conjunct, occurs in its term, its term
   mentions an eliminated symbol, or it carries side conditions or fresh
   symbols (reserved).
3. T0, then T1 in the written orientation (the atom on the left: `x =
   t`, `x = y`), then the other T1 orientations (`t = x`, y := x of `x =
   y`), each in slot order, one per symbol and per equation. A T1 that is
   not written, on an equation that also offers T3 candidates, is a
   choice and goes to step 5 (the cost decides between `b := v - a` and
   `v := a + b` for `v - a = b`). Under a client that is not
   node-additive every T1 goes to step 5.
4. Cycles: Tarjan's SCC over the mention graph of the selection; in each
   non-trivial component the var with the fewest uses (ties: later in
   the term order) loses its orientation; its var and equation are free
   again and the T1 passes run again, the removed (equation, var) pairs
   excluded, to a fixpoint. A selection is committed and the phase ends.
5. Only when nothing was selected in 3 and 4: the improvement step. The
   remaining candidates (T2, T3, the deferred T1), per conjunct in slot
   order; each is costed by the client over the batch plan so far plus
   the candidate (`planDelta`: the whole plan's substitution built in a
   speculation, mentioned terms first, then rejected: planned by building
   tentative nodes, as root elimination's trial, not by `lookupShared`
   alone; a rejected plan leaves no trace); the largest gain
   per conjunct is taken if it is at least `--solve-eqs-min-gain` (1;
   a must symbol: any gain) and acyclic with the plan. Ties: the written
   orientation, then fewer uses of var, then the term order. When no
   candidate of a conjunct reaches the least gain, its best must
   candidate is taken, if it has one. At most
   `--solve-eqs-trials` (1000) trials per phase. Settled here: the
   design's step 4 ("each alternative orientation of a selected one") is
   not done; T0 / T1 are committed first and the next phase costs the
   rest on the size rules' normal form, as root elimination's trial runs
   its costed kinds only in a round without constants.
6. Commit: for each T3, one `e` step of class `lin` (rule
   `solve-eqs.orient`) replaces `l = r` by `x = t` (a new node, t in
   `P + c - N` form; `Theory::orient`); then two batch `subst` steps
   (rule `solve-eqs.batch`, "Batch subst"): the vars that are terms (T0
   const-term, T2) with their raw terms and their definitions untouched,
   then the atoms with substituted terms and definitions x = sigma(t), in
   witness order (T0 first, then each term after the terms it mentions).
   A group of one is the single step (`adv [k]`). The definitions stay;
   the claim stays equivalence. `--solve-eqs-batch=false`: one single
   step per orientation (chains), the v1 commit.
7. drop-def (`--solve-eqs-drop-defs=auto|on|off`; auto: on with `--solve`
   and neither an output file, `--model` nor a certificate checked by
   Lean; `on` overrides the last): after lin-eqs and a last size phase
   that see the definitions it will remove as gone (Arena.md, "The size
   phase before drop-def"; lin-eqs ran after drop-def before), each root definition x = t whose
   atom x has no other use (kept atoms excepted: `--solve-eqs-keep`, and
   every atom not must under `--solve-eqs-project`) becomes `true`, one
   `w` step per round for all of them (`dropDefs`, one root rebuilt per
   round; the checker also accepts nested positive positions, not emitted
   yet). The claim is the exists-claim; `sea-terms --certify` prints the
   checker's claim (`claim=exists`). A sat model of the input needs the
   model extension (x := t in reverse drop order), not implemented:
   `=on` with `--model` is a usage error. The Lean checker has the `w`
   step (batch subst and drop-def, `ClaimUpTo`; sea-arena-lean main, on
   the elaborated and the direct path), so `=on` is allowed with a Lean
   certificate; `auto` stays off then, as before (a default kept
   unchanged, not a restriction of the checker). The `true` conjuncts stay in the output: the final phase admits
   no `e` step that would remove them, and b is a with each E replaced by
   `true` exactly.

The client of runArena is `AdderClient`: adderCost by a trial
dereference of the planned conjuncts (`derefDelta`, as root
elimination's trial), the projected output by default (definitions of
eliminated atoms dropped, `--solve-eqs-cost=dropped`; `kept` prices the
output as committed), plus `--solve-eqs-nonlinear-penalty` per
occurrence of an eliminated symbol (outside its definition: the
conjunct and the nodes private to it, such as a solved form's pivot
user, are excluded; a user shared with another conjunct counts) as an
argument of a bvmul of two
non-numerals, a division or remainder, or a foreign operator. The
default `dropped` is an open choice: it is what the engine is for
(eliminating symbols) and what drop-def will make the output, but the
committed output keeps the definitions, so on the committed output a T3
move of positive projected gain can have gain 0. Tags: `--solve-eqs-
keep`, `--solve-eqs-must` (a must symbol left: warning
`solve-eqs.must-left`: a must symbol that still occurs in a conjunct
other than one defining it, read from the arena), `--solve-eqs-project`
(QEL: these must, every other atom keep); names are the atoms' printed
names; an unknown name, or one both kept and must, is a usage error,
checked before any file is written.

`--report-cost` prints `rewrite.cost: after= residual= droppable=`:
adderCost of the output's cone, and of the cone without the conjuncts
drop-def would remove (`residualCost`: `x = t` or `t = x` with x an
atom of one use, the conjunct of one use; to a fixpoint). The residual is
the projected size of the output with drop-def; it is computed the same
way for every arm, root elimination's included.

### Results: the 311 queries

`sea-terms --rewrite=dag` on the 311 pure bit-vector queries of the
term-format corpus, three arms: root elimination
with its defaults (re), solve-eqs alone with its defaults (se), and both
(re+se: root elimination's rounds, then solve-eqs's phases).

| arm | adderCost after | residual | DAG nodes | log steps | log bytes | rewrite wall (sum) |
|---|---|---|---|---|---|---|
| re | 4,025,674 | 4,021,838 | 778,065 | 6,178,403 | 447.2 MB | 82.6 s |
| se | 4,021,384 | 4,015,996 | 777,264 | 6,280,107 | 453.2 MB | 96.2 s |
| re+se | 4,013,976 | 4,008,586 | 775,858 | 6,911,788 | 510.4 MB | 105.4 s |

- se against re: adderCost equal on 298 queries, lower on 13, higher on
  none. 89 output files differ (most by renames x := y with the same
  cost). Steps: T0 7,008, T1 1,075 (root elimination: 199 atom steps;
  solve-eqs eliminates every acyclic `x = y`, root elimination only at
  gain >= 1), 28 orientations dropped for cycles (`x = y` chains that
  close), no T2 / T3 (the corpus has no root equation with an
  arithmetic side after the size rules), no T4.
- re+se against se: lower on 4 queries, and all four hit the phase bound
  (32) in both arms; re+se gives them up to 64 rounds. The rest is
  equal. Running beside root elimination adds nothing but rounds.
- Log growth: se +1.6% steps, +1.3% bytes over re (one `subst` step per
  elimination, each with the root `and` again, as root elimination).
  Time: +16% (the T1 steps and the census).

CNF of the certified back end (`sea-arena-solve`) on the 89 queries whose
output files differ between re and se (the other 222 are byte-identical):
equal clause count on 73, lower on 16, higher on none; sum ratio se / re
0.9936; no verdict changed.

Decision with this evidence: solve-eqs's T0 / T1 slice can replace root
elimination's selection (no query worse in adderCost or in our CNF).
The certificate gate passed on the chain commit (single-hypothesis
`subst` steps: 311 / 311 with both checkers, no Lean
fallback). solve-eqs is now the default of `--rewrite=dag`; root
elimination stays an option (`--rewrite-root-elim`, its rounds first;
`--solve-eqs=false` for root elimination alone). On the batch default
(the commit that made it the default) the 311 queries rewrite in every
arm and certify 311 / 311 with the Python checker, with and without
drop-def; CNF against root elimination: 295 equal, 16 lower, none
higher, no verdict changed. The Lean side of that gate is pending: the
Lean checker proves a batch `subst` step by its SAT fallback until its
batch class lands, and has no `w` step yet.

drop-def leaves our CNF unchanged (identical clause counts on all 311):
the certified back end (`sea-arena-solve` of the sea-arena-lean
repository) already drops the free definitions among the roots before it
bit-blasts (`V.freeDefs`, with its own model extension), so a definition
drop-def removes is one the back end would not have blasted anyway. The
arena's drop-def matters for the other consumers (a solver given the
rewritten query, the size of the output) and for the certificate of the
projection, not for our CNF.

### Results: workloads

29 corpus queries of 200 to 6,000 term lines (every eighth by size;
16,438 names under W1), each rewritten as is with solve-eqs (the
reference: residual of solve-eqs on the original query), and under W1
and W3 (seed 1, cyclic pairs 20%) with solve-eqs and with root
elimination. Residual = adderCost without the definitions drop-def would
remove; ratios against the reference (sum, geometric mean of (A+1) /
(B+1)).

| arm | residual sum | gm | max | <= reference | log steps | log MB | wall (sum) |
|---|---|---|---|---|---|---|---|
| original, size rules only | 1.133 | 1.105 | 1.340 | 11 / 29 | 79,174 | 5.1 | 1.8 s |
| original, solve-eqs (reference) | 1 | 1 | 1 | 29 / 29 | 106,986 | 6.6 | 2.1 s |
| W1, solve-eqs | 1.023 | 0.998 | 1.439 | 7 / 29 | 1,419,175 | 418.8 | 17.1 s |
| W1, root elimination | 1.708 | 1.771 | 2.737 | 2 / 29 | 201,765 | 92.2 | 30.5 s |
| W3, solve-eqs | 1.121 | 1.104 | 1.611 | 3 / 29 | 1,424,045 | 428.5 | 17.7 s |
| W3, root elimination | 1.811 | 1.884 | 2.972 | 2 / 29 | 217,562 | 96.9 | 32.8 s |

- Recovery: solve-eqs recovers W1 to within 2% of the reference in sum
  (root elimination leaves 71% more: a rename has gain 0, so it keeps
  the names), and W3 to within 12%. Not exactly: the size phase before
  the first solve-eqs phase rewrites the named definitions (sides
  swapped, equations normalized), and on an equation with a choice the
  cost can pick an input atom over the name (`b := v - a` for `v - a =
  b`); the lit test's small query is recovered exactly.
- Log growth: one `subst` step per elimination redefines the root `and`
  (as many arguments as there are definitions): on W1 the log is 63
  times the reference's (419 MB against 6.6 MB) for 13 times the steps.
  The growth is quadratic in the number of definitions: the largest W3
  query of the sample (365 KB input, 4,279 eliminations) has a 164 MB
  log, which the Python checker did not finish in 11 minutes. Batch
  `subst` ("Checker extensions") makes that one root per phase.
- The milestone-1 reading: sequential root elimination does not recover
  W1 (renames are gain 0), so the batch engine is needed for W1; T3 and
  cycles fire on W3 only.
- With batch `subst` (two steps per phase) on the same 29 queries, the
  outputs unchanged: W1 log 418.8 -> 20.9 MB (steps 1,419,175 ->
  335,284), the largest 160.8 -> 4.2 MB, rewrite wall 16.4 -> 5.6 s; W3
  428.5 -> 23.6 MB, largest 163.6 -> 5.0 MB. The largest W3 log, which
  the Python checker did not finish in 11 minutes as a chain, is checked
  `ok`. The quadratic growth is gone.
- drop-def with one definition per `w` step has the same growth: each
  step redefines the root. W1 with drop-def on: 26,083 drops, the log
  20.9 -> 393.1 MB (largest 126.4 MB). Hence the step over several
  definitions (approved; "drop-def"): one `w` step per round, the same
  drops, W1 22.5 MB (largest 4.4 MB), W3 25.2 MB (largest 5.3 MB),
  against 20.9 and 23.6 MB without drops; the largest logs of both check
  `ok` with the Python checker.
- Fixed on the way: a solved term that is, by sharing, the node of a T2
  var in the same plan (sea-arena-solveeqs-test, planning).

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
  cost oracle is later work. (v1: the removed orientation's var and
  equation are free for another T1 orientation in the same phase.)
- (v1) T0 and T1 are committed before any costed move; the
  improvement step runs only in a phase with no T0 / T1 selection, on the
  size rules' normal form, so its trial plans never include uncommitted
  T1 substitutions.
- (v1) A T1 whose atom is not on the left (`t = x`) is the
  written orientation only when no solved form competes: on an equation
  with T3 candidates it is costed with them.
- (v1) The orientation step needs no unit hint for +-1:
  the `lin` class's equation case already accepts "up to sign" in both
  checkers (Lean `linEqB`: `da == db || da == db.neg`).
- (v1) Batch `subst` reads its hypotheses from b and orders
  them by the witness ("Checker extensions"); no chain case in eqh.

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
  elimination. On the 311 queries solve-eqs alone is never worse in
  adderCost and lower on 13 ("Results: the 311 queries"); root
  elimination stays until the CNF and certificate gates hold, then its
  selection can be replaced.
- The census of the closure (`--solve-eqs-census`, off by default)
  counts a kept definition `x = c` as a class of two members; with
  definitions kept the census cannot answer the census hypothesis. It
  needs the classes without the definitions of eliminated symbols
  (with drop-def, or by excluding them).
- The cost of the improvement step's trials: each costs the whole plan's
  substitution; with many T3 moves in one phase this is quadratic, bounded
  by `--solve-eqs-trials`.
- Contextual elimination under guards (or, =>, ite) is out of scope;
  on the corpus the definitions with arithmetic sides are all under
  guards.
- The form of the occurrence positions the oracle sees (operator and
  slot only, or a theory tag per user) and how the z3 client prices a
  symbol shared between theories.
- sea-mlir has no QEL client; the must-eliminate path is exercised only
  by tests until the z3 port.
