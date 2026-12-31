# A QF_BV driver for the arena

Status: experiment, a study driver. `utils/sea-qfbv` decides one QF_BV
query with the arena rewriter in front, for studies on outside SMT-LIB
benchmarks. It is not an SMT-LIB solver: it reads the asserts of a file
and nothing else (no incremental commands, no options, no models), and
its goal is core solving, not compliance. `utils/sea-qfabv` puts a
certified stage for bit-vector arrays in front of its cert mode (section
"QF_ABV").

## Usage

```console
$ utils/sea-qfbv q.smt2 --mode=cert
sat
stats: mode=cert rewrite=0.081 check=0.115 solve=0.128 total=0.326 lean-bin=/opt/sea-arena-lean/bin nodes-before=36 nodes-after=27 check-path=direct claim=equivalence cnf-vars=486 cnf-clauses=843 reason=ok
```

The input is SMT-LIB (z3's parser) or a term file (`sea-terms 1`). The
first line is the answer, `sat`, `unsat` or `unknown`; the second has the
wall time of each stage and the sizes known to it. `reason=` names why an
answer is unknown:

| reason | meaning |
|---|---|
| `unsupported:<op>` | an operator the SMT-LIB converter has no form for (sea-terms error `smt.unsupported`) |
| `parse-error` | z3 refused the file (`smt.z3-internal`) |
| `not-bv` | a term outside the Boolean / bit-vector layer (`sea-terms --bv-only`) |
| `timeout:<stage>` | the stage (rewrite, check, elab, solve) ran out of time |
| `rejected:<stage>` | a verified step did not accept (the checker, or sea-arena-solve's LRAT or model check) |
| `solver-unknown:sat-limit` | CaDiCaL stopped at a limit (`solve.sat-exit: 0`) |
| `solver-unknown:uninterpreted-sat` | sea-arena-solve found the query satisfiable only with foreign functions or values of sort other uninterpreted (`verdict: uninterpreted-sat`, exit 11): no answer for the query; `uninterpreted=` / `uninterpreted-atoms=` list the foreign functions / the atoms of sort other left uninterpreted (comma-separated, each name URL-quoted). A malformed `solve.uninterpreted` line gives `error:solve:uninterpreted-line` |
| `solver-unknown:<why>` | the solver gave up for another reason |
| `error:solve:sat-exit-<n>` | CaDiCaL exited `<n>`, not 0 (127: it did not run) |

`lean-bin=` (cert mode, `--check`) is the directory of the Lean tools that
ran, URL-quoted.

`--timeout S` bounds the whole run (300 s), `--rewrite-timeout`,
`--check-timeout` and `--solve-timeout` each stage (default: what is
left). These are wall limits, fine for a study; `--rlimit N` gives z3 a
deterministic budget. `--arena-defer=0` and
`--arena-no-group-fixpoint` are handed to `sea-terms`: AC chains are opened
level by level, and everything is normalized after each group phase
(Arena.md, "Deferral of AC chains", "Group phases to a fixpoint"). `--keep DIR`
keeps the intermediate files.
`utils/sea-qfbv --agent` is the guide. A release installs it as
`bin/sea-qfbv`, next to `sea-terms`; the Lean tools of cert mode come
from the sea-arena-lean binary release, named by `--lean-bin` or
`SEA_ARENA_LEAN` (docs/Release.md, "Certified workflow").

## The two modes

`--mode=cert` answers only through verified steps:

1. `sea-terms --bv-only --rewrite=dag --arena-log=q` rewrites the query
   and writes the certificate log with `q.in.terms` and `q.out.terms`.
   No `--solve`, so drop-def stays off and the claim is an equivalence. `--drop-defs` passes
   `--solve-eqs-drop-defs=on`: the Lean checker checks the `w` steps and the
   claim is `exists` (default off; not yet measured).
2. `sea-arena-vcheck --arena` checks the log against the two files; exit
   5 (a step outside the direct path) sends the log through
   `sea-arena-elab` and `sea-arena-vcheck` on the elaborated log.
3. `sea-arena-solve q.out.terms` bit-blasts the output, runs CaDiCaL and
   checks its LRAT proof (unsat) or evaluates the file under its model
   (sat).

The answer is `sat` or `unsat` only when every step accepted. The
conversion of SMT-LIB to `q.in.terms` (z3's parser, Expr, the arena's
import) is not verified (ArenaFormat.md, "Converters"): the certificate
speaks about the term file.

`--mode=z3` rewrites the same way and gives the output to z3 with a
bit-blasting tactic (below). `--check` also checks the log; the answer is
then given only when the checker accepts. With `--solve`, sea-terms drops
definitions that nothing else uses (drop-def), and the claim is
`output <=> exists hidden . input`, which keeps satisfiability either way.

## The z3 tactic

The arena has done the word-level work, so z3 is to bit-blast and search,
not rewrite again. Its default for a QF_BV query, the `qfbv` tactic
(`src/tactic/smtlogics/qfbv_tactic.cpp`), runs a word-level preamble
(simplify, propagate-values, solve-eqs, elim-uncnstr, bv-divrem-bounds,
reduce-bv-size, two more simplify passes, max-bv-sharing, Ackermann's
reduction) and then bit-blast, aig (under a memory bound) and sat.
`sea-terms --solve=z3` used that default (z3's solver with no logic and
no tactic, which picks `qfbv` at the first check). It now takes
`--z3-tactic`:

| value | tactic |
|---|---|
| `aig` (default, for a pure bit-vector input) | `(then bit-blast aig sat)` |
| `bitblast` | `(then bit-blast sat)` |
| `default` | z3's own (`qfbv` for a QF_BV query) |
| any other | that tactic expression |

The default `aig` applies only when every root is in the Boolean /
bit-vector layer. An input with an Int or Real term, an uninterpreted
function or sort gets z3's own default tactic instead (the bit-blaster
cannot take it), and `solve.z3-tactic` says `default (non-bv input)`. An
explicit `--z3-tactic` value is used as given, also on such an input.

The bit-blaster (`bit_blaster_rewriter.cpp` in z3 5.5.0) has circuits for
some bit-vector operators only, which matters without a `simplify` in front:

- It refuses `bvudiv`, `bvsdiv`, `bvurem`, `bvsrem` and `bvsmod` ("you must
  simplify the goal before applying bit-blasting"). It takes z3's internal
  forms, `bvudiv_i` and so on, which have no meaning for a zero divisor.
- `bvult`, `bvsub`, `zero_extend` and others it rewrites after their
  arguments are blasted. That rewrites the bits of the arguments too, so a
  circuit another term also uses is in the result twice.

z3's `simplify` removes both kinds, and also rewrites the rest of the query
again, which would hide what the arena's output is worth. So under `aig`,
`bitblast` and `postblast` the marshaller gives z3 only operators the
bit-blaster has a circuit for (`SolverConfig::z3BlastNative`):

| operator | given to z3 |
|---|---|
| `(bvudiv x y)` | `(ite (= y 0) ones (bvudiv_i x y))` |
| `(bvurem x y)` | `(ite (= y 0) x (bvurem_i x y))` |
| `(bvsdiv x y)` | `(ite (= y 0) (ite (bvsle 0 x) ones 1) (bvsdiv_i x y))` |
| `(bvsrem x y)`, `(bvsmod x y)` | `(ite (= y 0) x (bvsrem_i x y))`, `bvsmod_i` |
| `(bvult x y)`, `(bvugt x y)`, `(bvuge x y)` | `(not (bvule y x))`, `(not (bvule x y))`, `(bvule y x)` |
| `(bvslt x y)`, `(bvsgt x y)`, `(bvsge x y)` | the same with `bvsle` |
| `(bvneg x)` | `(bvmul ones x)` |
| `(bvsub x y)` | `(bvadd x (bvmul ones y))` |
| `((_ zero_extend k) x)` | `(concat 0 x)` |
| `bvnand`, `bvnor`, `bvxnor` | `bvnot` of `bvand`, `bvor`, `bvxor` |

A divisor that is a nonzero numeral needs no `ite`. The multiplier has a case
for the factor `ones` (-1), so a negation is one adder. In one run on 33 sea-vc
queries, `(bvadd (bvnot x) 1)` and `(bvnot (bvadd x ones))` gave bit-blasted
queries of about the same size and answered fewer. Only z3 gets these terms:
the arena, the certificate log, term files and printed SMT-LIB have the SMT-LIB
operators, and `solve.z3-tactic` does not show the difference. z3's own tactic
(`default`) and a tactic expression get the SMT-LIB operators. So the forms
with z3's rewriter in front are tactic expressions:

| name | with z3's `simplify` in front |
|---|---|
| `aig` | `(then simplify bit-blast aig sat)` |
| `bitblast` | `(then simplify bit-blast sat)` |
| `postblast` | `(then simplify <the postblast expression>)`, the expression under "The arena backend" below |

A z3 that does not know the internal operators, or whose bit-blaster refuses
them, is the error `terms.z3-divrem` (sea-vc: `vc.z3-divrem`), found by a
probe before the solve; a probe that a global z3 parameter stops (a resource
limit) is no refusal, and the solve goes on. `test/Expr/z3-divrem.test`
checks the pinned z3, that error (planted), and each form against the SMT-LIB
definition.

Measured on 120 queries rewritten by the arena (all 70 sea-vc queries of the
set, and 50 of its 157 SMT-LIB files: those with a division first, then what
ran in the time available; 3 more files that hit the 60 s wall limit are left
out; 10 s limit, one run, pinned z3): the operators above against the former
tactics, which gave z3 the SMT-LIB operators, with `simplify` in front for a
division. The answers agree. Answered, former -> now:

| queries | `aig` | `postblast` |
|---|---|---|
| sea-vc, no division (54) | 41 -> 44 | 42 -> 42 |
| sea-vc, division (16) | 9 -> 11 | 9 -> 10 |
| SMT-LIB, no division (28) | 6 -> 8 | 5 -> 8 |
| SMT-LIB, division (22) | 9 -> 10 | 9 -> 8 |
| time on those both answer | 162 -> 158 s | 149 -> 136 s |

One query that the former tactic answers is lost under `aig`, three under
`postblast`. On the 16 sea-vc queries with a division, those both answer
take longer than with `simplify` in front: 37 -> 45 s and 30 -> 36 s.

Nothing else is needed for QF_BV: the bit-blaster takes `ite` on
bit-vectors and every other operator of the term format, and the `sat`
tactic takes the Boolean structure. It refuses `distinct`, which never
reaches it: the reader makes disequalities of it (below), and z3 gets each
as a negated equation. Arrays and uninterpreted functions would need
Ackermann's reduction; sea-qfbv refuses them (`not-bv`).

`aig` is the default because, on the 435-file sample below, it answers
about as many files as `bitblast` (266 against 263) and its solve time summed
over the 258 files both answered is about 15% less (361 s against 422 s).

`sea-terms` does not set z3's `sat.euf` for a tactic ending in `sat)`,
as `sea-vc --z3-tactic` does: a deliberate difference. The tactics here
get a bit-vector query already rewritten by the arena, and the choice of
the SAT solver's mode is left to z3's default.

## SMT-LIB coverage

z3 parses the file; the converter from z3's terms to Expr writes the
operators that the term format has no row for with ones it has, so the
checkers need nothing new:

| SMT-LIB | written as |
|---|---|
| `(distinct a b c ...)` | the pairwise disequalities (`distinct` of two) |
| `(bvcomp a b)` | `(ite (= a b) #b1 #b0)` |
| `((_ rotate_left k) x)`, `rotate_right` | `concat` of two `extract`s (k mod w; `rotate_right k` = `rotate_left (w - k)`) |
| `(ext_rotate_left x n)`, `ext_rotate_right` | `(bvor (bvshl x s) (bvlshr x (bvsub w s)))` with `s = (bvurem n w)` (mirrored) |
| `((_ repeat n) x)` | `concat` of n copies |
| `bvnand`, `bvnor` (binary in z3) | `bvnot` of `bvand`, `bvor` |
| `bvxnor` of n arguments | left fold: `bvnot` of `bvxor` of the result so far and the next argument |
| `bvredor`, `bvredand` | `(ite (= x 0) #b0 #b1)`, `(ite (= x ones) #b1 #b0)` |

`test/Expr/smt2-qfbv-constructs.test` checks each against z3's meaning
of the input. Another operator z3 has and Expr has not (the overflow
predicates `bvuaddo` and friends of SMT-LIB 2.7, for one) is the error
`smt.unsupported` naming it.

The reader is already z3's: sea-terms calls `Z3_parse_smtlib2_string` and
converts z3's terms (`lib/Expr/ZToExprNoRec.cpp`). The long tail of
syntax (`let`, `define-fun`, named terms, indexed numerals) is z3's, so a
new construct costs one case in the converter, in terms of operators the
format has. A reader of our own would trade that for control over memory
and parse time on large files, which z3's parser does not give; it is not
needed for coverage.

## A sample

The sample is ten files per family of the non-incremental SMT-LIB QF_BV
benchmarks (435 files in all): per family the files of at most 5 MB,
sorted by size, picked at evenly spaced ranks over the smallest 70% (all
files of a family with ten or fewer). 30 s per file,
`--rewrite-effort=fast`, v0.15.1, one run per mode, four at a time on a shared
machine, so the wall times are of that load. Every answer agreed with the file's
`:status` and with the other modes (0 wrong answers); every unknown is a
timeout; no run crashed, and no file needed an operator outside the
converter's. Answered out of 435:

| mode | answered | unknown |
|---|---|---|
| cert (CaDiCaL, verified) | 279 | 154 solve, 1 check, 1 rewrite timeouts |
| z3, `bitblast` | 263 | 165 solve, 7 rewrite timeouts |
| z3, `aig` | 266 | 162 solve, 7 rewrite timeouts |
| z3, `postblast` | 264 | 164 solve, 7 rewrite timeouts |
| z3, `default` (qfbv) | 290 | 141 solve, 4 rewrite timeouts |

On the 244 files all five answered, the sums of the solve stage are
542 s (cert: bit-blasting in Lean, CaDiCaL, the LRAT check), 350 s
(`bitblast`), 304 s (`aig`), 376 s (`postblast`) and 404 s (`default`). In z3 mode the solve
stage starts after the rewrite: it includes giving the query to z3.

What the sample shows:

- `aig` is faster than `bitblast` on the common files and answers about as
  many; neither dominates (8 files only `aig` answers, 5 only `bitblast`).
- z3's preamble still pays on some families after the arena's rewrite
  (`default` answers 31 files that `aig` does not, and `aig` 7 that
  `default` does not). Which of its steps does it is open. On the files both
  answered, `aig` is faster (384 s against 483 s).
- cert mode answers more than z3 with the same rewrite (CaDiCaL against
  z3's SAT solver); on the common files its solve stage takes longer.
- The rewrite with `--solve` (z3 mode) drops definitions, so its output
  is smaller than cert mode's.

## QF_ABV

`utils/sea-qfabv` decides a query with arrays through verified steps
only, by chaining two certified stages. It answers `sat` or `unsat` only
when every checker accepted; anything else is `unknown` with a reason.

```console
$ utils/sea-qfabv q.smt2 --lean-bin /opt/sea-arena-lean/bin
unsat
stage1: time=0.059 nodes-before=17 nodes-after=20 arrays=1 selects=2 cells=2 pairs=1 lemmas=1 unclassed=0 log-bytes=773 check=0.229 claim=exists-hidden
stage2: rewrite=0.041 nodes-before=11 nodes-after=1 link=sha256:23724f86e1d50536 check=0.113 check-path=direct claim=equivalence solve=0.113 cnf-clauses=2
stats: mode=cert total=0.558 lean-bin=/opt/sea-arena-lean/bin reason=ok
```

### The fragment

Booleans, bit-vectors, and one-dimensional arrays indexed by bit-vectors
with bit-vector elements, `(Array (_ BitVec I) (_ BitVec E))`, with
`select`, `store`, `const-array`, `ite` and `=`. `sea-terms
--arrays-stage` checks this first, before any work, and refuses the
rest with a reason of its own:

| reason | what |
|---|---|
| `quantifier` | a quantifier or lambda |
| `uf` | an uninterpreted function application |
| `array-nested` | an array whose index or element is an array |
| `array-bool-elem` | an array of Bool elements (a bv1 encoding is not done) |
| `array-sort` | another index or element sort (Int, Real, ...) |
| `array-op` | an array operator other than select, store, const-array |
| `not-bv` | another sort, or an operator the term format has no row for (z3's `bvumul_noovfl`, for one) |
| `sort` | a term the type checker finds ill-sorted |

After the rules and the reduction:

| reason | what |
|---|---|
| `array-ext` | an equation of two arrays is left (extensionality is not supported; `const-array(v) = const-array(w)` is removed by `arr.const-eq`) |
| `array-kept` | an array used other than by a read is left |
| `name-clash` | a fresh cell's name is the name of an input constant |
| `plain-form` | the output file does not read back to the same bytes (a bug: see "The link") |

### Stage 1: the arrays

`sea-terms q.smt2 --arrays-stage=s1` runs the Expr rewriter of `sea-vc
--simplify --simplify-arrays` (the bit-vector rules of BvRules.hh and the
flat array rules, FlatArrayRules.hh) over the conjunction of the asserts,
then the Ackermann reduction of the base arrays (ArrayAckermann.md), and
writes the rewrite log with the layer arrays (RewriteLog.md, "Arrays"):
`s1.log`, `s1.in.terms`, `s1.out.terms`. The same code as sea-vc's, on a
term from SMT-LIB instead of a VC. `sea-arena-elab` and `sea-arena-vcheck`
check the log (the direct path does not read the layer arrays). The
claim, with the arrays `M` hidden on the input side and the cells `V` on
the output side:

    exists V . s1.out   <=>   exists M . s1.in

for every value of the other atoms (an equivalence when no array is left
to reduce). `s1.out.terms` is pure Boolean / bit-vector.

### The link

`s1.out.terms` is written in the plain form (`RewriteLog::setPlainOutput`,
the writer of `writeExprTerms`: ids 0, 1, ... in post order): a file that
sea-terms reads and writes again byte for byte. The term reader changes two
shapes (ArenaFormat.md, "Tools"): an n-ary operator of one argument
is that argument, an `xor` of more than two arguments the left fold of
binary `xor`. z3's reader makes the first (a single assert is a unary
`and`; it keeps `(bvadd x)` and the like), so stage 1 puts the rewriter's
output in the reader's form before the Ackermann step, each change an `e`
step of the class that decides it (`ac(op)`, `slice` for `concat`, labels
`reader.unary` and `reader.xor-fold`). The stage reads its output file
back and writes it again; another text is the error `terms.plain-form`. Stage 2 reads it with
`--arena-log-input-ref`, so its log names its input by the file's SHA-256,
and `sea-arena-vcheck` gets `s1.out.terms` itself as `--input`: the Lean
checker hashes the file and refuses a log that names another one
(`log.input-hash`). Stage 2's claim is then about the very file stage 1's
claim is about. The driver compares the hashes before the check too, only
to name a mismatch (`rejected:stage2:link-mismatch`).

### Stage 2: the bit-vectors

The path of `sea-qfbv --mode=cert` on `s1.out.terms`: `sea-terms --bv-only
--rewrite=dag --arena-log=s2 --arena-log-input-ref` (no drop-def), the
check (`sea-arena-vcheck --arena`, `sea-arena-elab` on exit 5), and
`sea-arena-solve s2.out.terms`. The claim of the log is
`s1.out <=> s2.out`. `--bv-rewrite=off` solves `s1.out.terms` directly.

### The composed claim

- unsat: the LRAT proof refutes `s2.out`; by stage 2, `s1.out` has no
  model; so `exists V . s1.out` is false under every interpretation, and
  by stage 1 so is `exists M . s1.in`: `s1.in` has no model.
- sat: `sea-arena-solve` evaluates `s2.out` true under its model; by
  stage 2 the model satisfies `s1.out`, so `exists V . s1.out` holds for
  the values of the other atoms, and by stage 1 some arrays `M` satisfy
  `s1.in` with them (ArrayAckermann.md: `M(x)` is the cell whose index has
  the value `x`). No model of the input is printed.

Not verified: the conversion of SMT-LIB to `s1.in.terms` (z3's parser,
Expr, the arena import; ArenaFormat.md, "Converters"), as for sea-qfbv,
and the driver's reading of the tools' verdicts. Each stage's claim is a
Lean theorem (`V.check_sound_vcheckWith`, `V.checkD_sound_vcheckWith`, the
`sea-arena-solve` theorems); their composition across the two logs is
the argument above, joined by the hash.

### Output and reasons

The answer line, `stage1:` and `stage2:` with the times and sizes each
stage got to, and `stats:` with the total and `reason=`. Reasons besides
the fragment's: `rejected:stage1:<why>`, `rejected:stage2:<why>` (a
checker did not accept; `<why>` the checker's error kind), `timeout:<stage>`,
`solver-unknown:<why>`, `unsupported:<op>`, `parse-error`,
`error:<stage>:<what>`. `utils/sea-qfabv --agent` is the guide;
`test/Tools/sea-qfabv.test` checks the refusals, a corrupted stage-1 log
and both ways of breaking the link.

## The arena backend

`sea-vc --solver=arena` (also `sea-expr-eval --solver=arena`) puts the
same rewrite (and, by default, z3's bit-blast, AIG and SAT steps) in front of
sea-vc's queries, as a fourth backend of the solver factory (`Backend::Arena`,
`include/sea/Expr/Smt/ArenaSolver.hh`). It is an experiment backend:
every choice below is a switch, so the rewrite can be measured against
plain z3 on the same query.

A check takes the assertions of the solver (all frames, plus the
assumptions of a `check-sat-assuming`), rewrites their conjunction with
the pipeline of `sea-terms --rewrite=dag` (its defaults: solve-eqs and
the linear-equations phase, the dag rules), and gives the output to a
fresh z3 solver under the tactic `aig` by default, as `sea-qfbv` does: z3's
bit-blast, its AIG step and its SAT solver (`(then bit-blast aig sat)`). z3
gets the query by the operators its bit-blaster has circuits for ("The z3
tactic" above). `--z3-tactic=postblast|bitblast|default|<tactic>` replaces it
(`bitblast` as in the table above; `default` is z3's own, preamble included).
`--z3-aig-max-memory` does not gate the AIG step of `aig` or `postblast`.
`--arena-effort=fast` is `--rewrite-effort=fast`.

`postblast`, the default up to v0.15.1, is z3's qfbv tactic without its
preamble (the word-level steps before the bit-blast, which the arena
replaces), that is, its stage from the bit-blast on,
`(using-params (then bit-blast (using-params (then simplify solve-eqs)
:local_ctx true :flat false :flat_and_or false) aig sat) :elim_and true
:push_ite_bv true :blast_distinct true)`, with `sat` for z3's parallel
`psat` (the same unless `parallel.enable`); it omits qfbv's equality-only
branch (bv1-blast, smt) and its `aig.max_memory` guard.
`sea-terms` and `sea-qfbv` take the name `postblast` too.

On 128 sea-vc queries printed as SMT-LIB and run with `sea-qfbv --mode=z3
--rewrite-effort=full` (v0.15.1, two forms of most jobs, 30 s, one run), `aig`
answers 105 and `postblast` 97, all of them among the 105. That mode drops
definitions, which `sea-vc --solver=arena` does only with `--arena-drop-defs`.
With the definitions kept, on those 105 queries, the counts are the same and
the solve times are close (one run on a loaded machine).

| case | what the backend does |
|---|---|
| a query outside the Boolean / bit-vector layer (an array, an uninterpreted function, an Int) | error `vc.arena-unsupported` naming the operators and sorts, exit 1; never solved another way. sea-vc reduces a query to bit-vectors with the Ackermann lowering; a query it leaves with arrays (`--ackermannize=off`, a store the eager lowering keeps, the `--check-inb` parts) is refused |
| push / pop, several checks, assumptions | each check rewrites and solves its whole assertion set anew: no state is kept between checks. `--reach` (incremental or not), `--ack-relax-mode=incremental`, `--split` and `--unroll-check-cuts` run this way |
| unsat cores | not given (error `vc.arena-unsat-core`); sea-vc asks for none |
| models | a model of the asserted query, which sea-vc replays as for any backend. With drop-def off (default) the rewrite is an equivalence over all atoms, so an atom the output lost takes any value (z3's model completion). With `--arena-drop-defs`, the dropped definitions `x = t` are recorded at the `w` step and evaluated in reverse drop order under z3's model (a later round's atom can occur in an earlier round's term, never the reverse), and each `x` takes the value of its `t` |
| `--timeout` | covers the bit-vector check, rewrite and solve: z3 gets what the rewrite left. The rewrite is not interrupted; one that takes the whole timeout answers unknown (reason `timeout`, `rewrite-timeouts=` counts it) |
| warning `vc.arena-round-cap` | at full effort, solve-eqs stopped at its round bound before its fixpoint; the rewrite is still an equivalence, and the output may keep definitions a longer run would have removed |
| `--reach-rlimit` | z3's, for the solve after the rewrite |
| `--smt2` | the query as given to the backend, before the rewrite (`--arena-log` with `sea-terms` gives the rewritten one) |
| `--arena-log=<prefix>` | the certificate log of each check's rewrite (`<prefix>.log`, `.rules.json`, `.in.terms`, `.out.terms`; check $k > 1$ of the run: `<prefix>.<k>.*`), checked by `utils/arena-certify.py`. The certificate is not checked by sea-vc itself |
| auxiliary checks (`--seam-check`, `--narrow-check`, ...) | z3 |
| mul overflow | expanded (as for Yices): the term layer has no overflow predicate |

sea-vc prints `arena.config` (effort, drop-def, the last solve's tactic as
given, `none` when no solve ran),
`arena.checks`, `arena.rewrite-time`, `arena.solve-time`,
`arena.nodes-before`, `arena.nodes-after` (sums over the run's checks;
BRUNCH_STAT lines with `--brunch-stats`) and `arena.rewrite`
(`rewrites=`, `solve-eqs-fired=`, `dropped=`, `rewrite-timeouts=`,
`bv-check-time=`: the walk that checks the bit-vector layer before the
import),
after the solve or the reach targets.

`test/Interp/semantics-arena.test` checks the backend's answers on every
op of the dialect against z3 (`check-semantics.py --arena`), and
`test/VC/arena-solver.test` its models, frames and errors in sea-vc.
