# Uninterpreted functions (proposal)

Status: proposal, not implemented. Open decisions are marked **D1** to
**D7** in section 9.

## 1. Goal

Model, in the VC, operators and external functions that sea-vc cannot
encode, such as `exp`. The VC abstracts each one as an uninterpreted
function (UF) of its arguments. An unsat answer then holds for every
function with that signature, and so for the real one. A sat answer is a
counterexample only once the real function confirms it.

Uses:

- `sea.fp.exp`: sea-run computes it, sea-vc refuses it today
  (`vc.fp-op-unsupported`).
- External pure functions of a front end (libm, a custom kernel
  operator) that have no definition in the module.
- Defined functions that are expensive to encode, abstracted on purpose.

## 2. What exists

- **Declarations.** A body-less private `sea.func` is a declaration
  (PureFunctions.md, section 4). It is resolved by `--link`; left
  undefined, its call is refused: `call.undefined` in sea-inline-calls,
  `interp.call-undefined` in sea-run. `sea.call` is `Pure`, so `cse`
  already merges two calls of one function on the same SSA operands.
- **Function terms.** Expr has `FDECL` / `FAPP` with any arity. z3
  (ExprToZ) and Yices marshal applications of any arity; Bitwuzla only
  0-ary constants (`MarshalBitwuzla.cpp:142,295`).
- **Ackermann lowering.** `Ackermannizer` (Ackermann.md) lowers
  read-only arrays, which are 1-ary UFs. Each distinct read becomes a
  fresh constant, the pair constraints `i_k = i_l -> r_k = r_l` are added,
  and pairs are dropped when decided apart (linear forms, residues,
  leaves, the difference decider). Reads with equal linear forms share
  one constant. `AckermannModel` rebuilds the function as a finite table
  for replay and validation.
- **Lazy pairs.** `--ack-relax=all` (Ackermann.md, "Lazy constraints")
  solves with every pair constraint omitted. After a sat it adds the
  constraints the model breaks and solves again, with `fresh` or
  `incremental` solvers and a bounded number of rounds.
- **Native UFs.** `--ro-arrays=uf` passes read-only arrays to the solver
  as UFs and leaves consistency to the solver. It is a measurement mode.
- **Unconfirmed sat.** `summary-cex: unconfirmed`, exit 10, is the class
  of a sat that is real for an abstraction but not confirmed for the
  original.

## 3. Proposal in one paragraph

Mark a `sea.func` with the attribute `sea.uf`. The VC encodes each call
of it as an application `fn.<f>(a_1, ..., a_k)` of a UF over the
argument and result bit-vectors; floats are their bits. The applications
go through the existing Ackermann lowering, generalized from one index
to a tuple of arguments. The same three modes as for arrays apply:
eager (default), lazy (`--ack-relax`), and native (the solver's UF).
sea-run runs the body when the function has one; without a body it
takes the value from the model (replay) or from inputs. Replay compares
the model's table with the real values. A difference is not a bug: the
counterexample is unconfirmed (exit 10), and the difference is the
refinement material.

## 4. The IR

`sea.uf` (unit attribute) on a private `sea.func`:

- **Signature.** Integer and float arguments, one integer or float
  result. Pointers, memories and structs are refused (`uf.signature`);
  structs can be scalarized by the front end. More results is later
  work (one UF per result).
- **Without a body** (an external function): the claim that it is a
  mathematical function is the front end's (trusted, as the LLVM flags
  are). The ledger counts it: `assume.uf-function: funcs=<n> calls=<n>`.
- **With a body** (a macro): the VC abstracts it anyway; sea-run and the
  inlining oracle run the body. A macro body is total and pure, so the
  abstraction needs no assumption.
- **sea-inline-calls** keeps the calls of a `sea.uf` function (it inlines
  everything else). The passes after it must accept `sea.call` of a
  `sea.uf` callee: the lowering's `sea-refuse-calls` and VCGen's
  `vc.call-uninlined` let these through, and every pass that matches
  calls must be audited, as for floats (FloatingPoint.md, 7.1 item 8).
- **`sea.fp.exp` and future unsupported ops** take the same path without
  a declaration: `--vc-unsupported=uf` encodes each one as the UF
  `fn.sea.fp.exp.<type>`, and sea-run computes it exactly. This is the
  smallest first deliverable for the stated use (**D1**).

## 5. The VC

**OpSem.** A call becomes `FAPP(fdecl fn.<f>, args)`. Expr is hash-consed,
so equal argument terms give one node: the "weak Ackermann" of the
original idea is what Expr does already, before any lowering.

**The rewriter** (`--simplify`, `--seam`, solve-eqs). An application is
an atom, as FP nodes are now (no rule). The places that test for `FAPP`
of arity 1 as a constant (`BvRules.hh:90,827`, `AddrRangeMap.hh:590`,
`Ackermann.hh:115`) must not take an n-ary application for a constant.
The arena paths (`--rewrite-log`, `--terms`, sea-terms) refuse
applications in the first version (`vc.uf-arena`), as they refuse FP.

**The lowering.** It generalizes `Ackermannizer` from `select(A, i)` to
`f(a_1..a_k)`. The tuple is the index. Two applications share one
constant iff every component pair has equal linear forms. A pair
constraint is

    (a_1 = b_1 /\ ... /\ a_k = b_k)  ->  r = r'

and it is dropped iff some component pair is decided apart by the
existing deciders (numerals, linear forms, residues, leaves). Floats are
bits: numeral pairs decide, linear forms do not apply (an FP result is an
atom). The model is the table `F_f = {(v_1..v_k) -> r}`, rebuilt by
`AckermannModel`. A broken pair in the eager mode is a lowering bug
(`vc.ackermann-inconsistent`, exit 2), as for arrays.

**The modes** (`--uf=eager|lazy|native`, default eager, **D2**):

- **eager**: every pair that is not decided apart. This is the existing
  default for arrays.
- **lazy**: `--ack-relax` restricted to UF pairs, all omitted at first.
  This is the original idea of the proposal: hash-cons and linear-form
  sharing only. It is refined by the pairs the model breaks, with the
  same round bound and fallback to eager. Without refinement a sat model
  may give two equal argument tuples different results, which is not a
  function and so no counterexample of any program. It must never be
  reported as one: the loop or the fallback must reach a consistent
  model first.
- **native**: `FAPP` to the solver. Consistency is the solver's
  (congruence closure in z3's SMT core, lazy Ackermann in Bitwuzla once
  the marshal takes n-ary applications). Note: z3's QF_BV SAT pipeline
  takes UFs only through `ackermannize_bv` under its 1000-lemma limit,
  and falls back to the SMT core above it (Ackermann.md, "Why"). That is
  the reason eager is the default for arrays, and it applies here.

**Cost.** Pairs are quadratic in the distinct calls of one function. A
handful of `exp` calls is a few dozen constraints of k bit-vector
equalities each, small next to memory reads (vcc has hundreds). The cost
grows with `--unroll`: a call in a loop body of bound n gives n calls and
n^2/2 pairs. Where calls in one unrolled body differ by a loop-carried
float, no decider separates them. The lazy mode is meant for that case.
This is a hypothesis to measure (section 8), not a reason to change the
default before a measurement.

## 6. Counterexamples

- **Replay.** At a call of a `sea.uf` function, the interpreter asks the
  model for the table value at the call's argument values (a new
  `ModelSource` entry next to `get` / `getCell`). With a body (or for
  `sea.fp.exp`), it also computes the real value.
- **Validation.** A difference between the table value and the real
  value is not a disagreement of the VC and the interpreter (exit 2). It
  is the abstraction's gap: the run continues with the real value,
  `uf-cex: unconfirmed funcs=<n> diffs=<n>`, exit 10 (the summary-cex
  class). If the real run still fails the assert, the counterexample is
  confirmed for the original (exit 1). The run with the real value can
  then take another path than the model; that is expected, and a
  confirmed failure is still a real failure (**D3**).
- **Without a body**, nothing can confirm a value. A sat is always
  `uf-cex: unconfirmed`, with the table printed (`uf.value: f(<args>) =
  <r>`) so that the user can check it.
- **sea-run alone** on a body-less `sea.uf` call takes values from inputs
  (`--uf-value 'f(1,2)=3'`, **D4**). Without one it is the existing error
  `interp.call-undefined`.

## 7. Improvements over the bare idea

1. **Refinement by points.** A diff in replay gives the fact
   `f(v) = real(v)`. Adding it and solving again is a CEGAR loop that
   needs no interpolation. It often settles a counterexample that hinged
   on one bad value. Bounded rounds; it can diverge on floats (**D5**).
2. **Axioms by lemmas.** Facts about f (`exp(x) > 0` for non-NaN x,
   monotone, `exp(+inf) = +inf`, `exp(NaN) = NaN`) are `sea.lemma`s over
   the UF. With a body they are obligations. Without one they are trusted
   and counted (`assume.uf-axiom`). This uses the existing lemma path and
   needs no new mechanism. Later work, once a use shows which facts
   matter.
3. **Special values for FP built-ins.** For `fn.sea.fp.exp`, the cheap
   cases (NaN, the infinities, the zeros) can be constraints at each
   application, each proved against APFloat once. Later work.
4. **Sharing beyond hash-consing.** Linear-form sharing comes free from
   the lowering (`x + 1` and `1 + x` are one read).

## 8. Bottlenecks and risks

- **Quadratic pairs under unrolling** (section 5). Measure before
  choosing a default other than eager: `--ack-dump-pairs` and
  `vc.ackermann-*` counters per function on NKI-shaped kernels with
  `exp` in loops.
- **z3's UF handling** in the QF_BV pipeline (native mode, section 5).
- **Bitwuzla** marshals only 0-ary applications today: n-ary
  applications are needed for native mode with Bitwuzla.
- **The arena paths** refuse UFs in v1. Certificates over UF terms need
  an extension of the term format and both checkers.
- **The passes that see calls** after sea-inline-calls must be audited
  (`--split-asserts`, `--check-inb` parts, sea-summarize-loops, the
  loop rules, sea-lift-loops).
- **Validation's model reads.** A z3 model value with an FP subterm is
  not read back (`z3HasFpTerm`). UF results of float sort are bits, so
  this does not apply unless an argument is an FP term. Check it.

## 9. Decisions

- **D1.** The first deliverable: `sea.fp.exp` as a UF only
  (`--vc-unsupported=uf`), or user declarations as well.
  Recommendation: exp first, since it is the use and touches no pass;
  declarations next.
- **D2.** The default mode: eager (recommended, as for arrays), with
  lazy and native as options until measured.
- **D3.** The exit code of a counterexample confirmed after replay with
  real values on a different path than the model's.
- **D4.** Whether sea-run takes `--uf-value` inputs, or a body-less
  `sea.uf` is replay-only.
- **D5.** Whether point refinement (7.1) is in scope for v1.
- **D6.** The VC name prefix `fn.` (`uf.` is taken by `--ro-arrays=uf`).
- **D7.** Whether `sea.uf` on a defined function needs a separate check
  that the body matches what the replay assumes (it is the same body, so
  likely not).
