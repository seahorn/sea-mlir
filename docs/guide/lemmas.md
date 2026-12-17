# Lemmas: guided proofs

Some bit-vector facts are out of reach for a solver when it gets them
whole, at 64 bits, inside a large query, but come out quickly when the
proof is cut into steps: a few intermediate assertions, a case split,
and a solver configuration chosen per step. Other facts are cheap to
prove but needed at many places, and the solver would rediscover them at
each one. A lemma handles both. `sea.lemma` states a fact over integer
arguments once, with a proof (its body), and `sea.apply` uses it at a
place in the program by instantiating its arguments. The lemma is proved
in a query of its own; at each application, the program only checks the
lemma's precondition and then assumes its conclusion.

Lemmas are pure: their arguments are integers, and their regions contain
integer operations only. There are no quantifiers. A lemma holds where it
is applied, for the terms it is applied to.

## A lemma and two applications

Save this as `div-mono.mlir`:

```mlir
// x <= y implies x / 3 <= y / 3 (unsigned, 16 bits)
sea.lemma @div_mono z3_params ["sat.smt=true", "smt.bv.solver=2"] requires {
^bb0(%x: i16, %y: i16):
  %ok = sea.icmp ule, %x, %y : i16
  sea.yield %ok
} body {
^bb0(%x: i16, %y: i16):
  %c3 = sea.const 3 : i16
  %qx = sea.udiv %x, %c3 : i16
  %fx = sea.mul %qx, %c3 : i16
  %g = sea.icmp ule, %fx, %x : i16
  sea.assert %g loc("floor")
  sea.lemma.end
} ensures {
^bb0(%x: i16, %y: i16):
  %c3 = sea.const 3 : i16
  %qx = sea.udiv %x, %c3 : i16
  %qy = sea.udiv %y, %c3 : i16
  %ok = sea.icmp ule, %qx, %qy : i16
  sea.yield %ok
}

sea.program @main {
  %a = sea.nondet "a" [0] : i16
  %b = sea.nondet "b" [1] : i16
  %c = sea.nondet "c" [2] : i16
  %ab = sea.icmp ule, %a, %b : i16
  %bc = sea.icmp ule, %b, %c : i16
  sea.assume %ab
  sea.assume %bc
  sea.apply @div_mono(%a, %b : i16, i16)
  sea.apply @div_mono(%b, %c : i16, i16)
  %c3 = sea.const 3 : i16
  %qa = sea.udiv %a, %c3 : i16
  %qc = sea.udiv %c, %c3 : i16
  %ok = sea.icmp ule, %qa, %qc : i16
  sea.assert %ok loc("claim")
  sea.halt
}
```

The lemma has three regions over the same arguments:

- `requires`: one block of pure integer operations ending in
  `sea.yield` of an `i1`. Here: $x \le y$.
- `body`: the proof. A loop-free CFG of pure integer operations,
  `sea.assert` guides, `sea.cond_br` case splits, applications of other
  lemmas, and `sea.lemma.end` at the end of each path. The guide `floor`
  states $3 \lfloor x/3 \rfloor \le x$. An empty proof is a body of one
  `sea.lemma.end`.
- `ensures`: the conclusion, like `requires`. Here:
  $\lfloor x/3 \rfloor \le \lfloor y/3 \rfloor$.

`z3_params` (optional) are z3 parameters for the queries that prove
this lemma: here z3's int-blasting solver for bit-vectors.

The program needs $\lfloor a/3 \rfloor \le \lfloor c/3 \rfloor$ from
$a \le b \le c$. It applies the lemma to $(a, b)$ and to $(b, c)$. Each
`sea.apply @L(t)` means `assert requires(t); assume ensures(t)`.

At 16 bits z3 proves every step of this example without help; the guide
is there to show the form. The same structure carries over to facts at
64 bits that a solver does not prove unguided.

## Check the program and the lemma

```console
$ sea-vc div-mono.mlir --lower
tool.version: sea-mlir ...
lemmas: count=1 applies=2
Warning: a lemma has z3_params: they apply to its parts under --split-asserts, or to a query whose asserts are all its own; this one query runs with the command line's solver options [lemma.z3-params-unused]
...
program: @main
...
solver-answer: unsat
result: unsat
```

`lemmas: count=1 applies=2` says that the verdict includes one lemma and
two applications. One run checks the program and the obligation of every
lemma in the module, applied or not:

```
assume requires(x); body(x); assert ensures(x) at every sea.lemma.end
```

for arbitrary `x`. The lowering (`sea-lower-lemmas`, run by sea-vc right
after parsing) adds each obligation to the program as a branch of its
own, chosen at a new entry block by an `i1` input named `lemma.<L>`.
`unsat` therefore says three things: the claim holds under the assumed
conclusions, each application's precondition holds, and the lemma is
true. The applications form an acyclic graph (a lemma that applies
itself, directly or through others, is refused as `lemma.cycle`), so no
lemma's proof assumes its own conclusion. The soundness argument is an
induction over that graph; it is written out in
[Lemmas.md](https://github.com/seahorn/sea-mlir/blob/main/docs/design/Lemmas.md)
("Semantics"), and [Formal developments](../trust/formal.md) lists no
machine-checked proof of it.

`--lower` is required: each obligation ends in its own `sea.halt`, and
only the lowering merges them into the one-assertion form the VC needs.

## One query per step: --split-asserts

The single query above runs with the command line's solver options; the
lemma's `z3_params` are not used, which the warning says. To prove the
lemma in steps, split the job by assertion:

```console
$ sea-vc div-mono.mlir --lower --split-asserts
tool.version: sea-mlir ...
lemmas: count=1 applies=2
split-asserts.split: folded=2 parts=3 trivial=0 to-solve=3
split-asserts.part: 1 at=div-mono.mlir:12:3 name=lemma.div_mono.floor assumed=0 result=unsat status=0 time=0.060 solve-time=0.022
split-asserts.part: 2 at=div-mono.mlir:13:3 name=lemma.div_mono.ensures assumed=1 result=unsat status=0 time=0.078 solve-time=0.039
split-asserts.part: 0 at=div-mono.mlir:37:3 name=claim assumed=0 result=unsat status=0 time=0.053 solve-time=0.016
split-asserts.part: 3 at=div-mono.mlir:31:3 name=apply.div_mono.0.requires result=unsat status=0 folded=split
split-asserts.part: 4 at=div-mono.mlir:32:3 name=apply.div_mono.1.requires result=unsat status=0 folded=split
split-asserts.parts: total=3 unsat=3 sat=0 unknown=0 other=0 skipped=0 ...
split-asserts.part-diags: none
split-asserts.under: none
result: unsat
```

Each assertion is a part, a separate solver run. The parts of the
lemmas' obligations run first, so a false lemma shows before the parts
that rely on it; each line is printed when its part ends, so the part
numbers (the order of the assertions) are out of order:

- `name=claim`: the program's own assertion.
- `name=lemma.div_mono.floor`: the guide, named `lemma.<L>.<label>`
  after its `loc("floor")`. An unnamed guide is `lemma.<L>.assert<i>`.
- `name=lemma.div_mono.ensures`: the conclusion at `sea.lemma.end`.
  `assumed=1`: the guide before it is assumed in this part. This is what
  makes a guided proof fast: each step is proved once and then used as a
  fact by the steps after it.
- `name=apply.div_mono.0.requires`, `name=apply.div_mono.1.requires`:
  the precondition at each application, numbered among the applications
  of the lemma in program order.
  `folded=split` means the split settled it before the solver (here the
  assumes state it directly).

The parts of `@div_mono` run with its `z3_params`. A key that the lemma
sets replaces the command line's value of the same key in those parts
only. With `--split-asserts-dir=<dir>` the parts and a manifest are kept,
and each part's command line (the manifest's `argv`) shows its
parameters: `--z3-param=sat.smt=true --z3-param=smt.bv.solver=2` for the
two lemma parts, none for `claim`.

`split-asserts.under: none` says that every part ran, so the verdict
rests on no unchecked obligation.

## A false lemma

Change the conclusion to a strict inequality and save the result as
`div-mono-bad.mlir`:

```
  %ok = sea.icmp ult, %qx, %qy : i16
```

The lemma is now false whenever $x$ and $y$ have the same quotient.

### In the interpreter

`sea-run` does not run lemma bodies. At each application it evaluates
the precondition, then the conclusion, on the concrete values:

```console
$ sea-run div-mono-bad.mlir --input=0=5 --input=1=5 --input=2=9
program: @main
nondet: site=0 callee=a width=16 value=5 origin=input
nondet: site=1 callee=b width=16 value=5 origin=input
nondet: site=2 callee=c width=16 value=9 origin=input
status: lemma-violated
at: loc("div-mono-bad.mlir":31:3)
message: lemma ensures violated: @div_mono (its requires holds on these values, its ensures does not)
steps: 13
```

`status: lemma-violated` names the application: the values make the
precondition true and the conclusion false, which is a counterexample to
the lemma. A precondition that fails is `status: assert-failed` at the
application. The exit status is 0 in both cases; read `status:`.

Fuzzing tests the lemmas on the values the program applies them to:

```console
$ sea-run div-mono-bad.mlir --fuzz=1000
...
status: lemma-violated
at: loc("div-mono-bad.mlir":31:3)
message: lemma ensures violated: @div_mono (its requires holds on these values, its ensures does not)
...
fuzz.lemma-violated: 1 trial=10 at=div-mono-bad.mlir:31:3 time=0.002
...
fuzz.status: halted=0 assert-failed=0 assume-blocked=9 step-limit=0 error=0 lemma-violated=1
```

This is cheap and needs no solver, so it is worth running on a new lemma
before trying to prove it.

### In the verifier

```console
$ sea-vc div-mono-bad.mlir --lower
...
solver-answer: sat
nondet: site=5 callee=lemma.div_mono width=1 value=1
nondet: site=3 callee=lemma.div_mono.arg0 width=16 value=65531
nondet: site=4 callee=lemma.div_mono.arg1 width=16 value=65531
replay: assert-failed
replay: assert-at: div-mono-bad.mlir:19:9 inlined-at=div-mono-bad.mlir:13:3
at: loc("lemma.div_mono.ensures"("div-mono-bad.mlir":13:3))
replay: assert-op: div-mono-bad.mlir:13:3 name=lemma.div_mono.ensures
replay: assert-path: div-mono-bad.mlir:2:1
validate: checked=13 mismatches=0 dontcare=0
result: sat
```

The input `lemma.div_mono` is 1: the run took the lemma's obligation
branch, with arguments (in the run shown, both 65531) `lemma.div_mono.arg0` and `arg1` (sites after the
program's own). `name=lemma.div_mono.ensures` says which assertion
failed. The replay ran the lowered program in the interpreter, as for
any counterexample ([Counterexamples](counterexamples.md)).

The program never gets an `unsat` from a false lemma. Split by
assertion, the parts show where the proof breaks:

```console
$ sea-vc div-mono-bad.mlir --lower --split-asserts
...
split-asserts.part: 1 at=div-mono-bad.mlir:12:3 name=lemma.div_mono.floor assumed=0 result=unsat ...
split-asserts.part: 2 at=div-mono-bad.mlir:13:3 name=lemma.div_mono.ensures assumed=1 result=sat ... fail-at=div-mono-bad.mlir:13:3
...
split-asserts.part: 0 at=div-mono-bad.mlir:37:3 name=claim assumed=0 result=unsat ...
...
split-asserts.under: none
result: sat
```

The lemma's parts ran first, so the failed conclusion is the first
`sat` line. The claim's part is `unsat`: it rests on the false
conclusion that the applications assume. The verdict is `sat` because
the lemma's part is.

## Checking one part: split-asserts.under

`--split-asserts-only=<name>` runs one part. Its answer rests on every
lemma whose obligation the run did not check:

```console
$ sea-vc div-mono.mlir --lower --split-asserts --split-asserts-only=claim
...
split-asserts.part: 0 at=div-mono.mlir:37:3 name=claim assumed=0 result=unsat ...
split-asserts.under: lemma.div_mono
result: unsat
```

`split-asserts.under: lemma.div_mono` lists the unchecked lemmas
(conservatively: every lemma of the module with an assertion other than
the selected one). The claim is proved only once each listed lemma is
checked, for example by the full `--split-asserts` run. When the part
assumes assertions before it, the list includes `earlier-asserts`.

## Other jobs

`sea-vc --reach` runs on the lowered program, so its targets include the
lemma branches (`name=lemma.<L>.<label>`) and the applications
(`apply.<L>.<k>.requires`, `apply.<L>.<k>.ensures`). Its `unreachable` answers
rest on the obligations, which the line
`assume.lemma-obligations: lemmas=<n>` reports; the program's own run
discharges it. A `lemma.<L>.ensures` that is unreachable marks a vacuous
lemma: its precondition is unsatisfiable, or no path of its body is
feasible. A conclusion that folds to true is erased by the lowering and
listed only with `--reach-keep-sites`, so its absence from the reach
output is not a sign of vacuity.

The jobs whose property is not the program's assertions, `--check-inb`,
`--check-align`, `--check-ptr-index` and `--check-shadow-start`, drop the program's assertions.
In them each application is assumed as `requires => ensures`, which a
valid lemma makes true everywhere, and no obligation is checked: their
answers rest on the obligations, again reported as
`assume.lemma-obligations: lemmas=<n>` (and as `lemma-obligations` in
`check-inb.discharges: ... under=`). The program's own run checks them.
`--recover-asserts` refuses a module with lemmas.

## Refusals

| kind | cause | what to do |
|---|---|---|
| `lemma.lower` | a module with lemmas without `--lower` | add `--lower` |
| `lemma.job` | `--recover-asserts` on a module with lemmas; `--check-inb`, `--check-align`, `--check-ptr-index` or `--check-shadow-start` on a program whose lemmas were lowered before (`sea.lemmas`) | run `--recover-asserts` on a copy without the lemmas and their applications (dropping an application only drops an assumption); give the check jobs the module with its lemmas |
| `lemma.z3-params-unused` (warning) | `z3_params` without `--split-asserts`, in a query with asserts other than the lemma's | add `--split-asserts` for the per-lemma parameters |
| `lemma.engine-mismatch` | one query with a lemma whose `engine` is not `--solver` | add `--split-asserts` (the lemma's parts run its engine) or `sea-split-lemmas` |
| `lemma.engine-unavailable` | a lemma's `engine` that this sea-vc was built without | use a build with that solver |
| `lemma.z3-params-ignored` (warning) | `z3_params` with a solver other than z3 | per-lemma parameters are z3 only |
| `lemma.cycle` | a lemma applies itself, directly or through others | restructure the proof |
| `lemma.apply-place` | an application outside a program block or a lemma body (in requires / ensures, a `sea.loop`, a macro) | move it into a program block |
| `lemma.op` | an operation a region does not allow: memory, pointers, nondet, `sea.assume` or `sea.unreachable` in a body | lemmas are pure integer facts |
| `lemma.label` | a guide named like the lowering's own checks (`ensures`, `requires`, `apply.*`, `assert<digits>`) | rename the guide |
| `lemma.signature` | an argument that is not a signless integer, or regions whose arguments differ | |

## Facts that depend on constants: generated lemmas

A lemma is a statement about its arguments only. A fact such as
"$\lfloor (\tau + j)/w \rfloor$ equals $\lfloor (\tau + j')/w \rfloor$
for some $j'$ in a small set" becomes nonlinear once $w$ is an argument,
and the guided steps no longer solve fast. Keep such constants in the
lemma and emit one lemma per constant that the program uses, named after
the constants. `sea-gen-straddle-lemmas` (installed with the release;
`utils/gen-straddle-lemmas.py` in a source checkout) does this for the fact
that `sea-instantiate-assumes` relies on (a load of `L` bytes over
entries of `w` bytes touches only the entries at a few offsets): for one
`(w, L)` it writes three lemmas, `@divmod_<w>`, `@shift_<w>_<L>` (with
int-blasting `z3_params`) and `@straddle_<w>_<L>` (a case split that
applies the other two), and a program that applies the last one.

```console
$ sea-gen-straddle-lemmas --w 3 --load 5 --width 16 > straddle.mlir
$ sea-vc straddle.mlir --lower --split-asserts
...
lemmas: count=3 applies=1
split-asserts.part: 0 at=straddle.mlir:12:3 name=lemma.divmod_3.ensures assumed=0 result=unsat ...
split-asserts.part: 1 at=straddle.mlir:37:3 name=lemma.shift_3_5.ensures assumed=0 result=unsat ...
split-asserts.part: 2 at=straddle.mlir:73:3 name=lemma.straddle_3_5.apply.shift_3_5.0.requires assumed=0 result=unsat ...
...
split-asserts.part: 4 at=straddle.mlir:80:3 name=lemma.straddle_3_5.ensures assumed=2 result=unsat ...
...
split-asserts.parts: total=7 unsat=7 sat=0 unknown=0 other=0 skipped=0 ...
split-asserts.under: none
result: unsat
```

Inside a lemma body, an application of another lemma is checked like a
program's (`lemma.straddle_3_5.apply.shift_3_5.0.requires`), and each
`sea.lemma.end` of the case split has its own `ensures` part. The
script's default width is 64. In a source checkout,
`utils/check-straddle-lemmas.py` checks the table of `(w, L)` that the
pass uses at that width (a development gate; not installed).

## Further reading

- [Lemmas.md](https://github.com/seahorn/sea-mlir/blob/main/docs/design/Lemmas.md) (in the repository):
  syntax, semantics, the lowering, every sea-vc and sea-run rule, limits.
- `test/VC/lemma-straddle.mlir` in the repository: the same guided
  proof with mutants, each caught by the obligation it breaks.
- `sea-vc --agent=lemma`, `sea-vc --agent=checks` (split-asserts),
  [sea-vc checks](../agents/sea-vc/checks.md),
  [sea-run output](../agents/sea-run/output.md).
