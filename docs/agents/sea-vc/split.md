# sea-vc: Case splitting

The details behind the `sea-vc --help` category `split` and the workflow topics of `sea-vc --agent`, which point here. Sections: the reference text of the area, its commands with their notes, its output lines and jsonl records, and every option of the category with its full description (`--help` shows one line each). [sea-vc reference](index.md) lists the pages.

## Reference

<a id="split"></a>SPLIT (--split=\<sel,...\>, --split-leaves=\<sel,...\>, --split-auto, --split-candidates; docs/design/Split.md): Shannon cofactoring of the VC, as experiment and debugging infrastructure (which case of a timeout is hard). A target is fixed when the encoding defines it, before SeaM rewrites its uses; each part is VC\[t := value\] /\\ condition, answered by the usual run (lowering once; encoding, SeaM, Ackermann, solver, replay per part). --split: an i1 value (2 parts: 1, 0) or a block guard (true, false). --split-leaves: an address or an integer (iN, N \> 1) whose term is an ite tree (an address: or ptr-from-bits of one): one part per distinct leaf, condition = the disjunction of its path conditions (a path-merged column index: one part per column). Selectors: the VC name (%x, nd.\<site\>, ^bb3; names of the lowered program as --print-lowered=\<file\> writes it; sea-opt numbers values differently) or @\<file\>:\<line\>\[:\<col\>\] (the one op result or block argument of the kind with a file position, its own or an inlined call site, on that line (and column), by kind preference: --split-leaves takes address op results, else address block arguments, else integer op results, else integer block arguments; --split takes i1 op results, else i1 block arguments; only the first non-empty class may be ambiguous; an ambiguous one lists every match: name, op, type, col=; one that finds nothing lists the results of other types on the line and the nearest lines with results of the kind). Several targets nest (one level per target, in encoding order, under the cases before it; enumerated depth-first, one run per part; a part whose levels differ from its plan is vc.split-unstable). --split-auto (--seam): a solverless pick run ranks the ite-valued addresses by the open alias questions (IS\_OVERLAP of the normalized query) whose pointers contain the address's term or one of its leaves without an object (ties: more leaves first; a heuristic: one unknown leaf behind several ites counts for each), prints the top 5 as split.candidate lines, splits on the leaves of the first with \>= 2 leaves (none: warning vc.split-auto-none, one unsplit part). --split-check (default on): per level, z3 (rlimit --split-check-rlimit) proves the case conditions exhaustive and the chosen case exact (condition =\> term = value, on the solver's terms: pointers by address (pointer identity holds by construction and is checked structurally)); failed: exit 5, vc.split-check-failed; unknown: warning vc.split-check-unknown. --split-max-parts (64, untuned): more parts is an error (vc.split-max-parts), no verdict; raise it for nested levels or wide leaf sets (each part is one encoding and one solver run). --split-max-paths (1024): paths of an ite tree. --split-stop-on-sat. --split-smt2=\<prefix\>: \<prefix\>.part\<N\>.smt2 per part (with --vcgen-only: nothing solved). Not with --smt2, --reach, --mem=lambda. Under --seam a split turns on --seam-stats (the per-part counters). A level with one case (warning vc.split-trivial), a target the encoding never meets (vc.split-unmet). Lines: every part prints its usual output between

```text
  split.part-start: <N>
  split.check: level=<i> target=<name> cases=<n> exhaustive=ok|failed|unknown exact=...
  split.smt2: <path>
  split.part-result: sat|unsat|unknown|none   (a part's answer; no result: line)
  split.part: <N> choice=<name>=<case>#<k>/<n>[,...] result=... vc-time=
    solve-time= dag= alias-open= alias-open-pairs= alias-open-memop= rows=
    ack-reads= ack-pairs= ack-constraints= check=ok|unknown|off
  (<case>: 1|0, true|false, leaf:<obj> or leaf:unknown(<op>) (address),
  leaf:<numeral, unsigned> or leaf:term(<op>) (integer), with /paths=<n>; dag: nodes of the solver's query; rows: the row.* counters'
  sum)
```

then

```text
  split.verdict: <v> parts= unsat= sat= unknown= none= hardest-part=
    hardest-solve-time= check-unknown= check=on|off leaf-structural=
    [stopped=first-sat]
    (check-unknown: levels whose exhaustive or exact check was unknown or
    unexpressible, summed over the parts: > 0 means the construction is not
    fully checked; check=off: --split-check=false; leaf-structural: --split-leaves
    levels whose chosen value was checked structurally)
  split.unknown-part: <N>:<choice>   (each unknown part)
  result: <v>     sat if a part is sat (replayed), unsat if every part is,
                  none under --vcgen-only, else unknown
```

--split-auto adds split.auto: open-aliases= candidates= vc-time=, split.candidate: name= leaves= open-aliases= loc=, split.auto-pick: \<name\>. --split-candidates (--seam; not with a split, --smt2, --reach, --mem=lambda; --split-max-paths applies): the pick run of --split-auto, listed; no split, no solver; then result: none. Start here when the names are unknown (a --seam run that ends unknown with open alias questions prints `hint: split: open-aliases=<n>; ...` pointing here, also with open-aliases=0 ackermann-constraints=\<m\> when Ackermann constraints are left). An ite tree with more paths than --split-max-paths is listed with leaves=0 (warning vc.split-max-paths).

```text
  split.candidates: open-aliases= leaves-candidates= bool-candidates=
    bool-listed= bool-dropped= bool-values= reads= same-object-open=
    memop-open= vc-time=
    (bool-values: i1 values and guards recorded; bool-candidates: those
    behind an open question or in a read index, one per term;
    bool-dropped: cut by --split-candidates-max; reads: array reads (select,
    index not a numeral) of the query at the solver boundary, the reads the
    Ackermann lowering pairs; open-aliases: IS_OVERLAP questions only;
    same-object-open: one-object questions reduced to an offset compare and
    left open, memop-open: open in-tests of memset / memmove / memhavoc
    reads; neither is attributed. --seam-stats' seam.alias.open.all =
    open-aliases + same-object-open; seam.alias.open-memop.all = memop-open)
  split.leaves-candidate: name= leaves= unknown-leaves= open-aliases=
    direct= own= reads= loc=     every ite-valued address, in
    --split-auto's order (with no open question at all: by reads, then
    leaves); name is a --split-leaves selector. reads: array reads whose
    index holds its term. unknown-leaves: leaves
    without an object; open-aliases as split.candidate; direct: questions
    holding the term itself, not only an unknown leaf of it; own: questions
    no other candidate is behind (own < open-aliases: the count is shared,
    e.g. one unknown leaf behind several ites)
  split.bool-candidate: name= target=value|guard open-aliases= addrs=
    reads= cond-reads= covers= same= loc=
    an i1 value or block guard (name: a --split selector) in an ite
    condition of a question's pointers, of the term of an address candidate
    behind it, or of the index of an array read; open-aliases: those
    questions; addrs: address candidates with it in an ite condition;
    reads: array reads with it in an ite condition of the index (anywhere
    in the condition); cond-reads: of those, reads with an ite whose
    condition is it; covers: other candidates in its Boolean structure (an
    and covers its compares); same: other values with the same term, listed
    with the one with the most uses that reach a select or branch
    condition or an address, through and / or / xor / i1 selects / i1
    block arguments (a split replaces that op's value only: uses of a
    same= value keep the term).
    Ranked by open-aliases; ties: addrs, then encoding order; among
    open-aliases=0: reads, cond-reads, covers, addrs, encoding order. Only
    those behind a question or in a read index; at most
    --split-candidates-max (20; 0: all). A guard's loc is its first op's.
  split.assumed-candidate: name= assumed=1|0 branches= selects= loc=
    an i1 value an assume fixes (to assumed) that still guards branches /
    selects (vc.assumed-branches; name: a --split selector); a split on it
    keeps the assumed case in one part. Program order, not ranked.
  split.arith-candidates: arith-nodes= int-values= candidates= listed=
    dropped=
    (arith-nodes: bvmul / bvudiv / bvsdiv / bvurem / bvsrem / bvsmod and
    the multiplication overflow predicates of the query at the solver
    boundary; int-values: integer values (iN, N > 1) whose term is an ite
    tree; candidates: those and the i1 values / guards controlling at least
    one node; dropped: cut by --split-candidates-max)
  split.arith-candidate: name= target=int|value|guard arith= mul= div=
    direct= feeds= cases= same= loc=
    a value controlling arithmetic: an int (a --split-leaves selector)
    counts a node with, in an operand, its term or an ite whose condition's
    atoms are all atoms of its tree's conditions (the normalization folds
    a compare of the term into its conditions); an i1 value or guard (a
    --split selector) counts a node with it in an ite condition of an
    operand. mul / div: of arith, products (and overflow predicates) /
    quotients and remainders; direct: (int) nodes with the term itself in
    an operand; feeds: (int) other int values whose term holds this one's;
    cases: leaves (int; 0 with warning vc.split-max-paths: more than
    --split-max-paths) or 2; same: other values with the same term (ints
    too), as split.bool-candidate. Ranked by
    arith, then ints first, then feeds, then direct, then cases, then
    encoding order (untuned); at most --split-candidates-max. Values that
    share the paths of a merge share the count (over-attribution).
  All rankings are heuristics (cheap counts, not a measure of hardness);
  reads is for queries whose residue is Ackermann pairs, not open alias
  questions; arith for queries whose cost is products or quotients by
  path-merged values.
```

## Commands

```text
  sea-vc p.mlir --lower --seam --split-leaves=@f.cc:768  # one part per leaf
                                 #   of the address loaded there, each with
                                 #   its counters, answer and time (SPLIT,
                                 #   this page;
                                 #   --split-auto picks one)
  sea-vc p.mlir --lower --seam --split-candidates  # list what --split and
                                 #   --split-leaves can split on, ranked by
                                 #   the open alias questions (none open:
                                 #   by the array reads whose index they
                                 #   are in), and by the mul/div/rem they
                                 #   control; no solver
  sea-vc p.mlir --lower --split-leaves=@f.cc:286  # one part per value of a
                                 #   path-merged integer (a column index):
                                 #   each part multiplies by a constant
```

## Output lines

```text
  hint: split: open-aliases=<n>[ ackermann-constraints=<m>]; rerun with
                                  --split-candidates ...
                                  (unknown, --seam, not a split, n > 0 open
                                  alias questions in the normalized query,
                                  or n = 0 and m > 0 constraints of the
                                  Ackermann lowering (then shown): where to
                                  look next; jsonl kind hint)
```

## jsonl records

The records of this area (`--format=jsonl`): `split-part-start`, `split-part`, `split-verdict`, `split-candidate`, `split-candidates`, `split-leaves-candidate`, `split-bool-candidate`, `split-assumed-candidate`, `split-arith-candidates`, `split-arith-candidate`, `hint`. Their fields: [Output formats and exit codes](../../reference/output-formats.md#jsonl).

## Options

The full descriptions; `sea-vc --help` shows one line each.

- `--split=<selector>`: Split the VC on a Boolean: an i1 value or a block guard of the encoded program, by VC name (%x, nd.\<site\>, ^bb3) or @\<file\>:\<line\> (the one i1 op result there). Two parts: the value fixed to 1 / 0 (the guard to true / false) before SeaM rewrites its uses, each with its condition. Repeatable (nested splits)
- `--split-leaves=<selector>`: Split the VC on an address or integer (iN, N \> 1) value whose term is an ite tree (an address: or ptr-from-bits of one): one part per distinct leaf, the value fixed to the leaf, with the disjunction of the leaf's path conditions. Selector as for --split (an address or integer op result or block argument)

    Details: split on an address or integer (iN, N > 1) value whose term is an ite tree: one part per distinct leaf. `@<file>:<line>[:<col>]` prefers address op results, then address block arguments, then integer op results, then integer block arguments (`--split`: i1 op results, then block arguments); only the first non-empty class may be ambiguous, `:<col>` picks within it

- `--split-auto`: Heuristic (needs --seam): one VC generation without a solver picks the ite-valued address whose term the most open alias questions (IS\_OVERLAP) contain, then splits on its leaves (--split-leaves); ranks the candidates as split.candidate lines
- `--split-candidates`: List split targets and exit (needs --seam; no solver, `result: none`): the pick run of --split-auto, then every ite-valued address (split.leaves-candidate, for --split-leaves) and the i1 values and block guards in the ite conditions behind open alias questions or in the indices of array reads (split.bool-candidate, for --split), ranked by those questions, then those reads; and the integer and i1 values and guards by the mul/div/rem nodes they control (split.arith-candidate) (heuristics)

    Details: with `--seam`: list the targets of `--split-leaves` (every ite-valued address) and of `--split` (i1 values and block guards in the ite conditions behind open alias questions or in the indices of array reads, the reads the Ackermann lowering pairs), ranked by the open questions, and when there are none by those reads; also the integer and i1 values and guards by the multiplications and divisions they control (`split.arith-candidate`, a heuristic); no split, no solver (`result: none`)

- `--split-candidates-max=<uint>`: --split-candidates: the most split.bool-candidate and split.arith-candidate lines (default 20; 0: all); the split.candidates and split.arith-candidates lines count the dropped ones

    Details: the most `split.bool-candidate` and `split.arith-candidate` lines (default 20; 0: all); the dropped ones are counted

- `--split-max-parts=<uint>`: Hard cap on the number of parts of a split (default 64, untuned): more is an error (vc.split-max-parts); raise it for nested splits or wide leaf sets
- `--split-max-paths=<uint>`: --split-leaves: the most root-to-leaf paths of an ite tree (default 1024)
- `--split-check`: Check the construction of every split level with z3 (default on): its case conditions are exhaustive (valid disjunction) and the chosen case's condition implies term = value; split.check lines; a failed check is exit 5

    Details: prove each split level exhaustive and exact with z3 (default on; `--split-check-rlimit=<n>`)

- `--split-check-rlimit=<ulong>`: z3 rlimit of each --split-check query (default 10000000; 0: none); an exhausted one is unknown, reported
- `--split-stop-on-sat`: Stop at the first part whose answer is sat (the verdict is sat then; the parts not run are not reported)
- `--split-smt2=<prefix>`: Write the query of part N to \<prefix\>.part\<N\>.smt2 (the solver's SMT-LIB, as --smt2 prints it); with --vcgen-only, nothing is solved

    Details: write each part's query to `<prefix>.part<N>.smt2` (with `--vcgen-only`: no solving)

- `--x-split-plant=<string>`: Test only: plant a split construction bug (drop-case, wrong-value) for --split-check
