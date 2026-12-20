# Arena term format

The certificate of an arena rewrite (docs/design/Arena.md) claims that two
files are equivalent: the input file, written when the arena imports a
query, and the output file, written when the rewrite ends. Both are in the
term format below. A checker reads both files and the log and checks the
claim: the Python reference checker `utils/arena-check.py`, or the Lean
checker (sea-arena-lean); `utils/arena-certify.py` runs either or both
(Arena.md, "Checkers"). How the files relate to a solver query is
outside the certificate: SMT-LIB to the format and the format to SMT-LIB are
untrusted converters.

The format is our own. It is not SMT-LIB and not BTOR2, and it does not
depend on either. A converter to BTOR2 can be written later. A Lean
checker is planned with its own term language that mirrors this format
operator by operator, so every operator has a fixed meaning stated here.

Status: versions 1 and 2 (the arrays layer). The writer is
`include/sea/Expr/Arena/TermFormat.hh`
(`lib/Expr/ArenaTerms.cpp`); the checker's reader is `read_terms` in
`utils/arena-check.py`. The C++ converters to and from Expr are
`include/sea/Expr/Arena/TermsIO.hh` (`lib/Expr/ArenaTermsIO.cpp`; the
reader takes the Boolean / bit-vector layer only), used by `sea-vc --terms`
and `sea-terms` ("Tools").

## Example

The query

```
(declare-const c Bool)
(declare-const x (_ BitVec 8))
(declare-const y (_ BitVec 8))
(declare-const m (Array (_ BitVec 8) (_ BitVec 8)))
(assert (= (ite c (bvadd x #x04) y) (bvadd x #x08)))
(assert (bvult (select m (bvadd x #xff #x01)) ((_ extract 7 0) ((_ zero_extend 8) y))))
```

is, as imported by the arena (`sea-rewrite-bench --to-terms`):

```
sea-terms 1
0 atom bool "c"
1 atom bv8 "x"
2 num bv8 4
3 bvadd bv8 1 2
4 atom bv8 "y"
5 ite bv8 0 3 4
6 num bv8 8
7 bvadd bv8 1 6
8 = bool 5 7
9 atom other "m"
10 num bv8 255
11 num bv8 1
12 bvadd bv8 1 10 11
13 app bv8 "select" 9 12
14 zero_extend bv16 4
15 extract bv8 7 0 14
16 bvult bool 13 15
17 and bool 8 16
assert 17
```

With `--arena-policy=dag`, the arena rewrites `x + 255 + 1` to `x`, and
pushes the equation into the ite: `x + 4 = x + 8` is false. The output file
is:

```
sea-terms 1
0 atom bool "c"
18 false bool
1 atom bv8 "x"
6 num bv8 8
7 bvadd bv8 1 6
4 atom bv8 "y"
21 = bool 7 4
20 ite bool 0 18 21
9 atom other "m"
13 app bv8 "select" 9 1
14 zero_extend bv16 4
15 extract bv8 7 0 14
16 bvult bool 13 15
17 and bool 20 16
assert 17
```

Node ids are the arena's, so the log can name the input's nodes without
defining them again (below, "The certificate").

## Lexical structure

- A file is ASCII text. Lines end with a line feed.
- A line is a sequence of tokens separated by blanks (spaces or tabs):
  after a token comes a blank or the end of the line, so a quoted name
  never touches a word or another quoted name (`"a"b` is not a line of the
  format). Leading and trailing blanks are ignored.
- A token is a word or a quoted name. A word is a run of printable
  characters other than the double quote. A quoted name is `"`, then
  characters, then `"`: a printable character other than `"` and `\`
  stands for itself, `\"` for `"`, `\\` for `\`, and `\xHH` (two
  lower-case hex digits) for the byte HH. A name is a byte string. The
  writer escapes every byte outside 0x20-0x7e.
- A word that starts with `;` begins a comment that runs to the end of the
  line. Empty lines and comment lines are ignored.
- A natural number is written in decimal without leading zeros (`0` is a
  number).

## Lines

The first line that is not empty or a comment is the header: `sea-terms
<version>`, in version 2 followed by the file's layers (section
"Versions and layers"). This document defines versions 1 and 2 and the
layers `bv` and `arrays`.

Every other line is a node line or an assert line:

```
<id> <op> <sort> <parameters> <arguments>
assert <id>
```

- `<id>` is a natural number. Each id is defined by one node line. A node
  line names as arguments only ids defined by earlier lines. Ids need not
  be dense or increasing.
- `<sort>` is the node's sort, always written.
- The parameters are those of the operator (table below); their number is
  fixed by the operator.
- The arguments are ids, to the end of the line. Their number is the
  operator's arity, within the bounds of the table.
- `assert <id>` names a node of sort `bool`, defined by an earlier line,
  as an asserted root. The roots are ordered. A file may have any number of them.

There is no `let`, no `define-fun`, no declaration, no quantifier, no
named term and no other command. A variable is its `atom` line: two atom
lines with one name and one sort are the same variable.

## Sorts

| sort | values |
|---|---|
| `bool` | true and false |
| `bv<w>`, w >= 1, decimal without leading zeros | the naturals below 2^w |
| `other` | an uninterpreted set U (nonempty) |

`other` stands for every sort that is not Bool or a bit-vector sort:
arrays and whatever else the foreign layer meets. It is one sort, not one
per foreign sort ("The foreign layer").

## Operators and their meaning

Every operator has the meaning SMT-LIB 2.7 gives it in the theories of
Booleans and fixed-size bit-vectors, with the arities below. Bit-vector
division is total as SMT-LIB defines it. Every argument and the result have
the sorts in the table; a file with another sort is not a file of the format.

n-ary operators take their arguments in order: `and`, `or`, `bvand`, `bvor`,
`bvxor`, `bvadd` and `bvmul` with one argument are that argument and with
more are the left fold of the binary operator. `xor` is the parity of its
arguments. `concat` with more than two arguments is the left fold, the
first argument most significant.

Boolean (s is any sort):

| op | parameters | arguments | result | meaning |
|---|---|---|---|---|
| `true`, `false` | | none | bool | the constants |
| `not` | | bool | bool | negation |
| `and`, `or`, `xor` | | bool, 1 or more | bool | conjunction, disjunction, parity |
| `=>` | | bool, bool | bool | implication |
| `iff` | | bool, bool | bool | equality of Booleans |
| `ite` | | bool, s, s | s | if-then-else |
| `=` | | s, s | bool | equality |
| `distinct` | | s, s | bool | not equal |

Bit-vectors (all arguments and the result of width w unless stated):

| op | parameters | arguments | result | meaning |
|---|---|---|---|---|
| `num` | value v, 0 <= v < 2^w | none | bv<w> | the numeral v |
| `bvnot`, `bvneg` | | 1 | bv<w> | complement, negation mod 2^w |
| `bvadd`, `bvmul` | | 1 or more | bv<w> | sum, product mod 2^w |
| `bvand`, `bvor`, `bvxor` | | 1 or more | bv<w> | bitwise |
| `bvsub` | | 2 | bv<w> | difference mod 2^w |
| `bvudiv` | | 2 | bv<w> | unsigned quotient; x / 0 = 2^w - 1 |
| `bvurem` | | 2 | bv<w> | unsigned remainder; x rem 0 = x |
| `bvsdiv`, `bvsrem`, `bvsmod` | | 2 | bv<w> | SMT-LIB's definitions through bvudiv / bvurem and the signs |
| `bvshl`, `bvlshr` | | 2 | bv<w> | shift by the second argument read unsigned; by w or more: 0 |
| `bvashr` | | 2 | bv<w> | arithmetic shift; by w or more: every bit the sign |
| `concat` | | 1 or more, any widths | bv<sum of widths> | the first argument most significant |
| `extract` | hi lo, lo <= hi < w | 1 of width w | bv<hi - lo + 1> | bits hi down to lo |
| `zero_extend`, `sign_extend` | | 1 of width w | bv<t>, t >= w | the argument extended to the width of the node's sort |
| `bvult` `bvule` `bvugt` `bvuge` | | 2 | bool | unsigned comparisons |
| `bvslt` `bvsle` `bvsgt` `bvsge` | | 2 | bool | signed comparisons (two's complement) |

The extensions have no parameter: the sort of the node is the target
width (SMT-LIB's k is t - w). A separate parameter would be a second
spelling of the same number to cross-check.

A numeral has one spelling: its value below 2^w. The arena keeps numerals
as Expr wrote them (`-1` and `255` of bv8 are different nodes there, Arena.md
"Data layout"); the writer reduces them.

`iff` and `=` on Booleans mean the same, and so do `distinct` and `not (=
...)`. They stay separate operators because the arena keeps them apart.
The format does not identify them: a file with `iff` is not the same term
as one with `=`.

### The foreign layer

Two operators carry what the arena does not interpret:

| op | parameters | arguments | result | meaning |
|---|---|---|---|---|
| `atom` | name | none | any sort | the variable (name, sort) |
| `app` | name | 1 or more, any sorts | any sort | the function `name` applied |

- An `atom` is a free symbol. Its identity is its name and its sort. A
  constant of a foreign sort or of any other sort is an `atom`: an `app`
  with no argument is a format error (`terms.format`), since the symbol of
  that name and sort is the atom. The writer emits `atom` for it.
- An `app` applies an uninterpreted function. A function symbol is the
  triple (name, argument sorts, result sort): the result sort is the
  node's sort. Two `app`s of one name and one list of argument sorts and
  two result sorts apply two functions (the two selects of two arrays of
  one index width and two element widths, both arrays of sort `other`).
- `select`, `store`, the constant array (`app other "const-array" a v`, a
  the atom `bv(N)` of sort `other` naming its domain, as Expr writes
  it) and any other operator that is not in the tables above are `app`s.
  Their names are the names Expr gives them.

The format gives them no meaning beyond this. A checker may use only
congruence on them: equal function symbols applied to equal arguments are
equal. Every claim that holds for every interpretation of the atoms, the
functions and the set U holds in particular for arrays read and written as
SMT-LIB defines them. That is why an uninterpreted layer is sound for a
query with arrays: it loses only completeness (a rewrite that needs the
array axioms cannot be checked).

One sort `other` for all foreign sorts is sound for the same reason: a
query in which values of several foreign sorts appear is interpreted in U =
the disjoint union of their domains, and every typed function of the query
is a function symbol of the format, extended arbitrarily outside its
domain. This needs one condition of the converter: each typed function
of the query maps to its own function symbol (name, argument sorts,
result sort), or the typed functions that share a symbol have disjoint
domains (then the symbol's function is the union of theirs). Two typed
functions with overlapping domains and one symbol (two declarations `f`
of sorts bv8 -> A and bv8 -> B, A and B both `other`) would be one
function of the format, and the claim would be about another query. The
same holds for atoms: two Expr constants of one name and two foreign
sorts are one atom of the format. Sort atoms are atoms too: the domain
argument of a constant array is an atom named by its printed sort, such
as `bv(64)`, so a free constant of the query with that name would be the
same atom. The converter does not check for any of these (see
"Converters").

## Semantics

An interpretation I gives:

- a nonempty set U for `other`;
- a value of each sort for each (name, sort) of an atom;
- for each function symbol (name, argument sorts, result sort r), a
  total function from the argument sorts' values to r's values.

A node line denotes, under I, the operator's meaning applied to the
values of its arguments (the tables), or I's value for an atom and I's
function for an `app`. A file denotes the conjunction of its asserted
roots, true when it has none.

Two files are equivalent when they denote the same truth value under every
interpretation. That is the claim of a certificate. For a query that comes
from SMT-LIB, the interpretations of SMT-LIB that satisfy it are among
them, as long as the converter maps the query's symbols one to one.

Terms are equal when they are the same tree: the same operator, sort,
parameters and arguments, recursively. Ids and sharing do not matter.

## Choices

### Plain tokens, not JSON lines

The log is JSON lines. The term files are plain tokens, one node per line,
as in BTOR2, because:

- a node line is short and readable without tools (`7 bvadd bv8 1 6`);
- a Lean parser of it is a split of a line into words plus the quoted name,
  where JSON needs a JSON parser with escapes, numbers and nested values;
- the only text that needs quoting is a name, and one rule (`\"`, `\\`,
  `\xHH`) covers every byte;
- the file is well under half the size of the log's d steps for the same
  nodes (on the largest dump of the corpus sample, the input file is 38% of
  them), so a log that refers to its input shrinks by most of its d steps.

JSON's advantage is that the same library reads the log and the files.
The log's d steps are the same records, so the checker maps a node line to
a d step and uses the same checks for both.

### Explicit sorts everywhere

Every node line carries its sort, also where the operator and the
arguments determine it. A reader then checks each line against the table
on its own, and a reader of one line needs no other. The arena does not
know the sort of every foreign node (Arena.md, "Import and export"); the
writer asks the bridge's type checker for each unknown one
(`ExprBridge::peekSort`, which does not record the answer, so writing the
files does not change the rewrite). A node whose sort the type checker does
not know stops the writer with an error naming the node.

### No canonical form

The format defines one spelling per numeral and nothing else: no
flattening of n-ary operators, no argument order, no conjunction of
roots. The binding (below) compares the trees as written. The arena writes
both files from its own structure, so there is nothing to model, unlike
the removed SMT-LIB binding, which modelled z3's printer (Arena.md, "The
SMT-LIB binding (removed)").

## Versions and layers

A layer is a set of operators, and possibly sorts, with their table rows and
meanings. The core layer `bv` is the Boolean and bit-vector operators, the
sorts `bool`, `bv<w>` and `other`, and the foreign layer.

- Version 1 (`sea-terms 1`) is the core alone. Its header has no layer
  list.
- Version 2 lists the file's layers after the version, `bv` among them:
  `sea-terms 2 bv ptr-erasure arrays`. The layers are `bv`, `ptr-erasure`
  and `arrays`, in this order. A writer uses version 2 only when its log
  declares a layer beyond `bv` or the file has a node of one; a file of the
  core alone stays version 1, byte for byte.

The layer `ptr-erasure` has no sorts of its own: its operators (`ptr-index`,
`ptr-index-nusw`, `ptr-index-nuw`, `offset`, `ptr-diff`, `ptr-eq`,
`overlap`, `addr`, `ptr-to-int`, `ptr-from-int`, `ptr-to-bits`,
`ptr-from-bits`, `ptr-segment`) are `app` nodes, and their meaning is their
erasure, defined in RewriteLog.md, "Pointers". A term file with an `app` of one of
these names lists the layer; the checker refuses one that does not
(`terms.layer`). Under the layer these names are reserved: a node named as
one of them (except `ptr-segment`) with the wrong number or sorts of
arguments, an argument of sort `other` that is not an integer atom, or an
overlap width below 1 is malformed and is `d.sort`, in a log's `d` step and
in a term file.

A reader rejects a version it does not read, a layer it does not support
(`terms.layer`), a layer named twice, a version 2 header without `bv`, a
sort or operator of a layer the header does not name, and an operator it
does not know. A reader of version 1 alone (the Lean readers) rejects every
version 2 file.

A new layer adds operator names and, if needed, sort words, each with its
table row and its meaning in this document, and never changes the meaning
of an existing operator or sort. A layer is optional: a reader may
implement a subset and reject the rest. A change of the core increments
the version.

The arena log (Arena.md, "Log format"; RewriteLog.md, "Header") follows the
same scheme: `{"t":"arena","version":1}` is the core, version 2 has
`"layers":["bv",...]`. A term file's layers are among its log's layers; the writers list all of
them (RewriteLog.md, "Header"). The writers of ArenaCompare.cpp and
`sea-rewrite-bench --to-terms` see only lowered queries and write
`sea-terms 1`.

### The arrays layer

Layer name `arrays` (header `sea-terms 2 bv arrays`). Sorts `array<bvI,bvE>` (I, E > 0: arrays of
bit-vectors indexed by bit-vectors). Operators, with the SMT-LIB array
theory's meaning:

| line | sort | meaning |
|---|---|---|
| `id select bvE a i` | the element sort | `(select a i)`; `a` of sort `array<bvI,bvE>`, `i` of `bvI` |
| `id store array<bvI,bvE> a i v` | `a`'s sort | `(store a i v)`; `v` of `bvE` |
| `id const-array array<bvI,bvE> v` | | `((as const (Array (_ BitVec I) (_ BitVec E))) v)`; the sort carries the index |

`atom`, `ite` and `=` take arrays as they take any sort. Other arrays
(of pointers, of arrays, of `other`) stay in the foreign layer, as do
every array operator in a file without the layer: `app "select"` there
is an uninterpreted function. `sea-vc --terms --terms-arrays` writes the
layer, `--rewrite-log-arrays` writes logs with it (RewriteLog.md,
"Arrays"); arena-check.py and sea-terms read it.

## The certificate

The log stays JSON lines (Arena.md, "Log format"). With the term files the
checker's claim is: the input file is equivalent to the output file.

The binding by the format (`arena-check.py <log> --input <in.terms> --output
<out.terms>`) is the checker's only binding: it reads no SMT-LIB, and a
file without the header is a usage error (status 2).

- the input file's roots are, in order and as trees, the d structure of
  the roots of the log's `q.in`;
- the output file's roots are, in order and as trees, the current
  structure of the roots of `q.out` (the structure after the patches the
  checker derives);
- each input root is in its output root's class (the `q` check).

Each e step is checked by its rule class (Arena.md, "Rule classes":
`cong`, `eval`, `ac(op)`, `lin`, `slice`, `bool`, `subst`, `cmp`). Every
class decides a plain equality of its sides, so the claim adds no assumption
(the premises of rule programs and labels trusted by `--allow-unchecked` aside).

Root lists of different lengths, a different tree at any position, a
changed operator, sort, width, parameter, name or argument all fail
`q.bind-in` or `q.bind-out`, which names the first node pair that differs.
A file that breaks the format fails `terms.format` (syntax, header,
sorts of the line, numerals out of range) or a `d.*` kind (ids, arity, the
operator's sort rules, `other` being a sort like the others: the checks of
a log's d step).

The tree comparison includes every node's sort, the result sort of an
`app` too. The log's own d steps may leave the sort of a foreign node or
an atom unknown (`?`); the files fix it before the checker uses it. The
checker reads both files before the log, and for each d step of a foreign
node or an atom:

- if the node, with its arguments, is a tree of the files, its sort is the
  files' sort of that tree: `?` becomes that sort and another sort is
  `d.sort`; a tree that the files give two sorts leaves `?` unfixed;
- otherwise, for a foreign node, its sort is the result sort of its
  function symbol in the files when the files have exactly one for its
  name and argument sorts (`?` becomes it; a sort that is not among the
  files' is `d.sort`);
- a `?` that neither fixes is `d.sort`.

Every node of the log then has a known sort, and the d checks are the
whole sort rules. A rule class reads the sort of a node or of its class,
which is the node's sort as a term over the files' function symbols (and
any new symbol of a known sort the log introduces). Congruence and the
tree comparison identify an `app` only with an `app` of the same symbol,
since both include the result sort. (The removed SMT-LIB binding left the
log's `?` unknown, and accepted logs that gave a foreign node a sort the
query does not: Arena.md, "The SMT-LIB binding (removed)".)

### The input by reference

The log can refer to the input file instead of defining the input again
(`sea-rewrite-bench --arena-log=<p> --arena-log-input-ref`). The log
header then names the file and its hash:

```
{"t":"arena","version":1,"rules":"fnv1a64:...","input":"ex.in.terms","input-hash":"sha256:0c6a..."}
```

The log has no d step of the input. The checker reads the file given as
`--input`, checks its SHA-256 against `input-hash` (`log.input-hash`
otherwise: a changed file is rejected before any step), and reads its node
lines as the log's first d steps. The name in the header is for the
reader of the log; the hash is what binds.

The binding of the input is then by ids: the file's lines are the log's
first d steps, so the root node of the log's i-th input root is the file's
i-th root id, and `q.in[i]` must be that id (`q.bind-in` otherwise, even
when another node has the same tree). For an input defined inline in the
log the binding compares trees.

### Trust base

The binding is part of the checker's trust base (Arena.md, "Trust base"):
`read_terms` (the reader: tokens, header, lines, sorts, numerals),
`is_terms`, `load_terms`, `tree_key` and `term_ids` (interning trees),
`Trees` (the files' trees and the sorts they fix, `Checker.do_d` calls
it), `bind_terms` (the comparison and its report) and `check_input_hash`:
273 lines of Python, 216 of them code (the rest comments and docstrings);
with `read_term_file` and `check`, which load the files and run the log
(95 lines, 82 code), about 370 lines, about 300 code. A node line becomes
a d step, so the checks of a node are those of the log's d steps
(`Checker.do_d`, `check_sort`), shared with the log. The checker has no
other binding: the SMT-LIB reader and canonical form (about 470 lines)
were removed, and `arena-check.py` is about 2800 lines in all.

## Converters

The converters are not trusted. A wrong converter makes the certificate
speak about another query; it cannot make the checker accept a wrong
rewrite of the files it reads.

- Expr to the format: the arena's import (`ExprBridge`) and the writer.
  `sea-rewrite-bench --arena --arena-log=<p>` writes `<p>.in.terms` after
  the import and `<p>.out.terms` at the end (`--arena-dumps`, default
  `terms`); `sea-vc --x-arena-compare --x-arena-log=<p>` does the same on
  the VC (`--x-arena-dumps`).
- SMT-LIB to the format: `sea-rewrite-bench <file.smt2> --to-terms=<out>`:
  z3 parses the file, Expr imports it, the arena imports Expr, the writer
  writes it. No rewrite.
  `sea-terms <file.smt2> --out-terms=<out>` is the same converter. The
  SMT-LIB operators Expr has no operator for (distinct of more than two
  arguments, bvcomp, the rotations, repeat, bvnand / bvnor / bvxnor,
  bvredor / bvredand) are written with the format's operators, and any
  other is the error `smt.unsupported` (QfbvDriver.md, "SMT-LIB
  coverage").
- The VC to the format: `sea-vc --terms`, the query `--smt2` prints
  ("Tools").
- The format to Expr: `readTerms` (TermsIO.hh), the Boolean / bit-vector
  layer; `sea-terms` then writes SMT-LIB through z3's printer or gives
  Expr to a solver. `--arena-dumps=terms,smt2` (and `--x-arena-dumps`)
  also writes the input and output as z3 prints them. The checker reads
  none of these; they relate to the term files only through Expr.

What the converters do not preserve:

- Expr operators that are not in the tables become `app` by their name
  (`Operator::name`). Two Expr operators of one name, argument sorts and
  result sort are one function (the condition in "The foreign layer").
- Two Expr constants of one name and two foreign sorts are one atom
  (`other`).
- An atom's name is the constant's name, or the printed leaf for another
  leaf, as in the log.

## Tools

`sea-vc --terms` prints the query that `--smt2` prints, at the same point
(after the solver boundary, `SeaOpSem::solverTerm`, and every lowering of
the query), as a term file, and exits as `--smt2` does: stdout is the
file, the statistics go to stderr (with `--format=jsonl`, one record of
kind `terms`). The atoms are the VC's constants under their SMT-LIB names
(`nd.0_0`, `^bb2_0`), so a model of the file names the VC's symbols. Two
differences from `--smt2`:

- z3's predicates that the format has no row for, mul overflow
  (`bvumul_noovfl`, `bvsmul_noovfl`, `bvsmul_noudfl`) and `bvredor` /
  `bvredand`, are written in the exact portable form of
  `--smt2-dialect=portable` (`Smt2Dialect.hh`); each one is named on stderr
  as `terms.expanded: <name>`. This is a decision, not a gap: the format
  gets no rows for them.
- The query must be pure bit-vector / Boolean: a node that would be an
  `app` or of sort `other` stops the run with the error
  `vc.terms-not-bv`, which lists them (`select (app) x2; store (app)
  x1; ...`). Queries with arrays are not pure: memory without `--seam`
  (the array encoding), a read that `--seam` leaves to an array (a
  `select` of a constant array also counts), `--mem=lambda` when lambdas or
  arrays remain, and uninterpreted functions. `--smt2` prints such a
  query.

`sea-terms` (`tools/sea-terms`, installed: docs/Release.md, "Certified
workflow") is the
driver around the format: it reads a term file (the C++ reader, the
Boolean / bit-vector layer) or SMT-LIB (z3's parser), optionally rewrites
it in the arena (`--rewrite=port|dag`, with `--arena-log=<p>` for the
certificate; `--certify[=auto|lean|python|both]` checks it right away
through `sea-arena-certify` next to it (an install) or
`utils/arena-certify.py` (a build directory) and prints `certify: <verdict>
checker=<c>`, a rejection is the error `terms.certify`), and writes it
(`--out-terms`, `--out-smt2` with `--smt2-dialect`) or solves it
(`--solve=z3|yices|bitwuzla`, `--rlimit` for z3, `--timeout`, `--model`).
`sea-terms --agent` lists the flags, the output lines and the model file.
`sea-terms --arrays-stage=<p>` is stage 1 of `sea-qfabv` instead: the Expr rewriter
and the Ackermann reduction of bit-vector arrays with the rewrite log of
the layer arrays, no arena rewrite (QfbvDriver.md, "QF_ABV").
When one output file is `-` (stdout), the `key: value` lines go to stderr,
so `sea-terms q.terms --out-smt2=- | z3 -in` works.

`--out-terms` writes a fresh import of the query: ids 0, 1, ... in the
writer's post order. A file written so, read and written again, is
byte-identical; a file with ids in another order or with two lines of
one tree is not (the reader makes one Expr per tree), but it is the same
term. The reader refuses `app` and `other` (`terms.not-bv`): a foreign
operator is only a name in the format, and the reader does not guess an
Expr operator for it. A rewrite runs on the conjunction of the file's
roots, one root, as `runArena` takes it.

The reader changes two shapes that the format admits and the solver
backends do not take: an `and`, `or`, `xor`, `bvadd`, `bvmul`, `bvand`,
`bvor`, `bvxor` or `concat` of one argument is that argument, and an
`xor` of more than two arguments is the left fold of binary `xor` (its
parity). Such a file, read and written again, is the same term but not
the same text.

Limitation of the reader: an atom name has one sort per file. A file with
`atom bool "x"` and `atom bv8 "x"` (two atoms in the format, as the
checker reads it) is refused with `terms.format` ("atom 'x' with two
sorts"): Expr names a constant by its name, and two constants of one name
would print alike in SMT-LIB. `sea-vc --terms` never writes such a file.
