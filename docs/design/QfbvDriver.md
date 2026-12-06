# A QF_BV driver for the arena

Status: experiment, a study driver. `utils/sea-qfbv` decides one QF_BV
query with the arena rewriter in front, for studies on outside SMT-LIB
benchmarks. It is not an SMT-LIB solver: it reads the asserts of a file
and nothing else (no incremental commands, no options, no models), and
its goal is core solving, not compliance.

## Usage

```console
$ utils/sea-qfbv q.smt2 --mode=cert
sat
stats: mode=cert rewrite=0.081 check=0.115 solve=0.128 total=0.326 nodes-before=36 nodes-after=27 check-path=direct claim=equivalence cnf-vars=486 cnf-clauses=843 reason=ok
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
| `solver-unknown:<why>` | the solver gave up for another reason |

`--timeout S` bounds the whole run (300 s), `--rewrite-timeout`,
`--check-timeout` and `--solve-timeout` each stage (default: what is
left). These are wall limits, fine for a study; `--rlimit N` gives z3 a
deterministic budget. `--keep DIR` keeps the intermediate files.
`utils/sea-qfbv --agent` is the guide.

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

One step is required besides those: z3's bit-blaster refuses `bvudiv`,
`bvsdiv`, `bvurem`, `bvsrem` and `bvsmod` ("you must simplify the goal
before applying bit-blasting"). It takes their `_i` forms, which have no
division by zero, and only z3's rewriter makes them, with the case of a
zero divisor as an `ite`. No narrower tactic does that, so `bitblast` and
`aig` put `simplify` first when the query has a division or remainder.
Nothing else is needed for QF_BV: the bit-blaster takes `ite` on
bit-vectors and every other operator of the term format, and the `sat`
tactic takes the Boolean structure, `distinct` included. Arrays and
uninterpreted functions would need Ackermann's reduction; sea-qfbv
refuses them (`not-bv`).

`aig` is the default because, on the 435-file sample below, it answers as
many files as `bitblast` (243) and its solve time summed over the files
both answered is about 20% less (215 s against 266 s).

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
`--rewrite-effort=fast`, several runs in parallel on a shared machine, so
the wall times are of that load. Every answer agreed with the file's
`:status` and with the other modes (0 wrong answers); every unknown is a
timeout; no run crashed, and no file needed an operator outside the
converter's. Answered out of 435:

| mode | answered | unknown |
|---|---|---|
| cert (CaDiCaL, verified) | 259 | 166 solve, 9 check, 1 rewrite timeouts |
| z3, `bitblast` | 243 | 185 solve, 7 rewrite timeouts |
| z3, `aig` | 243 | 185 solve, 7 rewrite timeouts |
| z3, `default` (qfbv) | 281 | 150 solve, 4 rewrite timeouts |

On the 219 files all four answered, the sums of the solve stage are
391 s (cert: bit-blasting in Lean, CaDiCaL, the LRAT check), 266 s
(`bitblast`), 215 s (`aig`) and 229 s (`default`). In z3 mode the solve
stage starts after the rewrite: it includes giving the query to z3.

What the sample shows:

- `aig` is faster than `bitblast` on the common files and answers as
  many; neither dominates per family.
- z3's preamble still pays on some families after the arena's rewrite
  (`default` answers 38 more than `bitblast`). Which of its steps does it
  is open.
- cert mode answers more than z3 with the same rewrite (CaDiCaL against
  z3's SAT solver), but its check stage is the bottleneck on a family of
  large queries (9 of the 10 check timeouts).
- The rewrite with `--solve` (z3 mode) drops definitions, so its output
  is smaller than cert mode's.
