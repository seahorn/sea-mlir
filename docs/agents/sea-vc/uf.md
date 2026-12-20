# sea-vc: Uninterpreted functions, axioms, FP math ops

The details behind the help page `sea-vc --help-page=uf` (the category `uf`) and the workflow topics of `sea-vc --agent`, which point here. `--fp-math` is in `sea-vc --help`; the other options of the category are on that page only. Sections: a worked example with the syntax, the wrapper pattern for special values and known cases, the reference text of the area, its output lines and jsonl records, and every option of the category with its full description. [sea-vc reference](index.md) lists the pages; the design is [UninterpretedFunctions](../../design/UninterpretedFunctions.md) and [FpMath](../../design/FpMath.md).

## Worked example

`uf-syntax.mlir` is the module that `sea-vc --help-page=uf` and `sea-vc --agent=uf` print (test/Tools/uf-syntax.test checks that the three agree):

```mlir
module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
// a function the module does not define: integer or float arguments (at
// least one), one result; every sea.call of it is an application
sea.func private @g(i32, i32) -> i32 attributes {sea.uf}
// axiom: the fact R & G -> E for all arguments, not proved;
// requires R and when G optional (absent: true); ensures E names a UF
sea.lemma @g_ge axiom requires {
^bb0(%a: i32, %b: i32):
  %ok = sea.icmp ult, %a, %b : i32
  sea.yield %ok
} ensures {
^bb0(%a: i32, %b: i32):
  %r = sea.call @g(%a, %b) : (i32, i32) -> i32
  %ok = sea.icmp uge, %r, %a : i32
  sea.yield %ok
}
// trigger: an instance after every call @g(a, b); no requires
sea.lemma @g_le axiom trigger when {
^bb0(%a: i32, %b: i32):
  %z = sea.const 0 : i32
  %ok = sea.icmp ne, %b, %z : i32
  sea.yield %ok
} ensures {
^bb0(%a: i32, %b: i32):
  %r = sea.call @g(%a, %b) : (i32, i32) -> i32
  %ok = sea.icmp ule, %r, %b : i32
  sea.yield %ok
}
// a wrapper: rsqrt(+0) = +inf exact, the default case the bounded op
sea.func @rsqrt_s(%x: f32) -> f32 {
  %r = sea.fp.rsqrt to_nearest_even %x ulp 1 : f32
  %pz = sea.fp.class %x [pzero] : f32
  %inf = sea.const 0x7F800000 : f32    // +inf; -0 is 0x80000000
  %s = sea.select %pz, %inf, %r : f32
  sea.return %s : f32
}
sea.program @main {
  %x = sea.nondet "x" [0] : i32
  %y = sea.nondet "y" [1] : i32
  %lt = sea.icmp ult, %x, %y : i32
  sea.assume %lt
  %r = sea.call @g(%x, %y) : (i32, i32) -> i32
  sea.apply @g_ge(%x, %y : i32, i32)  // assert R; assume R & G -> E
  %ge = sea.icmp uge, %r, %x : i32
  %le = sea.icmp ule, %r, %y : i32
  %f = sea.nondet "f" [2] : f32
  %q = sea.call @rsqrt_s(%f) : (f32) -> f32
  %fz = sea.fp.class %f [pzero] : f32
  %qi = sea.fp.class %q [pinf] : f32
  %t = sea.const 1 : i1
  %nz = sea.xor %fz, %t : i1
  %qok = sea.or %nz, %qi : i1         // f = +0 -> rsqrt_s(f) = +inf
  %a = sea.and %ge, %le : i1
  %ok = sea.and %a, %qok : i1
  sea.assert %ok
  sea.halt
}
}
```

What each part is:

- `sea.func private @g(i32, i32) -> i32 attributes {sea.uf}`: a function the module does not define. Arguments are integers or floats (at least one), one result. Each `sea.call @g` is an application of one function: equal arguments give equal results, and nothing else is known.
- `sea.lemma @A axiom [trigger] [requires {..}] [when {..}] ensures {..}`: the fact `R(x) & G(x) -> E(x)` for every x, not proved. `requires` (R) and `when` (G) are optional; left out, each is true. Each region is one block over the axiom's arguments ending in `sea.yield` of an i1; one of them must apply a UF (a `sea.uf` call or a math op under `--fp-math=uf`), else `lemma.axiom-no-uf`.
- `sea.apply @g_ge(%x, %y : i32, i32)`: a manual instance, in a program block. It asserts R at the call site (the obligation) and then assumes `R & G -> E` there.
- `trigger`: an instance after every application of the trigger function whose operands are the axiom's arguments in order (`sea-instantiate-axioms`, `--uf-instantiate=unary`, the default). Its requires must be the constant true (`lemma.trigger-requires`): the condition goes in `when`.
- `sea.fp.rsqrt to_nearest_even %x ulp 1 : f32`: rsqrt within 1 ulp of the correctly rounded result. sea-run computes it; sea-vc refuses it (`vc.fp-op-unsupported`) unless `--fp-math=uf`, which makes it the bare uninterpreted function `fn.sea.fp.rsqrt.f32.rne.ulp1`: no bound and no special value is encoded. `@rsqrt_s` states the one special value the claim needs (next section).
- Float constants are written as their bits in hex (`0x7F800000 : f32` is +inf, `0x80000000` is -0, `0x00000001` the smallest positive subnormal, `0x7FC00000` the canonical NaN) or as decimals (`0.0`, `-0.0`, `1.5`). The keywords `inf` and `nan` do not parse.

The commands:

```console
$ sea-vc uf-syntax.mlir --lower --fp-math=uf
uf.instances: lemma=g_le n=1
uf.axiom: g_le instances=1 check=none
uf.axiom: g_ge instances=1 check=none
assume.uf-axiom: lemmas=2 instances=2
assume.uf-function: funcs=1 calls=1 names=g
uf.axioms-consistency: consistent time=0.024
result: unsat
$ sea-vc uf-syntax.mlir --lower --fp-math=uf --uf-instantiate=none
fnval: fn=g arg=0,1 value=3 origin=model
uf-cex: confirmed path=same model-only=g
result: sat
$ sea-run uf-syntax.mlir --input=x=1,y=5,f=0,fn.g@1,5=7
status: lemma-violated
message: axiom violated: @g_le. Fix the axiom or drop it: ...
```

(Selected lines.) The first run is unsat and rests on the two axioms and on `g` being a function (`assume.*`). Without the trigger instance (`--uf-instantiate=none`), `r <= y` is unknown: the model's `g(0, 1) = 3` is a counterexample for that `g`, marked UF-dependent (`model-only=g`; no side is taken on which `g` is meant). sea-run takes `g`'s values from rows `fn.g@<a>,<b>=<v>` (or `--missing`, or the fuzzer) and checks the axioms on them: `g(1, 5) = 7` breaks `@g_le`. With a body for `g`, `sea-run --link=gdef.mlir --link-override-uf` checks the axioms on that body.

## Special values and known cases: a wrapper

Under `--fp-math=uf`, `exp`, `log`, `rsqrt` and the ops with `ulp n` are bare uninterpreted functions of the argument's bits: the solver knows neither the error bound nor the special values of [FpMath](../../design/FpMath.md), section 2.3 (`rsqrt(+0) = +inf`, `exp(-inf) = +0`, `log(+0) = -inf`, NaN in, NaN out). A `sea.uf` is the same: congruence only. When a proof needs the value at some inputs, wrap the op in a `sea.func` (a pure macro) whose body is the case split: the exact value at the known inputs, the op or the UF in the default case. The program calls the wrapper. sea-vc inlines it, so the known cases are exact terms and the rest stays uninterpreted; sea-run runs the same body. The encoding does not change.

`rsqrt-special.mlir` wraps a bounded rsqrt with the special values of IEEE 754 rSqrt (+0 to +inf, -0 to -inf, NaN and negative inputs to NaN, +inf to +0):

```mlir
module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
// rsqrt: the special values of IEEE 754 rSqrt exact, every other input
// the bounded op (an uninterpreted function under --fp-math=uf)
sea.func @rsqrt_s(%x: f32) -> f32 {
  %r = sea.fp.rsqrt to_nearest_even %x ulp 1 : f32
  %pinf = sea.const 0x7F800000 : f32
  %ninf = sea.const 0xFF800000 : f32
  %nan = sea.const 0x7FC00000 : f32
  %zero = sea.const 0.0 : f32
  %pz = sea.fp.class %x [pzero] : f32
  %nz = sea.fp.class %x [nzero] : f32
  %pi = sea.fp.class %x [pinf] : f32
  %bad = sea.fp.class %x [nan, ninf, nnormal, nsubnormal] : f32
  %s1 = sea.select %pi, %zero, %r : f32     // +inf -> +0
  %s2 = sea.select %bad, %nan, %s1 : f32    // NaN, x < 0 -> NaN
  %s3 = sea.select %nz, %ninf, %s2 : f32    // -0 -> -inf
  %s4 = sea.select %pz, %pinf, %s3 : f32    // +0 -> +inf
  sea.return %s4 : f32
}

// x = +0 -> rsqrt(x) = +inf, through the wrapper: unsat
sea.program @wrapped {
  %x = sea.nondet "x" [0] : f32
  %y = sea.call @rsqrt_s(%x) : (f32) -> f32
  %pz = sea.fp.class %x [pzero] : f32
  %inf = sea.fp.class %y [pinf] : f32
  %t = sea.const 1 : i1
  %npz = sea.xor %pz, %t : i1
  %ok = sea.or %npz, %inf : i1
  sea.assert %ok
  sea.halt
}

// the same claim of the bare op: the solver knows nothing of rsqrt(+0)
sea.program @bare {
  %x = sea.nondet "x" [0] : f32
  %y = sea.fp.rsqrt to_nearest_even %x ulp 1 : f32
  %pz = sea.fp.class %x [pzero] : f32
  %inf = sea.fp.class %y [pinf] : f32
  %t = sea.const 1 : i1
  %npz = sea.xor %pz, %t : i1
  %ok = sea.or %npz, %inf : i1
  sea.assert %ok
  sea.halt
}
}
```

```console
$ sea-vc rsqrt-special.mlir --lower --fp-math=uf --program=wrapped
result: unsat
$ sea-vc rsqrt-special.mlir --lower --fp-math=uf --program=bare
uf.value: rsqrt(0) = 8388607 real=2139095040 type=f32 ulp=1 steps=2130706433
uf-cex: unconfirmed diffs=1 status=halted
result: unknown
```

The bare op has a model with `rsqrt(+0)` finite; run B, with the declared semantics, does not fail, so the answer is unknown (status 10) and `uf.value:` names the value the op does not allow. The wrapper must agree with the op at the cases it fixes; a wrong case is a false fact. test/Docs/uf.test runs the wrapper in sea-run against the reference at each special input.

The same pattern gives an integer function its known cases. `mod-wrap.mlir` models `x mod n` as x for x < n, x - n for n <= x < 2n, and the uninterpreted `uf_mod(x, n)` otherwise:

```mlir
// x mod n, a function the module does not define
sea.func private @uf_mod(i32, i32) -> i32 attributes {sea.uf}

// x mod n: x for x < n, x - n for n <= x < 2n, uf_mod(x, n) otherwise
sea.func @mod_n(%x: i32, %n: i32) -> i32 {
  %d = sea.sub %x, %n : i32
  %lt1 = sea.icmp ult, %x, %n : i32
  %lt2 = sea.icmp ult, %d, %n : i32
  %u = sea.call @uf_mod(%x, %n) : (i32, i32) -> i32
  %s1 = sea.select %lt2, %d, %u : i32
  %s2 = sea.select %lt1, %x, %s1 : i32
  sea.return %s2 : i32
}

// for x < 2n the result is below n: unsat through the wrapper
sea.program @wrapped {
  %x = sea.nondet "x" [0] : i32
  %n = sea.nondet "n" [1] : i32
  %d = sea.sub %x, %n : i32
  %lt1 = sea.icmp ult, %x, %n : i32
  %lt2 = sea.icmp ult, %d, %n : i32
  %in = sea.or %lt1, %lt2 : i1
  sea.assume %in
  %r = sea.call @mod_n(%x, %n) : (i32, i32) -> i32
  %ok = sea.icmp ult, %r, %n : i32
  sea.assert %ok
  sea.halt
}

// the bare function: any value, a counterexample for the model's uf_mod
sea.program @bare {
  %x = sea.nondet "x" [0] : i32
  %n = sea.nondet "n" [1] : i32
  %d = sea.sub %x, %n : i32
  %lt1 = sea.icmp ult, %x, %n : i32
  %lt2 = sea.icmp ult, %d, %n : i32
  %in = sea.or %lt1, %lt2 : i1
  sea.assume %in
  %r = sea.call @uf_mod(%x, %n) : (i32, i32) -> i32
  %ok = sea.icmp ult, %r, %n : i32
  sea.assert %ok
  sea.halt
}
```

```console
$ sea-vc mod-wrap.mlir --lower --program=wrapped
result: unsat
$ sea-vc mod-wrap.mlir --lower --program=bare
fnval: fn=uf_mod arg=2147483667,1073741839 value=1073741839 origin=model
uf-cex: model model-only=uf_mod
result: sat
```

A wrapper and an axiom state the same kind of fact. The wrapper is a term: the solver needs no instance, and the fact holds at every call by construction. An axiom states a relation that is not a case split (`g(a, b) >= a`, monotonicity) and needs instances (`sea.apply` or `trigger`). Facts stronger than the declared semantics (a ulp bound is neither monotone nor an exact flush to +0 on underflow) are claims about the hardware or the client's function; check them with sea-run (`--fuzz`, or a body under `--link-override-uf`) before a proof rests on them.

## Commands

```text
  sea-vc p.mlir --lower --fp-math=uf   # exp, log, rsqrt and the ops with
                                       #   `ulp n` as uninterpreted functions
                                       #   (default refuse: vc.fp-op-unsupported)
  sea-vc p.mlir --lower --link=f.mlir --link-override-uf
                                       # f.mlir's definition replaces a sea.uf
                                       #   declaration of its name
```

User-declared uninterpreted functions (no option; [UninterpretedFunctions](../../design/UninterpretedFunctions.md), section 7): a body-less private `sea.func` with the unit attribute `sea.uf` (`sea.func private @f(i32, f32) -> i8 attributes {sea.uf}`: integer or float arguments, at least one, one result; symbol of letters, digits, `_ . $ -`, not starting with `sea.`) is a function the module does not define (an external operator, a function the client supplies). Each `sea.call` of it stays a call (sea-inline-calls keeps it) and is the application `fn.<symbol>(args)`, lowered as the math ops' under `--fp-math=uf`: one constant `ack.fn.<f>.<k>` per distinct argument tuple, `ack.fn.<f>.<k>.arg` (1-ary) or `.arg.<i>` (n-ary) per argument, a pair dropped when one component is decided apart (`vc.ackermann-uf:` per function). The answer rests on `assume.uf-function: funcs= calls= names=` (each declaration trusted to be a deterministic, total function of its argument bits). A `sat` is a counterexample for the model's function, marked UF-dependent (the tools take no side on which function is meant): replayed with the model's table (validated; status 2 keeps its meaning), `fnval: fn=<f> arg=<a>[,<b>...] value=<v> origin=model` per value used (sea-run `--input-file` replays from these lines), `uf-cex: model model-only=<f,...>`, `result: sat`, status 0 (no second run; with math ops under `--fp-math=uf` run B takes their declared values and the sea.uf values from the table, its `uf-cex:` line ending with `model-only=`). `--reach`: a target reached after a sea.uf value is `uf=model` (UF-dependent). sea-run runs a call with input rows `fn.<f>@<args>=<v>`, `--missing` or the fuzzer's values ([sea-run inputs](../sea-run/run.md)); `--link` refuses a definition of it (`link.uf-defined`) unless `--link-override-uf` (the body replaces the declaration, warning `link.uf-overridden`; an axiom over it is then a claim about the body, proved as a lemma: warning `link.uf-axiom-proved`, obligation `lemma.<A>`, resting in `assume.lemma-obligations`; `link.uf-axiom-mixed` when it also mentions an uninterpreted function; sea-run checks it on the body). Axioms over a sea.uf (`sea.lemma ... axiom`, manual applies and `trigger`) work as for exp, with no run B: the module has no implementation. Refused as for exp: `lemma.uf`, `vc.uf-arena`, `vc.uf-binder`; two functions whose fresh constants share a name: `vc.uf-name-clash`.

## Output lines

The lines of this area; what each means is in [Output formats and exit codes](../../reference/output-formats.md):

- [`vc.ackermann-uf`](../../reference/output-formats.md#lines-of-ackermann)
- [`vc.uf-model`, `uf-cex`, `uf.value`](../../reference/output-formats.md#text) (records `uf-cex`, `uf-cex-at`, `uf-value`); `uf.value:` ends with `floats=` / `real_floats=` (the float forms); an unconfirmed `uf-cex` comes with the warning `uf.cex-unconfirmed` (the model needs values the ops' declarations do not allow; axioms can rule them out); the instance counts `uf.instances:` (module), `uf.axiom:` and `assume.uf-axiom:` (program) carry `scope=`

## Options

The full descriptions; `sea-vc --help` (`--fp-math`) and `sea-vc --help-page=uf` (the others) show one entry each.

- `--fp-math=<value>`: the sea.fp math ops without an exact encoding in the VC: `sea.fp.exp`, `log`, `rsqrt`, and `sqrt` / `reciprocal` with a declared bound `ulp n` (without one they are exact, `fp.sqrt` / `fp.div`, no switch) ([FpMath](../../design/FpMath.md), [UninterpretedFunctions](../../design/UninterpretedFunctions.md))
    - `=refuse`: error `vc.fp-op-unsupported` (default)
    - `=uf`: an uninterpreted function of its argument's bits per (op, type, mode, n), bit-vector to bit-vector, with no bound and no special value encoded (state them with a wrapper, [above](#special-values-and-known-cases-a-wrapper), or axioms): `fn.sea.fp.<op>.<type>` without `ulp` (`fn.sea.fp.exp.f32`), `fn.sea.fp.<op>.<type>.<mode>.ulp<n>` with one (`fn.sea.fp.sqrt.f16.rtp.ulp1`; mode rne, rtn, rtp, rtz, rna). The Ackermann step lowers its applications eagerly whatever `--ackermannize` says and for every solver: one fresh constant `ack.<fn>.<k>` per distinct argument (equal linear forms share one) and one `ack.<fn>.<k>.arg` naming the argument, and `not(a_k = a_l) or u_k = u_l` for each pair the premise-free rules do not separate (numerals, offsets, residues, ites leaf by leaf, `--ack-decider`; no layout value, stride, ownership or ARM premise): no function reaches the solver's query (`vc.ackermann-uf:` per function; the validation queries of `--seam-check`, `--words-check` and `--narrow-check` go to z3 with native `fn.` applications, which is sound for them; warning `vc.uf-pairs-large` above `--uf-pairs-warn`). The rewriting (`--simplify`, `--seam`) takes an application for an atom. A `sat` is replayed twice: run A with the model's tables, validated as any replay (status 2 keeps its meaning); run B with the same inputs, not validated, each op taking the model's value where its declaration allows it (within its bound; without `ulp`, the reference) and the reference elsewhere: an execution of the declared semantics. Run B fails its assert: `uf-cex: confirmed path=same|diverged`, `result: sat`, status 0, the line ending ` table=<f,...>` when run B took values of bounded ops other than the reference (within their bounds): those values print before it as `fnval:` lines (`origin=model`), which sea-run `--input-file` replays, and the answer is marked as depending on those tables, no side taken (the cut check and the `--split-asserts` / `--check-inb` parts mark it `uf=model`, as `--reach` a target run B reaches after such a value); else `uf.value:` lines (the values the declaration does not allow, with `ulp=` / `steps=` for a bounded op) and `uf-cex: unconfirmed`, `result: unknown`, status 10. A premise assert is judged on run B (status 4). Under `--reach` an unreachable answer holds for every function that agrees with the reference at the constant arguments the lowering folds (ops without `ulp`; bounded ops never fold) (vacuity checks stand); a reachable one carries `uf=real` (run B reaches it too) or `uf=model` (only for the model's tables). The cut check of `--unroll-check-cuts` (without `--reach`) is a safety job: a cut reached only under the model's tables is its status 10. Refused: an application under a binder (`vc.uf-binder`), `--terms` / `--rewrite-log` / `--solver=arena` (`vc.uf-arena`), a lemma over an abstracted op (`lemma.uf`). Axioms (`sea.lemma @A axiom`, no body; [Lemmas](../../design/Lemmas.md#axioms)): an application asserts its requires R(t) (the call site's obligation) and is the instance `R(t) & G(t) -> E(t)`, G its guard `when` (true when absent), a local assume at the application, guarded by its block as any assume (program axioms are never global VC facts); the answer rests on them (`assume.uf-axiom: lemmas= instances=`, `uf.axiom: <A> instances= check=none`); run B finding an instance false is error `uf.axiom-violated`, status 4. `--split-asserts` and `--check-inb` pass it to their parts
- `--uf-axioms-consistency`: With `--fp-math=uf` or `sea.uf` calls, after an unsat whose query has axiom instances: the query's facts without the negated property, on the program's own branch (the lemma obligation branches, which have no instance, left out), solved once more (and, if unsat, once more without the instances): `uf.axioms-consistency: consistent|vacuous-with-axioms|vacuous|unknown|skipped`; `vacuous-with-axioms` (unsat with the instances, sat without: every execution falsifies an instance on its path, the axioms contradict each other or the program's facts) is warning `uf.axioms-vacuous`; the unsat stands, as a vacuity finding (it holds for every function satisfying the axioms and says nothing of the property). Default on; `=false` skips it ([UninterpretedFunctions](../../design/UninterpretedFunctions.md#as-implemented-axioms))
- `--uf-instantiate=unary|none`: The instances of the axioms marked `trigger` (`sea.lemma @A axiom trigger`; its requires / when / ensures apply one uninterpreted function to the axiom's arguments in order, the trigger; its requires must be constant true, else error `lemma.trigger-requires`: a triggered instance asserts nothing, so a precondition goes in `when`). `unary` (default): before the lowering of lemmas, after the inlining of macros, a `sea.apply @A(args)` right after each application of the trigger function in a program (`sea-instantiate-axioms`), one round (the instances' own applications get none); `uf.instances: lemma=<A> n=<n>` per trigger axiom; the instances are then lowered, unrolled and replayed as manual ones. An application in a `sea.loop` body (`uf-instantiate.region`) is refused. `none`: manual instances only, warning `uf.trigger-unused`. Axioms without `trigger` are never instantiated by it ([UninterpretedFunctions](../../design/UninterpretedFunctions.md#as-implemented-triggers)) (hidden)
- `--uf-instances-warn=<n>`: Warn `uf.instances-large` when the triggered instances exceed `n` in all; 0 never; default 1000, an untuned tripwire
- `--uf-instance-size-warn=<n>`: Warn `uf.instance-size-large` for a triggered axiom whose requires / when / ensures have more than `n` ops (each instance copies them); 0 never; default 64, an untuned tripwire (hidden)
- `--uf-pairs-warn=<n>`: With `--fp-math=uf` or `sea.uf` calls: warn `vc.uf-pairs-large` when the functional-consistency constraints of the uninterpreted functions exceed `n`; default 10000, an untuned tripwire
- `--link-override-uf`: With `--link`: a definition replaces a `sea.uf` declaration of its name (same signature; the attribute dropped, warning `link.uf-overridden`), so the function is its body; without it such a definition is `link.uf-defined` ([UninterpretedFunctions](../../design/UninterpretedFunctions.md), section 7). Default off
