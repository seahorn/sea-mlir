# Formal semantics (sea-bed)

sea-bed is a formalization of the `sea` dialect in Lean. Its
[manual](https://seahorn.github.io/sea-bed/) explains the semantics of
the dialect without the C++ of `sea-run`; its chapter on
[the sea dialect](https://seahorn.github.io/sea-bed/#sea-dialect) is the
place to start. The sources are at
[seahorn/sea-bed](https://github.com/seahorn/sea-bed).

## What it contains

- **A shallow embedding.** A sea program is readable `do` code in a
  small Lean monad with nondeterminism, `assume`, `assert` and memory.
  It runs, and Lean can generate its verification conditions.
- **A deep embedding.** Imported sea programs as a Lean datatype, with a
  denotation into the shallow embedding.
- **A passive form.** In each block every op is first a total value,
  then the block's checks decide how it ends; it is proved to have the
  program's outcome.
- **A certifying compiler** from deep to shallow programs: it produces a
  shallow term and a kernel-checked proof that the term is the program's
  outcome.
- **A conformance corpus** that runs programs in sea-bed and in `sea-run`
  and checks that they agree.

It covers the core of the dialect: scalars, pointers, a byte-addressed
memory, control flow; see the
[chapter's scope](https://seahorn.github.io/sea-bed/#sea-dialect-scope)
for the exact list.

## Why read it

[The sea dialect](dialect.md) states each operation's semantics in prose,
and `sea-run` implements them in C++. In sea-bed each operation's meaning
is a few lines of Lean, and the undefined behavior and the outcomes of a
run (an assertion failure, a blocked assumption, a memory-safety error)
are spelled out. The chapter on the dialect has:

- [an op-by-op map](https://seahorn.github.io/sea-bed/#sea-dialect-map)
  from the operations of this reference to their Lean definitions;
- [undefined behavior and outcomes](https://seahorn.github.io/sea-bed/#sea-dialect-ub):
  how a run ends, and why;
- [Lean versus sea-run](https://seahorn.github.io/sea-bed/#sea-dialect-contrast):
  the Lean definitions next to the C++ of `sea-run`;
- [conformance](https://seahorn.github.io/sea-bed/#sea-dialect-conformance):
  how agreement with `sea-run` is checked.

`sea-run` remains the reference semantics; sea-bed is checked against
it.
