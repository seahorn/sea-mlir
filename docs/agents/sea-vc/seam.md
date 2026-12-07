# sea-vc: SeaM

The details behind the `sea-vc --help` category `seam` and the workflow topics of `sea-vc --agent`, which point here. Sections: the reference text of the area, its commands with their notes, its output lines and jsonl records, and every option of the category with its full description (`--help` shows one line each). [sea-vc reference](index.md) lists the pages.

## Commands

```text
  sea-vc p.mlir --lower --seam   # SeaM: a placed object's base is the
                                 #   object segment(obj.<name>, <address>)
                                 #   (the query: the constant obj.<name> with
                                 #   obj.<name> = <address>), not the numeral,
                                 #   and every load / store is rewritten as it
                                 #   is encoded: select over store / ite
                                 #   (hit and skip decided by an object-aware
                                 #   compare), pointer normalization, ite and
                                 #   Boolean rules. Conditionally sound: it
                                 #   assumes three named premises about the
                                 #   program: A-SEP (no cell is accessed
                                 #   through two different objects in one
                                 #   execution: the store and read address
                                 #   of a ROW step in different objects
                                 #   differ; never a compare of the
                                 #   program), A-NULL (no access of positive
                                 #   width through an object of size 0:
                                 #   sea.ptr.null is the null object,
                                 #   obj.null, size 0; a ROW pair or an
                                 #   address alternative there is vacuous)
                                 #   and A-NOWRAP (an access address base +
                                 #   offset does not wrap: the stride
                                 #   rules). A-INB (every access stays in
                                 #   its object) implies all three;
                                 #   --seam-premises=0 uses none. An access
                                 #   none of whose alternatives can be in
                                 #   its object (a numeral offset outside
                                 #   it, an object of size 0) is reported,
                                 #   classified by where it lands (warning
                                 #   vc.seam-out-of-object,
                                 #   seam.out-of-object lines); the
                                 #   premises stay (they fail only if the
                                 #   access executes; the check is
                                 #   path-insensitive);
                                 #   --seam-out-of-object=fallback runs
                                 #   again without them. An impossible
                                 #   alternative of a mixed pointer is only
                                 #   false in its condition.
                                 #   Shadow memories (sea.mem.const ...
                                 #   shadow) are read by object identity,
                                 #   never by a premise: their accesses are
                                 #   not counted in seam.premises
                                 #   (seam.rule.shadow.access). Two
                                 #   different bases at offset 0 are
                                 #   different cells (shadow.distinct-base);
                                 #   a pointer-indexed one not of the
                                 #   per-object form has pair keys
                                 #   (sea-lower-shadow), two objects' keys
                                 #   never meet (shadow.key-apart), and a
                                 #   read skips the other objects' writes
                                 #   at once (shadow.key-index;
                                 #   --seam-shadow-index=0 off); a read at
                                 #   its own object's key compares
                                 #   offsets (shadow.key-in / key-eq;
                                 #   --seam-shadow-key-in=0 off), a read
                                 #   through a memmove its source object's
                                 #   key (shadow.key-copy;
                                 #   --seam-shadow-key-copy=0 off). All use
                                 #   LAYOUT (the obj.k = <address>
                                 #   equations; not an assumption)
                                 #   The premises are assumed and reported
                                 #   (`assume.a-sep: seam=<n>` ...: the
                                 #   rewrites that rest on each), never
                                 #   discharged by sea-vc: an unsat holds
                                 #   for programs whose accesses satisfy
                                 #   them. Discharging them is a separate
                                 #   memory-safety job (bounds checks before
                                 #   every access discharge A-INB)
                                 #   Needs --vc-join=ite. Segments must have
                                 #   distinct names and disjoint ranges
                                 #   (errors vc.seam-segment-duplicate /
                                 #   -overlap)
                                 #   memset / memmove / memhavoc of a byte
                                 #   memory are one term each (mset / mcopy /
                                 #   mhavoc, any length, symbolic too: no
                                 #   sea-expand-memset, no n <= K bound, so
                                 #   executions with a long n count: an old
                                 #   unsat may become sat). A read over a
                                 #   term is decided once (counters
                                 #   seam.rule.row.<op>-hit / -skip, or
                                 #   row.<op>: one ite with (j - d) <u n).
                                 #   No term reaches the solver: the boundary
                                 #   translates what is left by the read
                                 #   equations, no assumption
                                 #   (seam.rule.memop.translated)
                                 #   sea.mem.fill of a byte memory (a global
                                 #   initializer) is one term, mfill: a read
                                 #   at a numeral offset from its start is
                                 #   the data byte (row.mfill-hit) or below
                                 #   it (row.mfill-skip), a read decided
                                 #   outside it is below it (row.mfill-skip-
                                 #   disjoint), an ite address per leaf
                                 #   (row.mfill-split); any other read
                                 #   reads its store expansion
                                 #   (row.mfill-expand, one
                                 #   store per byte, as without --seam); a
                                 #   fill of one repeated byte is an mset
                                 #   (mem.fill-replicate)
                                 #   sea.box.set of a symbolic count (a
                                 #   data memory, exact, 64-bit index, or a
                                 #   shadow memory with an address index) is
                                 #   one term, mgen: a read in the run is
                                 #   the body at its cell number
                                 #   (row.mgen-hit), outside it, unaligned
                                 #   or in another object below it
                                 #   (row.mgen-skip / -skip-unaligned), an
                                 #   ite address per leaf (row.mgen-split),
                                 #   else one ite (row.mgen); a body without
                                 #   the index on byte cells is an mset
                                 #   (mem.gen-const). Constant counts too;
                                 #   --seam-box-set=symbolic expands
                                 #   those into stores
  sea-vc p.mlir --lower --seam --seam-prune-size0=0   # no addr.prune-size0
                                 #   (default on, uses A-NULL): an access
                                 #   address ite(c, null + o, B + x) is
                                 #   kept; with the rule a load / store uses
                                 #   B + x (seam.rule.addr.prune-size0), a
                                 #   range drops the null leaf
                                 #   (addr.prune-size0-range) or, all leaves
                                 #   size 0, is a no-op (A-NULL: n = 0;
                                 #   addr.prune-size0-noop). Only the access
                                 #   argument changes, never a compare or a
                                 #   stored pointer; shadow memories exempt
  sea-vc p.mlir --lower --seam --seam-premises=0 --seam-layout=0
                                 # without the premises, do not decide access
                                 #   compares / memop ranges of two placed
                                 #   objects by their placed numerals
                                 #   (cmp.layout, mem.in-layout; default on)
  sea-vc p.mlir --lower --seam --seam-row-expand=0   # keep a read over a
                                 #   store whose address compare is unknown
                                 #   for the solver, instead of expanding it
                                 #   into ite(i = j, v, select(a, j)): much
                                 #   smaller queries when most compares stay
                                 #   unknown (ARM decides some of them)
  sea-vc p.mlir --lower --seam --seam-resolve-ite-nodes=N  # resolve
                                 #   a loaded pointer through an ite of
                                 #   loaded values with <= N distinct ite
                                 #   nodes (default 0: <= 4 tree leaves;
                                 #   counter ptr.load-resolve-ite-dag)
  sea-vc p.mlir --lower --seam --seam-pull-concat=N  # resolve a split
                                 #   pointer load by pulling ite conditions
                                 #   out of the concat, shared by its bytes
                                 #   first (<= N pulls; counters
                                 #   ptr.load-resolve-concat[.unshared])
  sea-vc p.mlir --lower --seam --seam-wide --seam-wide-ite-open  # W-ITE
                                 #   with undecided leaf pairs too (each a
                                 #   read at its leaf address; default:
                                 #   only when every pair is decided)
  sea-vc p.mlir --lower --seam --seam-wide --seam-offset-leaves=0  # the boundary's
                                 #   byte k of a width term at an ite
                                 #   address as ite + k (default: k in the
                                 #   ite leaves, <= 8 leaves; counter
                                 #   wide.expanded-ite-offset; only with
                                 #   --seam-wide)
  sea-vc p.mlir --lower --seam --seam-leaf-split=0  # keep reads at ite
                                 #   addresses whole (default: split when
                                 #   a write gives every leaf read)
  sea-vc p.mlir --lower --seam --seam-leaf-split-partial  # R-LEAVES with
                                 #   undecided leaves too: they stay one
                                 #   read at the ite of them (untuned)
  sea-vc p.mlir --lower --seam --seam-congruence=false  # do not decide
                                 #   addresses apart by divisibility
                                 #   (8i+1 vs 8j; rule cmp.congruence,
                                 #   exact, default on)
  sea-vc p.mlir --lower --seam --seam-pull-index  # pull a pointer
                                 #   node through any ite in its base or
                                 #   indices (default off: the base ite and
                                 #   stride-1 index ites only; counter
                                 #   seam.rule.ptrindex.pull-ite-index)
  sea-vc p.mlir --lower --seam --seam-arm=0   # no ARM: only the syntactic
                                 #   compares (default: on; the compare of
                                 #   a read-over-write step falls back to
                                 #   disjoint address range maps, counter
                                 #   seam.rule.arm.skip; same-base intervals
                                 #   use no assumption, different bases use
                                 #   A-SEP; never a program compare)
  sea-vc p.mlir --lower --seam --seam-store-map=0   # no Store-Map (default
                                 #   on): writes stay a linear chain of
                                 #   stores. With it, writes to one object at
                                 #   numeral offsets are grouped into a
                                 #   store-map (an ordered map per object),
                                 #   writes to objects allocated earlier move
                                 #   below it (A-SEP), and a read is a map
                                 #   lookup: same query, much less rewriting
                                 #   time on long write sequences (thesis
                                 #   Table 8.4). Counters seam.rule.smap.* and
                                 #   seam.rule.row.smap-*
  sea-vc p.mlir --lower --seam --seam-simplify=0   # only the rules of the
                                 #   memory terms; default (--seam-simplify=1)
                                 #   also normalizes every term of the VC, the
                                 #   side conditions and the query: byte
                                 #   reassembly (concat / extract), linear
                                 #   equalities, the order of the arguments of
                                 #   bvadd / bvmul / bvand / bvor / bvxor / and /
                                 #   or, Boolean ite. Valid over plain
                                 #   bit-vectors (no assumption); counters
                                 #   seam.rule.bv.*, seam.rule.bool.*
  sea-vc p.mlir --lower --seam --seam-stats   # also print what fired
  sea-vc p.mlir --lower --seam --seam-trail=t.jsonl   # the rule trail:
                                 #   one JSON line per rule firing (rules,
                                 #   premises, op / loc, lhs / rhs node ids)
                                 #   in t.jsonl, the term DAG in
                                 #   t.jsonl.terms; --seam-trail-text adds
                                 #   the printed terms. Query it with
                                 #   utils/seam-trail.py (--agent)
  sea-vc p.mlir --lower --seam --seam-trace=row.store-skip,cmp.*   # print
                                 #   the firings of those rules to stderr
                                 #   (`seam-trace:` lines; `all` = every one)
  sea-vc p.mlir --lower --seam --eq-audit[=N]   # which undecided
                                 #   equalities were decidable: N (200) of
                                 #   each source (ack: Ackermann constraint
                                 #   pairs; row-store: reads over a store
                                 #   whose compare stayed unknown; row-memop:
                                 #   reads over mset / mcopy / mhavoc left
                                 #   as one ite, the membership (j-d) <u n),
                                 #   each by the lowest level that decides
                                 #   it with z3: L0 nothing (a missing exact
                                 #   rewrite), L1 + layout, L2 + A-INB of the
                                 #   accesses (a missing premise rule), else
                                 #   undecided (the solver's search, or a
                                 #   path fact); unknown = timeout
                                 #   (--eq-audit-timeout=<s>, 5) or rlimit
                                 #   (--eq-audit-rlimit=<n>: z3 resource
                                 #   limit, deterministic; unset by
                                 #   default, untuned until a corpus sweep
                                 #   sets one; the line then has
                                 #   unknown-rlimit=<items>), vacuous =
                                 #   the L2 premise is unsat, unstated = no
                                 #   A-INB premise. Lines (after the run):
                                 #   eq-audit: source=<s> items=<n>
                                 #     sampled=<n> L0=.. L1=.. L2=..
                                 #     undecided=.. unknown=.. vacuous=..
                                 #     unstated=..
                                 #   eq-audit-shape: source= level= count=
                                 #     example=<firing id | pair number>
                                 #     shape=<a | b>  (O object, N size-0
                                 #     object, K numeral, R Ackermann read,
                                 #     X other constant, _ cut at depth 3;
                                 #     top --eq-audit-shapes=<k> (8) per
                                 #     level), then eq-audit-example: <the
                                 #     first example's terms>
                                 #   eq-audit-time: <s>; with --brunch-stats
                                 #     BRUNCH_STAT eq-audit.<source>.<level>
  sea-vc p.mlir --lower --seam --seam-check   # check every firing with the
                                 #   solver (--solver): premises => lhs = rhs
                                 #   on its actual terms (store-maps
                                 #   expanded); a firing that uses A-SEP,
                                 #   A-NULL or A-NOWRAP gets the layout and
                                 #   the in-bounds conditions (A-INB, which
                                 #   implies the three) of the accesses the
                                 #   rule compares (this checks the rule
                                 #   against a sufficient premise; it does
                                 #   not discharge one). A premise no
                                 #   assignment satisfies: premise-false
                                 #   (exit 5), also for a firing on a dead
                                 #   path (not told apart).
                                 #   --seam-check=N: N firings, evenly
                                 #   spaced; --seam-check-timeout=<s> (10);
                                 #   --seam-check-rlimit=<n>: z3 resource
                                 #   limit per query, deterministic (unset
                                 #   by default: untuned until a corpus
                                 #   sweep sets one; a non-z3 backend warns);
                                 #   --seam-check-cost: each query's rlimit
                                 #   count and seconds (to choose one)
  sea-vc p.mlir --seam --narrow-offsets  # (off by default; rests on
                                 #   A-INB) a program load's read at its own
                                 #   address in an object of size N (also an
                                 #   ite of such addresses) reads at
                                 #   base + zext(low k bits of its offset),
                                 #   2^k >= N: two reads of one object are
                                 #   compared at k bits, the offset sums
                                 #   computed at k bits (with --vc-defs: k-bit
                                 #   names). Exact for an access that stays
                                 #   in its object: assume.a-inb counts the
                                 #   reads. --narrow-check (alone, also with
                                 #   --vcgen-only; also under --seam-check)
                                 #   checks per run, for each narrowed index
                                 #   base + S, that the A-INB of its read
                                 #   addresses gives S < 2^k (z3, rlimit
                                 #   --narrow-check-rlimit); that i' = i then
                                 #   rests on the LowBits lemma (unit test,
                                 #   not per run). Exit 7 if one is not
                                 #   proven. A pointer compare of the
                                 #   program is not narrowed.
                                 #   Needs the premises and the Ackermann
                                 #   lowering (else vc.narrow: off-...).
                                 #   docs/design/Ackermann.md
  sea-vc p.mlir --seam --seam-wide --seam-words=all|auto [--words-check]
                                 # initial byte memories (nd.<site>,
                                 #   memhavoc arrays) only read in the query
                                 #   become 8-byte word arrays <A>.w8 at the
                                 #   boundary, exactly (aligned word reads:
                                 #   one read; others: pieces of the words
                                 #   touched, a canonical masked base per
                                 #   symbolic part). A load's `align` >= 8 is
                                 #   trusted for the one-read form (counted;
                                 #   wrong annotations give a sat that replay
                                 #   rejects: warning vc.words-align-trusted).
                                 #   auto: arrays whose aligned word reads
                                 #   cover the other bytes read. --words-check:
                                 #   z3 check of the word query against the
                                 #   byte query (exit 2 if they differ);
                                 #   --words-check-timeout=<s> (60),
                                 #   --words-check-rlimit=<n> (z3 resource
                                 #   limit, deterministic; unset by default:
                                 #   untuned until a corpus sweep sets one;
                                 #   `words.check: unknown ... reason=rlimit`).
                                 #   docs/design/SeaM-initial-words.md
  sea-vc p.mlir --seam --seam-stride  # R-STRIDE: store-map entries
                                 #   skipped for reads at promised GEP
                                 #   nodes whose offsets never reach them
                                 #   (premise.ptr-index; --seam-check proves
                                 #   each firing under P1-P3). Off: known
                                 #   wrong unsat answers (see --help and
                                 #   docs/reference/limitations.md), and on
                                 #   vcc it slows the solver
```

## Output lines

```text
  words.<counter>: <n>            (--seam-words: candidates, eligible,
                                  chosen, translated, word-reads,
                                  aligned-proved, aligned-by-annotation,
                                  aligned-partial, masked-reads,
                                  masked-parts; with the SeaM counters)
  words.array: name=<A> chosen=0|1 selects=<n> wselects=<n>
               aligned-words=<n> other-bytes=<n> [reason=<why not>]
  words.check: ok|failed|unknown defs=<n> [reason=rlimit]   (--words-check)
  words.model: decoded=<n> defaulted=<n>    (sat with words: bytes read
                                  back from words; defaulted: a word with
                                  no value, byte 0)
  seam.premises: assumed accesses=<n> conditions=<m>
  seam.premises: off [(fallback: an access leaves its object)]
      [(lowering: drop-fresh-memhavoc=<n> rests on A-SEP)]   (--seam:
                                  whether the premises are on; n program
                                  accesses, m of them with an in-bounds
                                  condition that is not constant (what a
                                  bounds check would check). off: the VC
                                  runs without them, the lowering's dropped
                                  memhavocs still rest on A-SEP; after the
                                  opt-in fallback, warning
                                  vc.seam-fallback-conditional)
  seam.out-of-object: accesses=<n> object=<a> shared=<s> unknown=<u> null=<z> gap=<g>
                                  (--seam, n > 0: n accesses leave their
                                  object on every address alternative
                                  (warning vc.seam-out-of-object), by where
                                  they land in the placement, classified
                                  pairwise: another object (A-SEP may break
                                  if one executes through that alternative
                                  and the cell is also accessed through
                                  the other object), shared (a gap cell an
                                  out-of-object access, or an address
                                  alternative of another access that is
                                  outside its object, also reaches through
                                  another provenance, one of the two a
                                  write: A-SEP may break if both execute
                                  through the alternatives that meet),
                                  unknown (a symbolic offset or length, or
                                  a gap cell such an access may reach),
                                  null (an object of size 0: A-NULL breaks
                                  if one executes through that
                                  alternative), gap (no other out-of-object
                                  access or address alternative the check
                                  sees reaches the cell through another
                                  provenance; best effort, not a proof
                                  that A-SEP holds). The premises
                                  stay. Whatever its class, an access with
                                  an address alternative in an object of
                                  size 0 also breaks A-NULL, and one whose
                                  address wraps (base plus signed offset
                                  outside the address space) A-NOWRAP, if
                                  it executes through that alternative;
                                  the warning names both. An unsat holds
                                  for the executions that reach none of
                                  the object / shared / unknown / null
                                  ones and none the warning names for
                                  A-NULL or A-NOWRAP;
                                  --seam-out-of-object=fallback runs again
                                  without the premises)
  seam.out-of-object-at: <file:line:col> <op>: <reason> lands=<class> [with=<file:line:col>]
                                  (the first 8 of them: op load / store /
                                  memset / memmove / companion, reason the
                                  check that failed: numeral offset
                                  outside, range outside, object of size 0
                                  or smaller than the access, ARM range
                                  outside; class object / shared / unknown /
                                  null / gap; with: for shared, the access
                                  of another provenance in the same cell,
                                  possibly one not listed here (an access
                                  with one address alternative outside its
                                  object);
                                  with --smt2 on stderr)
  seam.alias.open.<kind>: <n>     (--seam-stats: the alias questions the
                                  rewriter left to the solver, IS_OVERLAP
                                  terms of the query; kind all,
                                  same-object, diff-object, one-unknown,
                                  both-unknown: what the views of the two
                                  pointers say, per leaf pair of an ite
                                  pointer, the least decided pair (in that
                                  order, diff-object first); many-leaves:
                                  more pairs than the decisions look at;
                                  same-object: also the offset compares
                                  one-object questions reduce to)
  seam.alias.open-pairs.<kind>: <n>  (--seam-stats: the leaf pairs of the
                                  IS_OVERLAP questions, by kind)
  seam.alias.open-memop.<kind>: <n>  (--seam-stats: the open in-tests
                                  (idx - d) <u n of reads over memset /
                                  memmove / memhavoc terms, one per leaf
                                  pair left open; kinds as above, of the
                                  read and destination pointers)
  seam.alias.same-object-reduced: <n>  (--seam-stats: one-object alias
                                  questions asked, decided or not)
  seam.ptr.from-bits-left.<kind>: <n>  (--seam-stats: loaded pointers no
                                  rule resolved, by what they hold)
                                  (--seam: the assumption the answer rests
                                  on; conditions = accesses whose in-bounds
                                  condition is not constant. Assumed, not checked: an
                                  unsat holds if every access stays in its
                                  object)
  seam.rewrite-time: <seconds>     (--seam-stats: the part of vc-time spent in
                                  the rewriter: the thesis' pre-processing)
  seam.simplify-time: <seconds>    (--seam-stats: the final pass of the
                                  normalization over the side conditions and
                                  the query, also part of vc-time)
  vc.<phase>-time: <seconds>       (--seam-stats: the parts of vc-time, in
                                  order: setup (factory, names, SeaOpSem),
                                  encode (genVc; of it vc.exec-time the ops
                                  and vc.join-time the block guards, edges
                                  and block arguments), simplify-sides,
                                  mkquery, simplify-query, solver-term (the
                                  boundary: store-maps expanded, memory-
                                  operation terms translated), unique-names,
                                  ackermannize)
  seam-trace: id=<n> rules=<r,...> premises=<A-SEP,A-NULL,A-NOWRAP,LAYOUT,ALIGN,PTR-INDEX|none> op=<kind>
      [loc=<file:line:col>] lhs=<node id> rhs=<node id>   (--seam-trace,
                                  stderr; then seam-trace-lhs: / -rhs: with
                                  the printed terms, cut at 400 characters)
  seam-check: firings=<n> checked=<n> valid=<n> invalid=<n> unknown=<n>
      unexpressible=<n> covered=<n> failed=<n> [unknown-rlimit=<n>]
      premise-false=<n>
                                  (--seam-check, after the verdict; checked =
                                  valid + invalid + unknown + failed;
                                  covered: row.mfill-expand firings of a
                                  fill over 64 bytes, covered by the theorem
                                  RangeExpr.eval_mfill_eq_fillStores, not
                                  checked (never valid or unknown); failed:
                                  such a firing of at most 64 bytes the
                                  solver did not prove (unknown), exit 5 as
                                  invalid; unexpressible: a
                                  firing whose premise cannot be stated, e.g.
                                  a premise firing while an address is
                                  normalized, or one the boundary cannot
                                  translate: warning
                                  seam.check-unexpressible, never counted
                                  valid; premise-false: a firing whose
                                  premise no assignment satisfies (fail
                                  closed: a firing on a dead path too):
                                  exit 5, warning seam.check-premise-false,
                                  never counted valid. A memory-valued firing
                                  over a memory-operation term is compared
                                  at a fresh index seam-check.cell)
  seam-check-invalid: id=<n> rules=<r,...> premises=<p> op=<kind> loc=<loc>
  seam-check-premise-false: id=<n> rules=<r,...> premises=<p> op=<kind>
      loc=<loc>                   (then the lhs / rhs lines)
  seam-check-lhs: <term> / seam-check-rhs: <term>
  seam-check-smt: <line>          (the SMT-LIB of the failed check: sat means
                                  the rule's result differs from its input)
  seam-check-unknown: id=<n> rules=<r,...> [reason=rlimit]   (timeout, rlimit or solver unknown)
  seam-check-unknown: id=<n> rules=<r,...> reason=premise-unknown
      [premise-reason=rlimit]     (the premise's satisfiability is undecided:
                                  the validity query is not run; counted
                                  unknown (failed for a fill expansion
                                  within the cap), never valid)
  seam-check-covered: id=<n> rules=<r,...> bytes=<n> theorem=<name>
  seam-check-failed: id=<n> rules=<r,...> bytes=<n> reason=unknown|premise-unknown
  seam-check-cost: id=<n> rlimit=<n>|- time=<s>   (--seam-check-cost: per
                                  checked firing, valid or not, before its
                                  other lines; the query's z3 rlimit count, the unit of
                                  --seam-check-rlimit, `-` for another
                                  backend; the premise's satisfiability
                                  check is not counted; none for a
                                  reason=premise-unknown firing)
  narrow-check: indices=<n> checked=<n> valid=<n> invalid=<n> unknown=<n>
      unexpressible=<n> not-narrowed=<n> syntactic=<n>   (--seam-check or
                                  --narrow-check with --narrow-offsets: per
                                  narrowed index i = base + S, the premise
                                  bound S <u 2^k under the layout and
                                  inBounds(a, 1) of each read address a:
                                  syntactic when a premise conjunct is the
                                  bound (counted), else z3, rlimit
                                  --narrow-check-rlimit; proves A-INB =>
                                  S < 2^k, never A-INB. That i' = i then is
                                  the LowBits lemma (unit test, proved in
                                  seam-lean; not checked per run). invalid: exit 5,
                                  narrow-check-invalid: index=<term> k=<k>;
                                  narrow-check-unknown: index=<term>
                                  [reason=rlimit],
                                  narrow-check-unexpressible: index=<term>
                                  why=shape|premise (--narrow-check: exit 7);
                                  narrow-check-not-narrowed: index=<term>,
                                  eligible but not narrowed by the lowering)
  seam.<counter>: <n>              (--seam-stats, before `result:`; with
                                  --smt2 on stderr): rule-calls, rules-fired,
                                  cache-hits, ..., and seam.rule.<rule>: the
                                  times each rule fired (row.store-hit,
                                  row.store-skip, cmp.diff-base [A-SEP],
                                  cmp.same-base, add.normalize, ...); every
                                  rule behind a decision is counted, not only
                                  the first; seam.rule.premise.a-sep / a-null
                                  / a-nowrap: the rewrites that depend on
                                  each (as assume.a-*: seam=),
                                  seam.rule.arm.skip-diff-base:
                                  the ARM skips across two bases)
```

## Options

The full descriptions; `sea-vc --help` shows one line each.

- `--seam`: SeaM (docs/design/SeaM.md): encode each object base (sea.segment) as the object term segment(obj.\<name\>, \<address\>), erased at the solver boundary to the constant obj.\<name\> with obj.\<name\> = \<address\> (docs/design/PtrSegment.md), and rewrite every load and store as it is encoded (object-aware read-over-write, pointer normalization, ite and Boolean simplification). Requires --vc-join=ite

    Details: the SeaM memory rewriter ([Background: SeaM](../../reference/seam.md))

- `--seam-premises`: With --seam: use the named premises A-SEP (no cell is accessed through two different objects in one execution), A-NULL (no access of positive width through an object of size 0, such as null) and A-NOWRAP (an access address base + offset does not wrap); reported as assume.a-sep / a-null / a-nowrap. --seam-premises=0 uses no assumption: the rewriting is valid over plain bit-vectors and arrays
- `--seam-out-of-object=<value>`: With --seam: what a static out-of-object access does (an access whose every address alternative is outside its object). report (default): warning vc.seam-out-of-object and the seam.out-of-object lines (where each lands: another object, a gap cell another provenance also reaches (shared), unknown, null, a gap); the premises stay, so an unsat holds for the executions that do not reach such an access (an object one may break A-SEP if it executes through that alternative and the cell is also accessed through the other object, a shared pair if both execute through the alternatives that meet, an unknown one may; whatever its class, one through null breaks A-NULL and one whose address wraps A-NOWRAP if it executes through that alternative). fallback: run again without the premises (as --seam-premises=0)
    - `=report`: report and keep the premises (default)
    - `=fallback`: report, then run without the premises

    Details: a static out-of-object access reruns without the premises (default `report`: warn, report, keep them)

- `--seam-stats`: With --seam or --simplify: print the rewriter's counters as `seam.<name>: <n>` lines (stderr with --smt2, else stdout)
- `--seam-check[=<N>]`: With --seam or --simplify: check every rule firing (or N of them, evenly spaced: --seam-check=N) with the solver: `premises => lhs = rhs` on its terms. Exit 5 if one is invalid or premise-false (its premise is false on every execution)

    Details: check every SeaM rule firing (or $N$ of them) with the solver; exit 5 if one is invalid or premise-false (its premise is false on every execution: `seam-check-premise-false`, `premise-false=` on the summary line). A `row.mfill-expand` firing (the store expansion of a fill) is checked up to 64 bytes, where an unknown is a failure (`seam-check-failed`, `failed=` on the summary line, exit 5); above that it is covered by its seam-lean theorem and not checked (`seam-check-covered`, `covered=`; [Constant data in memory](../../design/MemFill.md#the-boundary))

- `--seam-check-timeout=<uint>`: Seconds per --seam-check query (default 10; z3 and Bitwuzla)
- `--seam-check-rlimit=<n>`: z3's resource limit per --seam-check query (0: none; deterministic, unlike --seam-check-timeout; z3 only, other backends warn). Untuned: unset until a corpus sweep sets a default. An exhausted query is `seam-check-unknown ... reason=rlimit`
- `--seam-check-cost`: --seam-check: one `seam-check-cost: id=<n> rlimit=<n> time=<s>` line per checked firing, the resources of its query (rlimit: z3's count, the unit of --seam-check-rlimit; `-` for another backend)

    Details: with `--seam-check`: one line per checked firing, `seam-check-cost: id=<n> rlimit=<n> time=<s>`: the rlimit count of its query (z3's `rlimit count`, the unit of `--seam-check-rlimit`; `-` for another backend) and its wall time, to choose an rlimit from measurements. The premise's satisfiability check is not counted; a firing whose premise check is undecided (`reason=premise-unknown`) runs no validity query and has no cost line. The count is 64-bit; `--seam-check-rlimit` takes a 64-bit value, but z3 enforces at most 4294967295 per check (a larger value is clamped, `vc.limit-clamped`). Off by default; without `--seam-check` an error

- `--seam-check-inb-premise`: With --seam: check that the addresses of every cross-object decision (cmp.diff-base, cmp.size0-vacuous, arm.skip across objects, a read decided apart from a memset / memmove / memhavoc range, wow.commute, smap.commute and row.smap-skip against each entry) lie in accesses whose in-bounds condition the run recorded (counters premise.inb-checked / premise.inb-unrecorded; warning vc.inb-premise-unrecorded). Default off: the matcher is still too narrow (keyed companions, other normal forms of one address)
- `--seam-trail=<file>`: With --seam or --simplify: write the rule trail to \<file\>, one JSON record per rule firing, and the terms (one JSON record per node) to \<file\>.terms
- `--seam-trail-text`: With --seam-trail: also print each firing's lhs and rhs terms (lhs\_text / rhs\_text, cut at 2000 characters)
- `--seam-trace=<rule,...>`: With --seam or --simplify: print the firings of these rules to stderr as they happen (`seam-trace:` lines; `prefix*` matches a prefix, `all` every firing)
- `--eq-audit[=<N>]`: With --seam: audit the equalities left undecided (Ackermann pairs, reads over a store or a memory-operation term the rules left undecided): N of each source (--eq-audit=N, default 200), each classified by the lowest level of facts that decides it (L0 none, L1 layout, L2 A-INB; `eq-audit:` lines)
- `--eq-audit-timeout=<uint>`: Seconds per --eq-audit check (z3; default 5)
- `--eq-audit-rlimit=<n>`: z3's resource limit per --eq-audit check (0: none; deterministic, unlike --eq-audit-timeout). Untuned: unset until a corpus sweep sets a default. Checks that exhaust it are `unknown`, counted as unknown-rlimit
- `--eq-audit-shapes=<uint>`: --eq-audit: the most frequent shapes printed per level (default 8)
- `--seam-simplify`: With --seam: the --simplify rules (default on). --seam-simplify=0 keeps the rules of the memory terms only
- `--seam-wide`: With --seam: a load / store of a byte memory wider than a byte is one width term (wselect / wstore), not split into bytes (docs/design/SeaM-mixed-width.md); the boundary expands what is left. Experimental, default off
- `--seam-wide-ite-open`: With --seam --seam-wide: W-ITE (a wide read over a write, an ite address split into leaf pairs) also when a pair is undecided: that leaf becomes the read at its own address (counter wide.ite-leaf-open). Default off: W-ITE only when every pair is decided (an open question, untuned)
- `--seam-offset-leaves=<uint>`: With --seam: the boundary's byte expansion of a width term at an ite address pushes the byte offset into the ite leaves, ite(c, x, y) + k -\> ite(c, x + k, y + k), when the ite has at most this many distinct leaves (counters wide.expanded-ite-offset, wide.expanded-ite-offset-refused over the cap). 0: off. Default 8 (untuned: the cap of the access decisions). Only with --seam-wide (without it no width term reaches the boundary).
- `--seam-words=<value>`: With --seam: initial byte memories (nd.\<site\>, memhavoc arrays) only read in the query are re-encoded as 8-byte word arrays at the solver boundary, exactly (docs/design/SeaM-initial-words.md). Experimental
    - `=off`: never (default)
    - `=auto`: arrays whose aligned 8-byte reads cover the bytes read otherwise
    - `=all`: every eligible array
- `--words-check`: With --seam-words: check the word query against the byte query (z3: the defining equations A\_w\[j\] = concat(A\[j+7..j\]) of every word index read, and the two queries differ: expected unsat). Exit 2 if not
- `--words-check-timeout=<uint>`: Seconds for --words-check (0: none; default 60)
- `--words-check-rlimit=<n>`: z3's resource limit for --words-check (0: none; deterministic, unlike --words-check-timeout). Untuned: unset until a corpus sweep sets a default. An exhausted check is `unknown reason=rlimit`

    Details (`--words-check-rlimit=<n>`, `--eq-audit-rlimit=<n>`, `--seam-check-rlimit=<n>`): z3 resource limit per auxiliary check; deterministic, unlike `--words-check-timeout`, `--eq-audit-timeout` and `--seam-check-timeout` (seconds, which stay). Default 0: unset. The default is untuned: it stays unset until a corpus sweep sets one. A check that exhausts it is `unknown`: `reason=rlimit` on `words.check` and `seam-check-unknown` (a `--seam-check` premise check stopped by it: `reason=premise-unknown premise-reason=rlimit`; an rlimit too small for the premise check can turn a premise-false firing into an unknown one), `unknown-rlimit=<items>` on `eq-audit`. Only z3 has an rlimit; with another backend `--seam-check-rlimit` warns (`vc.limit-unsupported`) and the checks run without it. The limits are 64-bit; z3 takes at most 4294967295 per check (its `rlimit` parameter is 32-bit, its count 64-bit), and a larger value is clamped to that with a warning (`vc.limit-clamped`). `--reach-rlimit`, `--split-check-rlimit` and `--narrow-check-rlimit` are clamped the same way

- `--seam-box-set=<value>`: With --seam: which sea.box.set ops of a shadow memory with an address index, or of an exact data memory with an index of at least 64 bits, are one mgen term (docs/design/BoxSet.md, "SeaM"); the others are expanded into stores
    - `=symbolic`: those of a count that is not a constant (a constant count is expanded)
    - `=all`: every one, constant counts too (default)

    Details: which `sea.box.set` ops SeaM encodes as one `mgen` term (a data memory of the exact layout with a 64-bit index, or a shadow memory with an address index): every one (default), or those of a symbolic count (`symbolic`: a constant count is expanded into stores); see [sea.box.set](../../design/BoxSet.md#seam-the-mgen-term)

- `--narrow-offsets`: With --seam and the Ackermann lowering: a read whose address lies in a recorded access of an object of size N reads at base + zext(low k bits of its offset), 2^k \>= N; two such reads of one object are compared at k bits. Rests on A-INB for each such access (assume.a-inb, --seam-check states it; docs/design/Ackermann.md, "Narrowed offsets"). Off by default
- `--narrow-check`: With --narrow-offsets: for each narrowed read index base + S, check that the A-INB of its read addresses gives S \< 2^k (the narrow-check: lines of --seam-check, without the rule trail; also with --vcgen-only). That the narrowed index then equals the index is the LowBits lemma, not checked per run. Exit 5 if one is invalid, 7 if one is not proven

    Details (`--narrow-check`, `--narrow-check-rlimit=<n>`): with `--narrow-offsets`: prove that the A-INB of each narrowed read bounds its offset (exit 5 if one fails, 7 if one is unproven); z3's resource limit per obligation, default 50000000 (untuned), 64-bit and clamped as below; an exhausted one is `narrow-check-unknown: ... reason=rlimit`

- `--narrow-check-rlimit=<ulong>`: z3's resource limit per --narrow-check obligation (0: none). Default 50000000: untuned, a bound against runaway queries, not measured on a corpus; an exhausted one is narrow-check-unknown reason=rlimit. 64-bit; z3 enforces at most 4294967295 (a larger value is clamped, vc.limit-clamped)
- `--seam-stride`: R-STRIDE in SeaM (with --seam): a store-map entry b + o is skipped for a read at sea.ptr.index nodes with a promise over b whose offsets never reach o (docs/design/PtrIndex.md section 0c). Uses the promises (premise.ptr-index) and, for a node with a byte offset K != 0, A-NOWRAP (only for b + size - 2^n \<= K \<= b, the window where in-bounds would give the same); --seam-check checks the firings under them. Opt-in, with known wrong answers (an unsat that should be sat): an entry outside its object justified by the signed no-wrap reading; after constant offsets are folded mod 2^n into a GEP's byte offset; a promise used where --check-ptr-index does not reach it (through memory, a block argument or an integer round trip)
- `--seam-prune-size0`: With --seam: rule addr.prune-size0 (docs/design/SeaM-provenance.md, step 0; uses A-NULL): drop the ite leaves of an access address (load, store, memory-operation range) that point into an object of size 0, such as null (default on; --seam-prune-size0=0 off)
- `--seam-layout`: With --seam and without the premises (--seam-premises=0, or --seam-out-of-object=fallback): decide the address compares of accesses and memop range tests between two placed objects at numeral offsets by their placed numerals (cmp.layout, mem.in-layout; uses: LAYOUT, a fact of the VC). Default on; never for program compares
- `--seam-row-expand`: With --seam: expand a read over a store whose address compare is unknown into ite(i = j, v, select(a, j)) (default). --seam-row-expand=0 keeps such a select for the solver (smaller queries when most compares stay unknown; ARM, --seam-arm, decides some)
- `--seam-cancel-neg`: With --seam: x + (0 - x) cancels in a sum and in a pointer node's index pairs (add.cancel-neg, ptrindex.cancel-neg; exact). Default on; =0 for comparison
- `--seam-shadow-key-in`: With --seam: a read of a shadow memory with pair keys at its own object's key compares offsets, not whole keys (shadow.key-in for a range, shadow.key-eq for a store; exact; docs/design/ShadowMemories.md). Default on; =0 for comparison
- `--seam-shadow-key-copy`: With --seam: a read through a memmove between shadow memories with pair keys reads the source at a pair key of the source object (shadow.key-copy; exact; docs/design/ShadowMemories.md). Default on; =0 for comparison
- `--seam-shadow-index`: With --seam: a read of a shadow memory with pair keys continues past the writes of other objects at once, by a per-base index of the write chain (shadow.key-index; uses LAYOUT; docs/design/ShadowMemories.md). Default on; =0 for comparison
- `--seam-row-group`: With --seam: an expanded read over consecutive undecided writes of one value is one ite over the disjunction of their compares, built at once (row.store-group / row.smap-group; exact; linear in the chain, where merging one ite per write was quadratic). Default on; =0 for comparison
- `--seam-pull-index`: With --seam: pull a PTR\_INDEX node through its first ite, the base or an index of any stride, within the leaf bound (PtrSort S4; counter ptrindex.pull-ite-index). Off: the parity rule only (the base ite, a stride-1 index ite)
- `--seam-resolve-ite-nodes=<uint>`: With --seam: resolve a loaded pointer through an ite of loaded values with at most N distinct ite nodes (a memoized map over the DAG; PtrSort S4, counter ptr.load-resolve-ite-dag). 0 (default): the leaf bound (at most 4 tree leaves) only
- `--seam-pull-concat=<uint>`: With --seam: resolve a split pointer load (a concat of bytes) by pulling an ite condition out of the concat: one its ite bytes share, else the first of its first ite byte (counter ptr.load-resolve-concat.unshared); at most N pulls per load, kept only when a side reassembles a stored pointer (PtrSort S6 probe, counter ptr.load-resolve-concat). 0 (default): off
- `--seam-congruence`: With --seam: decide two addresses apart when their difference is sum c\_k x\_k + d with 2^t dividing every c\_k and not d (exact, no premise; rule cmp.congruence; e.g. T + 8i + 1 vs T + 8j). Default on; --seam-congruence=false off

    Details: SeaM without `cmp.congruence`, which decides two addresses apart when their difference is $\sum c_k x_k + d$ with $2^t$ dividing every $c_k$ and not $d$ (exact, no premise; on by default)

- `--seam-leaf-split`: With --seam: R-LEAVES, a read at an ite address is the ite of the reads at its leaves when every leaf read is decided down the whole memory and a write gives every leaf (exact; counters row.leaf-split, ptr.load-resolve-leaves for a split pointer load whose bytes then share one ite spine; row.leaf-split-refused: a leaf reads the memory without writes). The address may be a node over an ite base; at most maxDecideLeaves (8) distinct leaves (counter row.leaf-split-node). Default on
- `--seam-leaf-split-partial`: With --seam: R-LEAVES also when some leaf reads are undecided: the decided leaves split, the undecided ones stay one read at the ite of them (exact; counters row.leaf-split-partial, row.leaf-split-residual-leaves). Default off (a tradeoff, untuned)
- `--seam-arm`: With --seam: ARM (thesis Ch. 5, include/sea/Expr/AddrRangeMap.hh): when the syntactic checks of a read-over-write compare leave it unknown, decide it false if the address range maps of the two addresses are disjoint (counter arm.skip). Same-base intervals need no assumption; different bases use A-SEP, which is assumed and reported (assume.a-sep: seam=\<n\>): an unsat holds if no cell is accessed through two objects. Never used for a compare of the program. --seam-arm=0 turns it off
- `--seam-store-map`: With --seam: Store-Map (thesis Ch. 6): compress writes to one object at numeral offsets into store-map terms (SMAP-NEW, SMAP-HIT), commute writes to different objects into allocation order (uses A-SEP), and read store-maps by R-HIT / R-MISS / R-SKIP / R-ABORT. Faster rewriting of long write sequences; the query is the same. Store-maps are expanded into stores before the solver sees the query. --seam-store-map=0 keeps linear chains of stores
- `--seam-plant-bug=<string>`: Test only: make one rule wrong (sub.const, row.store-hit), to show that --seam-check catches it
- `--seam-rule-limit=<uint>`: Test only: stop each rewrite after this many rule calls (the rewriter's maxRuleCalls; 0 = no limit), to show that the solver boundary does not depend on the rewriting finishing
