// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- ArenaTest.cpp - the arena core, its log, Expr import / export ------===//
//
// Plain-main driver (no gtest), run by test/Expr/arena.test. Without an
// argument: prints `test: <name> ok` per group, `failures: <n>`, exits
// non-zero on a failed check. Groups:
//  - roundtrip: varied terms (numerals small, wide and as written, extract,
//    concat, extensions, Boolean operators, foreign operators with imported
//    children, a mutable-free leaf zoo, shared subterms) export to the
//    identical Expr, the log ends with q;
//  - uses: fanout and use lists under replace, collect and kill;
//  - hashcons: an import of hash-consed Expr has nothing to merge; users
//    that become equal after a replace are merged by hashcons (cascading),
//    one x each, no e; roots follow; a second pass finds nothing;
//  - shared: mkShared finds patched nodes under their current structure,
//    leaves through the leaf index, and makes a node otherwise;
//  - memo: an import after replace links to the replacement, after a
//    hashcons merge to the survivor, after collect re-imports a fresh node;
//  - guards: ranks under replace (raised, never a cycle), the cycle guard
//    without paranoid mode, sorts across replace / setSort, the export
//    memo across calls (each node exported once), root slots;
//  - notrace: a rejected speculation leaves the export and the term keys of
//    the surviving nodes unchanged; the term order of the nodes after a
//    commit does not depend on rejected work;
//  - termorder: the term order is a function of the terms (two creation
//    orders give one order; declarations of one name and two sorts, -1 and
//    255 as written are distinct; congruent nodes are one term, ordered by
//    id); a patch makes the keys above it stale, reported once, and the new
//    key is that of the new term; operators and leaf names decide first (a
//    rewrite deep below does not change such an order);
//  - dropdefs: solve::dropDefs reports the definitions it drops pass by
//    pass, in drop order (a later pass's atom may occur in an earlier
//    pass's term);
//  - log: every line is JSON, d / e / x / q as documented;
//  - static: a replace without a Reason does not compile (detection idiom,
//    static_assert: this file would not build otherwise).
// With one argument, a crash mode that must abort with `arena.<kind>`
// (lit: `not --crash`): kill-used, replace-cycle (paranoid), replace-cycle-
// default, needs-cancel-wrong, needs-cancel-diff (its control
// needs-cancel-ok does not abort), replace-in-speculation, replace-unknown,
// hint-future, kill-in-speculation, collect-in-speculation, export-tentative,
// setsort-conflict, import-factory. `fuzz [N]`: N random seeds (500).
// `bench [N]` prints the import / export cost on a synthetic DAG of about
// N / 3 Expr nodes (not run by lit; docs/design/Arena.md quotes it).
// `emit <scenario> <prefix>` writes the log of a scenario to <prefix>.log
// and the input and output (the roots at import and at the end) to
// <prefix>.in.terms and <prefix>.out.terms in the term format
// (docs/design/ArenaFormat.md). The certificate checker's tests read them
// (test/Expr/arena-check*.test, utils/arena-check.py). Scenarios: roundtrip,
// foreign, merge, speculation, rule, share. `rules-json <path> [dag]` writes
// the rule file of the BV slice (dag: of the DAG-aware set), which
// utils/arena-obligations.py reads.
//
//===----------------------------------------------------------------------===//

#include "sea/Expr/Arena/Arena.hh"
#include "sea/Expr/Arena/ArenaLog.hh"
#include "sea/Expr/Arena/ExprBridge.hh"
#include "sea/Expr/Arena/Machine.hh"
#include "sea/Expr/Arena/SolveEqs.hh"
#include "sea/Expr/Arena/TermFormat.hh"
#include "sea/Expr/Expr.hh"
#include "sea/Expr/RewriteFamilies.hh"
#include <boost/functional/hash.hpp>

#include "llvm/ADT/StringRef.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/JSON.h"
#include "llvm/Support/raw_ostream.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <random>
#include <sstream>
#include <string>
#include <type_traits>
#include <vector>

using namespace expr;
using namespace expr::arena;

//===----------------------------------------------------------------------===//
// static: a replace needs a Reason
//===----------------------------------------------------------------------===//

namespace detect {
template <typename, template <typename> class, typename = void>
struct is_detected : std::false_type {};
template <typename T, template <typename> class Op>
struct is_detected<T, Op, std::void_t<Op<T>>> : std::true_type {};

template <typename A>
using ReplaceNoReason = decltype(std::declval<A &>().replace(
    std::declval<NodeId>(), std::declval<NodeId>()));
template <typename A>
using ReplaceEmptyReason = decltype(std::declval<A &>().replace(
    std::declval<NodeId>(), std::declval<NodeId>(), {}));
template <typename A>
using ReplaceString = decltype(std::declval<A &>().replace(
    std::declval<NodeId>(), std::declval<NodeId>(), "rule"));
template <typename A>
using ReplaceReason =
    decltype(std::declval<A &>().replace(std::declval<NodeId>(),
                                         std::declval<NodeId>(),
                                         std::declval<const Reason &>()));
} // namespace detect

static_assert(!detect::is_detected<Arena, detect::ReplaceNoReason>::value,
              "replace(a, b) without a reason must not compile");
static_assert(!detect::is_detected<Arena, detect::ReplaceEmptyReason>::value,
              "replace(a, b, {}) must not compile: Reason has no default");
static_assert(!detect::is_detected<Arena, detect::ReplaceString>::value,
              "a bare string is not a Reason (Rule is explicit)");
static_assert(detect::is_detected<Arena, detect::ReplaceReason>::value,
              "replace(a, b, Reason) compiles");
static_assert(!std::is_default_constructible<Reason>::value,
              "a Reason names its rule");

namespace {
int failures = 0;
#define CHECK(cond, msg)                                                       \
  do {                                                                         \
    if (!(cond)) {                                                             \
      ++failures;                                                              \
      llvm::errs() << "FAIL: " << msg << " [" #cond "] (line " << __LINE__     \
                   << ")\n";                                                   \
    }                                                                          \
  } while (0)

#define VERIFY(A)                                                              \
  do {                                                                         \
    std::string v_ = (A).verify();                                             \
    CHECK(v_.empty(), "verify: " << v_);                                       \
  } while (0)

const Rule kTest("test.rule");

Expr bv(ExprFactory &f, const char *n, unsigned w) {
  return op::bv::bvConst(mkTerm<std::string>(n, f), w);
}
Expr num(ExprFactory &f, long v, unsigned w) {
  return op::bv::bvnum(mpz_class(v), w, f);
}

/// Varied terms over one factory (the roots of the round trip).
std::vector<Expr> zoo(ExprFactory &f) {
  Expr x = bv(f, "x", 8), y = bv(f, "y", 8), z = bv(f, "z", 16);
  Expr b = op::bind::boolConst(mkTerm<std::string>("b", f));
  Expr s = mk<BADD>(x, y); // shared below
  Expr wide =
      op::bv::bvnum(mpz_class("123456789012345678901234567890"), 128, f);
  Expr neg = num(f, -1, 8);  // as written: not 255
  Expr big = num(f, 255, 8); // a distinct Expr from neg
  Expr arr = op::bind::mkConst(
      mkTerm<std::string>("m", f),
      op::sort::arrayTy(op::bv::bvsort(8, f), op::bv::bvsort(8, f)));
  Expr st = op::array::store(arr, x, y);
  Expr sel = op::array::select(st, s); // foreign over shared BV
  std::vector<Expr> r;
  r.push_back(mk<EQ>(mk<BMUL>(s, s), mknary<BADD>(ExprVector{x, y, sel})));
  r.push_back(mk<BULT>(
      op::bv::extract(11, 4, z),
      op::bv::concat(op::bv::extract(3, 0, s), op::bv::extract(7, 4, sel))));
  r.push_back(mk<AND>(b, mk<NEG>(mk<EQ>(op::bv::zext(s, 16), z)),
                      mk<IMPL>(b, mk<BSLE>(op::bv::sext(sel, 16), z))));
  r.push_back(mk<EQ>(mk<ITE>(b, neg, big), mk<BXOR>(x, neg)));
  r.push_back(mk<NEQ>(wide, op::bv::zext(op::bv::concat(s, s), 128)));
  // foreign BV operators keep their UINT / sort children as leaves
  r.push_back(
      mk<EQ>(mk<BROTATE_LEFT>(mkTerm<unsigned>(3, f), x), mk<BNAND>(x, y)));
  r.push_back(mk<EQ>(mk<BREDOR>(y), op::bv::extract(0, 0, sel)));
  r.push_back(mk<OR>(mk<TRUE>(f), mk<FALSE>(f), mk<XOR>(b, b)));
  r.push_back(mk<EQ>(st, op::array::store(arr, y, x))); // array-sorted =
  r.push_back(s); // a root that is also an inner node
  return r;
}

void testRoundTrip() {
  ExprFactory f;
  std::vector<Expr> in = zoo(f);
  Arena A;
  ExprBridge B(A, f);
  std::string text;
  llvm::raw_string_ostream os(text);
  ArenaLog log(os);
  log.setNames(&B);
  A.setLog(&log);
  for (const Expr &e : in)
    B.importRoot(e);
  VERIFY(A);
  // memoized: importing again makes nothing
  uint32_t n = A.size();
  for (const Expr &e : in)
    B.import(e);
  CHECK(A.size() == n, "re-import made nodes");
  // the shared sum is one node used by several parents
  NodeId s = B.import(in.back());
  CHECK(A.op(s) == Op::BAdd && A.fanout(s) >= 4,
        "shared x + y: fanout " << A.fanout(s));
  std::vector<Expr> out = B.exportRoots();
  CHECK(out.size() == in.size(), "one Expr per root");
  for (size_t i = 0; i < in.size() && i < out.size(); ++i)
    CHECK(out[i].get() == in[i].get(), "root " << i << " is not identical");
  CHECK(B.stats().rebuilt == 0, "rebuilt " << B.stats().rebuilt);
  CHECK(B.stats().opaque > 0 && B.stats().atoms > 0,
        "the zoo has opaque nodes and atoms");
  CHECK(B.stats().fallback == 0, "fallbacks " << B.stats().fallback);
  // the wide numeral and the two 8-bit numerals as written
  uint64_t small;
  bool sawWide = false, sawNeg = false;
  for (uint32_t i = 0; i < A.size(); ++i) {
    NodeId id(i);
    if (A.op(id) != Op::Num)
      continue;
    if (!A.numSmall(id, small))
      sawWide = true;
    if (A.numValue(id) == mpz_class(-1L))
      sawNeg = true;
  }
  CHECK(sawWide && sawNeg, "wide and as-written numerals");
  // the log closes with q, in = out
  os.flush();
  llvm::StringRef t(text);
  t = t.rtrim();
  llvm::StringRef last = t.substr(t.rfind('\n') + 1);
  CHECK(last.starts_with("{\"t\":\"q\""), "log ends with q: " << last);
  // sorts: a select's sort is resolved on demand; a constant's is declared
  NodeId sel;
  for (uint32_t i = 0; i < A.size(); ++i)
    if (A.op(NodeId(i)) == Op::Opaque &&
        B.opaqueName(A.param(NodeId(i))) == "select")
      sel = NodeId(i);
  CHECK(sel.valid() && B.resolveSort(sel) == Sort::bv(8), "select sort");
  llvm::outs() << "test: roundtrip ok\n";
}

/// The users of n as (user, slot), in use-list order.
std::vector<std::pair<uint32_t, uint32_t>> usersOf(const Arena &A, NodeId n) {
  std::vector<std::pair<uint32_t, uint32_t>> r;
  for (auto [u, slot] : A.users(n))
    r.push_back({u.v, slot});
  return r;
}

void testUses() {
  ExprFactory f;
  Expr x = bv(f, "x", 8), y = bv(f, "y", 8), z = bv(f, "z", 8);
  Expr s = mk<BADD>(x, y);
  Expr p = mk<BMUL>(s, z), q = mk<BAND>(s, x, s);
  Arena A;
  A.setParanoid(true);
  ExprBridge B(A, f);
  B.importRoot(p);
  B.importRoot(q);
  NodeId ns = B.import(s), np = B.import(p), nq = B.import(q), nx = B.import(x),
         ny = B.import(y);
  CHECK(A.fanout(ns) == 3, "s: one edge from p, two from q");
  CHECK(A.fanout(nx) == 2, "x: s and q");
  CHECK(usersOf(A, ns).size() == 3, "use list of s has three edges");
  NodeId t = A.mkApp(Op::BAdd, {ny, nx});
  CHECK(A.fanout(t) == 0, "a new node has no use");
  A.replace(ns, t, Reason(Rule("bv.comm")));
  VERIFY(A);
  CHECK(A.fanout(ns) == 0 && A.alive(ns), "s stays live, unused");
  CHECK(A.fanout(t) == 3, "t took the three edges");
  CHECK(A.arg(np, 0) == t && A.arg(nq, 0) == t && A.arg(nq, 2) == t,
        "edges patched in place");
  unsigned seenQ = 0;
  for (auto [u, slot] : usersOf(A, t)) {
    CHECK(A.arg(NodeId(u), slot) == t, "use entry names its slot");
    seenQ += u == nq.v;
  }
  CHECK(seenQ == 2, "q uses t twice");
  A.collect(ns); // s goes; x and y stay (t uses them)
  CHECK(!A.alive(ns) && A.alive(nx) && A.alive(ny), "collect: s only");
  CHECK(A.fanout(nx) == 2 && A.fanout(ny) == 1, "fanouts after collect");
  VERIFY(A);
  // kill of an unused candidate and its MFFC
  NodeId c = A.mkApp(Op::BSub, {A.mkApp(Op::BNot, {nx}), ny});
  NodeId notx = A.arg(c, 0);
  A.collect(c);
  CHECK(!A.alive(c) && !A.alive(notx), "collect kills the MFFC");
  CHECK(A.fanout(nx) == 2 && A.fanout(ny) == 1, "fanouts restored");
  VERIFY(A);
  // import does not look up: an Expr of the patched p's structure is a new
  // node, which hashcons merges into p (the smaller key)
  NodeId np2 = B.import(mk<BMUL>(mk<BADD>(y, x), z));
  CHECK(np2 != np, "import makes a new node");
  CHECK(A.hashcons() == 2, "hashcons: y + x and its product");
  CHECK(!A.alive(np2) && A.find(np2) == np, "the new node forwards to p");
  VERIFY(A);
  std::vector<Expr> out = B.exportRoots();
  CHECK(out[0] == mk<BMUL>(mk<BADD>(y, x), z), "export of p after replace");
  CHECK(out[1] == mk<BAND>(mk<BADD>(y, x), x, mk<BADD>(y, x)),
        "export of q after replace");
  {
    // a dying node with a repeated argument is killed once
    Arena D;
    NodeId a = D.mkNum(mpz_class(1L), 8);
    D.addRoot(a); // stays
    NodeId ss = D.mkApp(Op::BNot, {a});
    NodeId tt = D.mkApp(Op::BAnd, {ss, ss});
    uint64_t before = D.numAlive();
    D.collect(tt);
    CHECK(before - D.numAlive() == 2, "collect of x & x kills it and x once");
    VERIFY(D);
  }
  {
    // the dying closure: and(c, k), c = (x = (a + b) + d), k uses a + b.
    // a + b is held by k, which is not dying, so it is not dying; once k
    // is gone only the dying t holds it, and it dies with its arguments;
    // a new user outside a speculation makes it live again
    Arena D;
    auto atom = [&](uint64_t i) { return D.mk(Op::Atom, Sort::bv(8), i, {}); };
    NodeId x = atom(0), a = atom(1), b = atom(2), d = atom(3), z = atom(4),
           y = atom(5);
    NodeId ab = D.mkApp(Op::BAdd, {a, b});
    NodeId t = D.mkApp(Op::BAdd, {ab, d});
    NodeId c = D.mkApp(Op::Eq, {x, t});
    NodeId k = D.mkApp(Op::Eq, {ab, y});
    NodeId root = D.mkApp(Op::And, {c, k});
    D.addRoot(root);
    VERIFY(D);
    std::vector<NodeId> mffc = {c, t, x, d};
    D.setDying(mffc, nullptr);
    CHECK(D.dying(x) && D.dying(t) && D.dying(c), "the definition is dying");
    CHECK(!D.dying(ab) && D.fanout(ab) == 1, "a + b is held by k");
    VERIFY(D);
    NodeId k2 = D.mkApp(Op::Eq, {z, y});
    D.replace(k, k2, Reason(kTest));
    D.collect(k);
    CHECK(D.dying(ab) && D.dying(a) && D.dying(b),
          "a + b and its arguments die with k");
    CHECK(D.fanout(ab) == 0 && D.fanout(a) == 0, "dying: no counted use");
    VERIFY(D);
    NodeId ab2 = D.mkAppShared(Op::BAdd, {a, b});
    CHECK(ab2 == ab, "the hit is a + b");
    NodeId u = D.mkApp(Op::BNot, {ab});
    CHECK(!D.dying(ab) && !D.dying(a) && !D.dying(b),
          "a user not dying revives a + b and its arguments");
    CHECK(D.alive(u) && D.fanout(ab) == 1, "a + b is used by u");
    VERIFY(D);
    D.clearDying();
    VERIFY(D);
  }
  llvm::outs() << "test: uses ok\n";
}

Expr synth(ExprFactory &f, unsigned n);

void testHashcons() {
  // an import of hash-consed Expr: hashcons is a check that finds nothing
  {
    ExprFactory f;
    std::vector<Expr> in = zoo(f);
    in.push_back(synth(f, 3000));
    Arena A;
    ExprBridge B(A, f);
    for (const Expr &e : in)
      B.importRoot(e);
    CHECK(A.hashcons() == 0, "hash-consed input: nothing to merge");
    CHECK(A.stats().merges == 0 && A.stats().kills == 0, "no merge, no x");
    VERIFY(A);
  }
  ExprFactory f;
  Expr x = bv(f, "x", 8), y = bv(f, "y", 8);
  Expr a = mk<BADD>(x, y), b = mk<BADD>(y, x);
  Expr u = mk<BNOT>(a), v = mk<BNOT>(b);
  Expr r = mk<BAND>(u, v), w = mk<BAND>(v, v);
  Arena A;
  A.setParanoid(true);
  ExprBridge B(A, f);
  std::string text;
  llvm::raw_string_ostream os(text);
  ArenaLog log(os);
  log.setNames(&B);
  A.setLog(&log);
  B.importRoot(w); // root 0
  B.importRoot(r); // root 1
  B.importRoot(u); // root 2
  NodeId na = B.import(a), nb = B.import(b), nu = B.import(u), nv = B.import(v),
         nr = B.import(r), nw = B.import(w);
  CHECK(nv.v < nu.v && nw.v < nr.v, "import order");
  size_t before = text.size();
  A.replace(na, nb, Reason(kTest));
  // replace does not merge: u = ~b is now a second node of v's structure
  CHECK(A.alive(nu) && A.alive(nr) && A.stats().merges == 0,
        "replace leaves the duplicates");
  VERIFY(A);
  // u = ~b merges into v (smaller id), then r = v & v into w
  CHECK(A.hashcons() == 2, "two merges: " << A.stats().merges);
  VERIFY(A);
  CHECK(!A.alive(nu) && !A.alive(nr), "u and r merged away");
  CHECK(A.find(nu) == nv && A.find(nr) == nw, "absorbed nodes forward");
  CHECK(A.root(0) == nw && A.root(1) == nw && A.root(2) == nv,
        "roots follow the merges");
  CHECK(A.rootAtStart(1) == nr && A.rootAtStart(2) == nu, "roots at start");
  CHECK(A.fanout(nw) == 2 && A.fanout(nv) == 3,
        "fanouts: w = two roots; v = two edges of w + root 2");
  CHECK(A.hashcons() == 0, "a fixpoint: the second pass finds nothing");
  os.flush();
  llvm::StringRef steps = llvm::StringRef(text).substr(before);
  CHECK(steps.count("\"t\":\"e\"") == 1, "one e");
  CHECK(steps.count("\"t\":\"x\"") == 2, "one x per merged node");
  CHECK(steps.count("\"t\":\"d\"") == 0, "patching defines nothing");
  // a merge's x names its survivor ("into"), in class order: u first
  const std::string xu = "{\"t\":\"x\",\"id\":" + std::to_string(nu.v) +
                         ",\"into\":" + std::to_string(nv.v) + "}";
  const std::string xr = "{\"t\":\"x\",\"id\":" + std::to_string(nr.v) +
                         ",\"into\":" + std::to_string(nw.v) + "}";
  CHECK(steps.find(xu) != llvm::StringRef::npos &&
            steps.find(xr) != llvm::StringRef::npos,
        "merge x records name the survivor: " << steps);
  CHECK(steps.find(xu) < steps.find(xr), "arguments' merges are logged first");
  std::vector<Expr> out = B.exportRoots();
  CHECK(out[0] == w && out[1] == w && out[2] == v, "export after merges");
  CHECK(llvm::StringRef(text).rtrim().ends_with(
            "{\"t\":\"q\",\"in\":[" + std::to_string(nw.v) + "," +
            std::to_string(nr.v) + "," + std::to_string(nu.v) + "],\"out\":[" +
            std::to_string(nw.v) + "," + std::to_string(nw.v) + "," +
            std::to_string(nv.v) + "]}"),
        "q names the roots at start and now");
  // a survivor that a replace forwarded loses to one that it did not
  {
    Arena C;
    NodeId p = C.mkNum(mpz_class(1L), 8), q = C.mkNum(mpz_class(2L), 8);
    NodeId s1 = C.mkApp(Op::BAdd, {p, q});
    NodeId t = C.mkApp(Op::BSub, {p, q});
    C.addRoot(t);
    C.replace(s1, t, Reason(kTest)); // s1 forwards to t, unused
    NodeId s2 = C.mkApp(Op::BAdd, {p, q});
    C.addRoot(s2);
    CHECK(C.hashcons() == 1 && C.alive(s2) && !C.alive(s1),
          "the forwarded node is absorbed, not revived");
    CHECK(C.find(s1) == t, "and keeps its forward");
    VERIFY(C);
  }
  llvm::outs() << "test: hashcons ok\n";
}

void testShared() {
  ExprFactory f;
  Expr x = bv(f, "x", 8), y = bv(f, "y", 8), z = bv(f, "z", 8);
  Arena A;
  ExprBridge B(A, f);
  Expr p = mk<BMUL>(mk<BADD>(x, y), z);
  B.importRoot(p);
  NodeId nx = B.import(x), ny = B.import(y), nz = B.import(z),
         ns = B.import(mk<BADD>(x, y)), np = B.import(p);
  NodeId t = A.mkApp(Op::BAdd, {ny, nx});
  A.replace(ns, t, Reason(kTest));
  // the patched p is found under its new structure, not under the old
  CHECK(A.mkAppShared(Op::BMul, {t, nz}) == np, "mkShared finds patched p");
  uint32_t made = uint32_t(A.stats().made);
  NodeId old = A.mkAppShared(Op::BMul, {ns, nz});
  CHECK(old != np && A.stats().made == made + 1,
        "the old structure is a new node");
  CHECK(A.mkApp(Op::BMul, {t, nz}) != np, "mk does not look up");
  // leaves: imported numerals and atoms are found once the index is built
  NodeId one = A.mkNum(mpz_class(1L), 8);
  CHECK(A.mkNumShared(mpz_class(1L), 8) == one, "numeral found");
  CHECK(A.mkNumShared(mpz_class(1L), 16) != one, "the width is the key");
  CHECK(A.mkBool(true) == A.mkBool(true), "true is one node");
  NodeId two = A.mkNum(mpz_class(2L), 8); // after the index: recorded
  CHECK(A.mkNumShared(mpz_class(2L), 8) == two, "later leaf found");
  A.collect(two);
  NodeId two2 = A.mkNumShared(mpz_class(2L), 8);
  CHECK(two2 != two && A.alive(two2), "a killed leaf is not found");
  VERIFY(A);
  {
    // a leaf whose index entry went stale: another live leaf of the key is
    // found, not duplicated (replaced entry, then killed entry)
    Arena L;
    NodeId a0 = L.mk(Op::Atom, Sort::bv(8), 7, {});
    NodeId a1 = L.mk(Op::Atom, Sort::bv(8), 7, {});
    NodeId a2 = L.mk(Op::Atom, Sort::bv(8), 7, {});
    NodeId k = L.mkNum(mpz_class(1L), 8);
    NodeId b = L.mkApp(Op::BNot, {k});
    CHECK(L.mkShared(Op::Atom, Sort::bv(8), 7, {}) == a0, "index -> a0");
    L.replace(a0, b, Reason(kTest));
    NodeId h = L.mkShared(Op::Atom, Sort::bv(8), 7, {});
    CHECK(h == a1, "replaced entry: the other leaf is found " << h.v);
    L.collect(a1);
    h = L.mkShared(Op::Atom, Sort::bv(8), 7, {});
    CHECK(h == a2, "killed entry: the other leaf is found " << h.v);
    VERIFY(L);
  }
  {
    // mkShared does not revive a replaced node
    Arena R;
    NodeId p = R.mkNum(mpz_class(1L), 8), q = R.mkNum(mpz_class(2L), 8);
    NodeId s = R.mkApp(Op::BAdd, {p, q}), t = R.mkApp(Op::BSub, {p, q});
    R.addRoot(t);
    R.replace(s, t, Reason(kTest));
    NodeId h = R.mkAppShared(Op::BAdd, {p, q});
    CHECK(h != s && R.find(h) == h, "a replaced node is not returned");
    NodeId h2 = R.mkAppShared(Op::BAdd, {p, q});
    CHECK(h2 == h, "the new node is then shared");
    VERIFY(R);
  }
  std::vector<NodeId> leaves;
  for (int i = 0; i < 300; ++i)
    leaves.push_back(A.mkNum(mpz_class(long(i)), 8)); // distinct numerals
  NodeId acc = leaves[0];
  for (int i = 1; i < 300; ++i)
    acc = A.mkApp(Op::BAdd, {acc, leaves[i]});
  A.addRoot(acc);
  for (int i = 1; i < 300; i += 7)
    A.replace(leaves[i], leaves[i - 1], Reason(kTest));
  VERIFY(A);
  A.hashcons();
  VERIFY(A);
  CHECK(A.hashcons() == 0, "fixpoint");
  llvm::outs() << "test: shared ok\n";
}

// find without make (Arena::lookupShared / lookupNum) and cone tracking
// (coneClean / cleanCone), docs/design/Arena.md, "Dry-run estimators"
void testLookupCone() {
  Arena A;
  NodeId x = A.mk(Op::Atom, Sort::bv(8), 0, {});
  NodeId y = A.mk(Op::Atom, Sort::bv(8), 1, {});
  NodeId z = A.mk(Op::Atom, Sort::bv(8), 2, {});
  NodeId s = A.mkApp(Op::BAdd, {x, y});
  NodeId u = A.mkApp(Op::BMul, {s, z});
  NodeId v = A.mkApp(Op::BMul, {z, z});
  A.addRoot(u);
  A.addRoot(v);
  const uint32_t size = A.size();
  const uint64_t made = A.stats().made;
  CHECK(A.lookupShared(Op::BAdd, Sort::bv(8), 0, {x, y}) == s,
        "lookup finds a node");
  CHECK(!A.lookupShared(Op::BAdd, Sort::bv(8), 0, {y, x}).valid(),
        "lookup of a structure that does not exist finds none");
  CHECK(!A.lookupNum(mpz_class(3L), 8).valid(), "no numeral 3");
  CHECK(!A.lookupNum(mpz_class("123456789012345678901234567890"), 128).valid(),
        "no wide numeral");
  CHECK(A.size() == size && A.stats().made == made, "lookup makes nothing");
  NodeId three = A.mkNumShared(mpz_class(3L), 8);
  CHECK(A.lookupNum(mpz_class(3L), 8) == three, "numeral found");
  CHECK(A.lookupShared(Op::BAdd, Sort::bv(8), 0, {x, y}) ==
            A.mkShared(Op::BAdd, Sort::bv(8), 0, {x, y}),
        "lookup is mkShared's search");
  // cone tracking: new nodes are not clean; cleanCone cleans the cone; a
  // patch below marks the patched user and everything above it, nothing
  // beside it
  CHECK(!A.coneClean(u), "a new node is not clean");
  A.cleanCone(u);
  A.cleanCone(v);
  CHECK(A.coneClean(u) && A.coneClean(s) && A.coneClean(x) && A.coneClean(v),
        "cleaned");
  NodeId t = A.mkApp(Op::BAdd, {y, x});
  A.replace(s, t, Reason(kTest));
  CHECK(!A.coneClean(u), "a patch below u marks u");
  CHECK(A.coneClean(v) && A.coneClean(x), "nodes beside or below stay clean");
  A.cleanCone(u);
  CHECK(A.coneClean(u) && A.coneClean(t), "cleaned again");
  // a node made over x changes x's fanout, not the structure of u's cone
  A.addRoot(A.mkApp(Op::BNot, {x}));
  CHECK(A.coneClean(u), "a new user of x leaves u clean");
  VERIFY(A);
  llvm::outs() << "test: lookup-cone ok\n";
}

void testMemo() {
  ExprFactory f;
  Expr x = bv(f, "x", 8), y = bv(f, "y", 8), z = bv(f, "z", 8);
  Expr s = mk<BADD>(x, y), s2 = mk<BADD>(y, x);
  Arena A;
  A.setParanoid(true);
  ExprBridge B(A, f);
  B.importRoot(mk<BMUL>(s, z));
  NodeId ns = B.import(s), nx = B.import(x), ny = B.import(y);
  // after replace(s, t): a new parent of s's Expr links to t, not to s
  NodeId t = A.mkApp(Op::BAdd, {ny, nx});
  A.replace(ns, t, Reason(kTest));
  NodeId q = B.import(mk<BSUB>(s, z));
  CHECK(A.arg(q, 0) == t, "import after replace links to the replacement");
  CHECK(B.import(s) == t, "the Expr itself answers with the replacement");
  // after replace and collect of s: still the replacement
  A.collect(ns);
  CHECK(B.import(mk<BUDIV>(s, z)) != NodeId() &&
            A.arg(B.import(mk<BUDIV>(s, z)), 0) == t,
        "import after replace + collect links to the replacement");
  VERIFY(A);
  // after a hashcons merge: the survivor (y + x imported is t's duplicate)
  NodeId n2 = B.import(s2);
  CHECK(n2 != t, "import does not look up");
  CHECK(A.hashcons() >= 1 && !A.alive(n2), "y + x merged into t");
  NodeId r = B.import(mk<BNEG>(s2));
  CHECK(A.arg(r, 0) == t, "import after a merge links to the survivor");
  VERIFY(A);
  // after collect (no replace): a killed node is a miss, imported anew
  Expr e = mk<BNOT>(mk<BAND>(x, z));
  NodeId ne = B.import(e);
  A.collect(ne);
  CHECK(!A.alive(ne), "collected");
  NodeId p = B.import(mk<BNEG>(e));
  NodeId ne2 = A.arg(p, 0);
  CHECK(ne2 != ne && A.alive(ne2) && A.op(ne2) == Op::BNot,
        "a collected node is imported again");
  CHECK(B.import(e) == ne2, "and memoized again");
  VERIFY(A);
  A.addRoot(q);
  A.addRoot(p);
  std::vector<Expr> out = B.exportRoots();
  CHECK(out[0] == mk<BMUL>(s2, z), "export of the first root");
  CHECK(out[1] == mk<BSUB>(s2, z), "export of the parent made after replace");
  CHECK(out[2] == mk<BNEG>(e), "export of the re-imported node");
  llvm::outs() << "test: memo ok\n";
}

void testGuards() {
  ExprFactory f;
  Arena A;
  NodeId x = A.mkNum(mpz_class(1L), 8), y = A.mkNum(mpz_class(2L), 8);
  NodeId u = A.mkApp(Op::BNot, {x});
  NodeId w = A.mkApp(Op::BAdd, {u, y});
  A.addRoot(w);
  CHECK(A.rank(x) == 0 && A.rank(u) == 1 && A.rank(w) == 2, "ranks at mk");
  // a deeper replacement raises the users' ranks (no cycle: no walk needed
  // to accept it beyond the nodes above rank(x))
  NodeId d = y;
  for (int i = 0; i < 5; ++i)
    d = A.mkApp(Op::BNeg, {d});
  A.replace(x, d, Reason(kTest));
  CHECK(A.rank(u) == 6 && A.rank(w) == 7, "users raised: " << A.rank(w));
  VERIFY(A);
  // a shallower one leaves them (ranks are upper bounds after a patch)
  NodeId z = A.mkNum(mpz_class(3L), 8);
  A.replace(d, z, Reason(kTest));
  CHECK(A.rank(w) == 7, "never lowered");
  VERIFY(A);
  // sorts: an unknown side takes the known one; setSort follows forwards
  NodeId o1 = A.mk(Op::Opaque, Sort::unknown(), 0, {y});
  NodeId o2 = A.mk(Op::Opaque, Sort::unknown(), 1, {y});
  NodeId o3 = A.mk(Op::Opaque, Sort::unknown(), 2, {y});
  A.replace(o1, y, Reason(kTest));
  CHECK(A.sort(o1) == Sort::bv(8), "replace by a known sort");
  A.replace(o2, o3, Reason(kTest));
  A.setSort(o2, Sort::bv(8));
  CHECK(A.sort(o3) == Sort::bv(8), "setSort along the forward chain");
  VERIFY(A);
  // root slots: many roots on one node move together
  for (int i = 0; i < 50; ++i)
    A.addRoot(z);
  NodeId z2 = A.mkApp(Op::BAdd, {z, z});
  NodeId z3 = A.mkApp(Op::BSub, {z2, z});
  A.replace(z, A.mkNum(mpz_class(4L), 8), Reason(kTest));
  CHECK(A.root(5) == A.arg(z3, 1) && A.fanout(z) == 0, "roots moved");
  VERIFY(A);
  // the export memo lives across calls: exporting node by node costs each
  // node once
  {
    Arena C;
    ExprBridge B(C, f);
    for (const Expr &e : zoo(f))
      B.importRoot(e);
    for (uint32_t i = 0; i < C.size(); ++i)
      B.exportNode(NodeId(i));
    CHECK(B.stats().reused + B.stats().rebuilt == C.size(),
          "each node exported once: " << B.stats().reused);
    NodeId s = B.import(zoo(f).back());
    NodeId t = C.mkApp(Op::BAdd, {C.arg(s, 1), C.arg(s, 0)});
    Expr before = B.exportNode(C.root(0));
    C.replace(s, t, Reason(kTest));
    CHECK(B.exportNode(C.root(0)) != before, "a patch invalidates the memo");
  }
  {
    // the forward of a node that is replaced back is erased
    Arena G;
    NodeId gx = G.mkNum(mpz_class(1L), 8), gy = G.mkNum(mpz_class(2L), 8);
    NodeId ga = G.mkApp(Op::BAdd, {gx, gy}), gb = G.mkApp(Op::BSub, {gx, gy});
    G.addRoot(ga);
    G.replace(ga, gb, Reason(kTest));
    G.replace(gb, ga, Reason(kTest));
    CHECK(G.find(ga) == ga && G.find(gb) == ga, "replace back: no cycle");
    VERIFY(G);
  }
  llvm::outs() << "test: guards ok\n";
}

/// Random mk / replace / collect / hashcons on small arenas; verify() holds,
/// a second hashcons merges nothing, and find never returns a dead node.
void testFuzz(unsigned seeds) {
  unsigned bad = 0;
  for (unsigned seed = 0; seed < seeds && bad == 0; ++seed) {
    std::mt19937 rng(seed);
    Arena A;
    std::vector<NodeId> ns;
    for (int i = 0; i < 3; ++i) {
      ns.push_back(A.mkNum(mpz_class(long(i)), 8));
      if (i == 0)
        A.addRoot(ns.back());
    }
    auto rnd = [&](size_t n) { return size_t(rng() % n); };
    auto live = [&]() {
      NodeId x;
      do
        x = ns[rnd(ns.size())];
      while (!A.alive(x));
      return x;
    };
    auto fail = [&](const char *what, const std::string &v) {
      ++bad;
      CHECK(false, "fuzz seed " << seed << ": " << what << " " << v);
    };
    const Op ops[] = {Op::BAdd, Op::BSub, Op::BNot, Op::BAnd};
    unsigned N = 10 + rnd(40);
    for (unsigned i = 0; i < N && !bad; ++i) {
      Op op = ops[rnd(4)];
      NodeId n = op == Op::BNot ? A.mkApp(op, {live()})
                                : A.mkApp(op, {live(), live()});
      ns.push_back(n);
      if (rnd(4) == 0)
        A.addRoot(n);
      if (rnd(3) == 0) {
        NodeId a = live(), b = live();
        std::vector<NodeId> st{b};
        std::vector<char> seen(A.size(), 0);
        bool contains = false;
        while (!st.empty() && !contains) {
          NodeId m = st.back();
          st.pop_back();
          if (m == a)
            contains = true;
          else if (!seen[m.v]) {
            seen[m.v] = 1;
            for (NodeId c : A.args(m))
              st.push_back(c);
          }
        }
        if (a != b && !contains)
          A.replace(a, b, Reason(kTest));
      }
      if (rnd(7) == 0) {
        NodeId x = ns[rnd(ns.size())];
        if (A.alive(x) && A.fanout(x) == 0)
          A.collect(x);
      }
      if (rnd(10) == 0) {
        A.hashcons();
        if (A.hashcons() != 0)
          fail("hashcons not idempotent", "");
      }
      if (rnd(10) == 0) {
        NodeId x = live();
        if (A.arity(x) == 2)
          (void)A.mkAppShared(A.op(x), {A.arg(x, 0), A.arg(x, 1)});
      }
      if (rnd(2) == 0) {
        // term keys cached between patches (verify: a cached key is the
        // hash of its node over its current arguments); the order is
        // antisymmetric and transitive
        NodeId x = live(), y = live(), z = live();
        (void)A.termKey(x);
        if (A.termCompare(x, y) != -A.termCompare(y, x) ||
            (A.termLess(x, y) == A.termLess(y, x) && x != y))
          fail("term order not antisymmetric", "");
        const int cxy = A.termCompare(x, y), cyz = A.termCompare(y, z),
                  cxz = A.termCompare(x, z);
        if (cxy <= 0 && cyz <= 0 && (cxz > 0 || ((cxy | cyz) && !cxz)))
          fail("term order not transitive", "");
        if (A.termLess(x, y) && A.termLess(y, z) && !A.termLess(x, z))
          fail("termLess not transitive", "");
      }
      std::string v = A.verify();
      if (!v.empty())
        fail("verify", v);
    }
    A.hashcons();
    if (A.hashcons() != 0)
      fail("final hashcons not idempotent", "");
    // no two live nodes are congruent now: the term order tells every pair
    // apart
    for (uint32_t i = 0; i < A.size() && !bad; ++i)
      for (uint32_t j = i + 1; j < A.size() && !bad; ++j)
        if (A.alive(NodeId(i)) && A.alive(NodeId(j)) &&
            A.termCompare(NodeId(i), NodeId(j)) == 0)
          fail("two distinct terms compare equal", std::to_string(i));
    for (uint32_t i = 0; i < A.size(); ++i) {
      NodeId f = A.find(NodeId(i));
      if (f.valid() && !A.alive(f))
        fail("find returns a dead node", std::to_string(i));
    }
    std::string v = A.verify();
    if (!v.empty())
      fail("final verify", v);
  }
  llvm::outs() << "test: fuzz ok (" << seeds << " seeds)\n";
}

/// The structural index against the walk of the users (lookupByWalk) under a
/// random sequence of mk, mkShared, replace, collect, hashcons, setSort and
/// speculations (docs/design/Arena.md, "Structural index"). After each step,
/// verify() (which checks the index entry by entry) and lookups of the
/// current structures of live, killed and forwarded nodes, of permuted ones
/// and of random ones, inside a speculation too. \p drop: maintenance sites
/// to skip (Arena::IndexSite, a mutant); then check mode is on and every
/// disagreement stops the process with arena.index.
void testIndexFuzz(unsigned seeds, uint8_t drop = 0) {
  unsigned bad = 0, lookups = 0, hits = 0;
  for (unsigned seed = 0; seed < seeds && bad == 0; ++seed) {
    std::mt19937 rng(seed * 7919u + 17u);
    Arena A;
    if (drop) {
      A.dropIndexSites(drop);
      A.setCheckIndex(true);
    }
    auto rnd = [&](size_t n) { return size_t(rng() % n); };
    std::vector<NodeId> ns;
    for (unsigned i = 0; i < 3; ++i)
      ns.push_back(A.mk(Op::Atom, Sort::bv(8), i, {}));
    ns.push_back(A.mkNum(mpz_class(1L), 8));
    A.addRoot(ns[0]);
    auto fail = [&](const char *what, const std::string &v) {
      ++bad;
      // a mutant: stop as check mode does (verify's index findings start
      // with "index:")
      const bool indexKind = !std::strcmp(what, "index and walk differ") ||
                             llvm::StringRef(v).starts_with("index:");
      if (drop)
        fatalArena(indexKind ? "index" : "verify", std::string(what) + " " + v);
      CHECK(false, "index fuzz seed " << seed << ": " << what << " " << v);
    };
    auto live = [&]() {
      NodeId x;
      do
        x = ns[rnd(ns.size())];
      while (!A.alive(x) || (!A.inSpeculation() && A.tentative(x)));
      return x;
    };
    // a structure: an operator over live bv8 arguments (Opaque: any sort)
    struct Shape {
      Op op;
      Sort s;
      uint64_t param;
      llvm::SmallVector<NodeId, 3> args;
    };
    auto bv8 = [&]() {
      NodeId x;
      do
        x = live();
      while (A.sort(x) != Sort::bv(8));
      return x;
    };
    auto shape = [&]() {
      Shape sh{Op::BAdd, Sort::bv(8), 0, {}};
      switch (rnd(5)) {
      case 0:
        sh.op = Op::BNot;
        sh.args = {bv8()};
        break;
      case 1:
        sh.op = Op::BAdd;
        sh.args = {bv8(), bv8()};
        if (rnd(3) == 0)
          sh.args.push_back(bv8());
        break;
      case 2:
        sh.op = Op::BAnd;
        sh.args = {bv8(), bv8()};
        break;
      case 3:
        sh.op = Op::Opaque; // foreign: the sort is not in the key
        sh.s = Sort::unknown();
        sh.param = rnd(2);
        sh.args = {bv8()};
        break;
      default:
        sh.op = Op::Ite;
        sh.args = {A.mkBool(rnd(2)), bv8(), bv8()};
        break;
      }
      return sh;
    };
    auto probe = [&](Op op, Sort s, uint64_t param, llvm::ArrayRef<NodeId> as) {
      for (NodeId a : as)
        if (!A.alive(a))
          return; // lookups need live arguments
      ++lookups;
      NodeId x = A.lookupShared(op, s, param, as),
             w = A.lookupByWalk(op, s, param, as);
      hits += x.valid();
      if (x != w)
        fail("index and walk differ",
             std::to_string(x.v) + " vs " + std::to_string(w.v));
    };
    auto probeNode = [&](NodeId n) {
      if (A.arity(n) == 0)
        return;
      llvm::SmallVector<NodeId, 3> as(A.args(n).begin(), A.args(n).end());
      probe(A.op(n), A.sort(n), A.param(n), as);
      std::reverse(as.begin(), as.end());
      probe(A.op(n), A.sort(n), A.param(n), as);
    };
    auto probes = [&]() {
      for (unsigned k = 0; k < 6; ++k) {
        probeNode(ns[rnd(ns.size())]); // live, killed or forwarded
        Shape sh = shape();
        probe(sh.op, sh.s, sh.param, sh.args);
      }
      std::string v = A.verify();
      if (!v.empty())
        fail("verify", v);
    };
    auto make = [&](bool shared) {
      Shape sh = shape();
      ns.push_back(shared ? A.mkShared(sh.op, sh.s, sh.param, sh.args)
                          : A.mk(sh.op, sh.s, sh.param, sh.args));
    };
    // the first lookup builds the index; some steps run before it
    const unsigned steps = 20 + rnd(60), buildAt = rnd(10);
    for (unsigned i = 0; i < steps && !bad; ++i) {
      make(rnd(3) == 0);
      if (rnd(4) == 0)
        A.addRoot(ns.back());
      if (rnd(3) == 0) {
        // replace without a cycle: b's cone must not hold a
        NodeId a = live(), b = live();
        if (a != b && A.sort(a) == A.sort(b) && A.rank(b) <= A.rank(a))
          A.replace(a, b, Reason(kTest));
      }
      if (rnd(6) == 0) {
        NodeId x = ns[rnd(ns.size())];
        if (A.alive(x) && A.fanout(x) == 0)
          A.collect(x);
      }
      if (rnd(8) == 0)
        A.hashcons();
      if (rnd(8) == 0) {
        NodeId x = ns[rnd(ns.size())];
        if (A.alive(x) && A.op(x) == Op::Opaque && !A.sort(x).known())
          A.setSort(x, Sort::bv(8));
      }
      if (rnd(5) == 0) {
        Arena::Speculation spec(A);
        const size_t before = ns.size();
        for (unsigned k = 0, m = 1 + unsigned(rnd(4)); k < m; ++k)
          make(rnd(2) == 0);
        if (i >= buildAt)
          probes();
        if (rnd(2) == 0) {
          spec.commit({ns.back()});
          if (rnd(2) == 0)
            A.addRoot(ns.back());
          // the dropped nodes after the last kept one gave their rows back;
          // the others stay in ns, killed
          ns.erase(std::remove_if(ns.begin(), ns.end(),
                                  [&](NodeId x) { return x.v >= A.size(); }),
                   ns.end());
        } else {
          // rejected: its rows are given back, the ids will be reused
          spec.reject();
          ns.resize(before);
        }
      }
      if (i >= buildAt)
        probes();
    }
  }
  llvm::outs() << "test: index-fuzz ok (" << seeds << " seeds, " << lookups
               << " lookups, " << hits << " hits)\n";
}

/// A rejected speculation gives its rows back (docs/design/Arena.md,
/// "Speculation"): under a random sequence of mk, mkShared, replace,
/// collect, hashcons and committed speculations, every rejected
/// speculation (numerals small and wide, leaves, nodes over existing and
/// tentative nodes, term keys of new leaves, kills of new nodes) leaves the
/// arena's state() exactly as before it, and verify() holds; a committed
/// one gives back the rows of its dropped nodes after the last kept one
/// (verify). \p drop: restores to skip (Arena::TruncSite, a mutant); then
/// the first difference stops the process with arena.truncate.
void testTruncFuzz(unsigned seeds, uint16_t drop = 0) {
  unsigned bad = 0, rejects = 0, given = 0;
  for (unsigned seed = 0; seed < seeds && bad == 0; ++seed) {
    std::mt19937 rng(seed * 104729u + 3u);
    Arena A;
    A.dropTruncSites(drop);
    auto rnd = [&](size_t n) { return size_t(rng() % n); };
    std::vector<NodeId> ns;
    for (unsigned i = 0; i < 3; ++i)
      ns.push_back(A.mk(Op::Atom, Sort::bv(8), i, {}));
    ns.push_back(A.mkNum(mpz_class(1L), 8));
    A.addRoot(ns[0]);
    auto fail = [&](const char *what, const std::string &v) {
      ++bad;
      if (drop)
        fatalArena("truncate", std::string(what) + " " + v);
      CHECK(false, "trunc fuzz seed " << seed << ": " << what << " " << v);
    };
    auto live = [&]() {
      NodeId x;
      do
        x = ns[rnd(ns.size())];
      while (!A.alive(x) || A.sort(x) != Sort::bv(8) ||
             (!A.inSpeculation() && A.tentative(x)));
      return x;
    };
    auto num = [&]() {
      // small, or wide: interned in the table of values
      mpz_class v(long(rnd(5)));
      if (rnd(3) == 0) {
        v = (mpz_class(1L) << (70 + unsigned(rnd(3)))) +
            mpz_class(long(rnd(4)));
      }
      return v;
    };
    auto make = [&]() {
      switch (rnd(8)) {
      case 0:
        return A.mkNum(num(), 8);
      case 1:
        return A.mkNumShared(num(), 8);
      case 2:
        return A.mk(Op::Atom, Sort::bv(8), rnd(3), {});
      case 3:
        return A.mkApp(Op::BNot, {live()});
      case 4:
        return A.mkAppShared(Op::BAdd, {live(), live()});
      case 5:
        return A.mkApp(Op::BAnd, {live(), live(), live()});
      default:
        return A.mkAppShared(Op::BXor, {live(), live()});
      }
    };
    // both lookup tables built: a speculation does not build them
    (void)A.mkBool(true);
    (void)A.lookupShared(Op::BNot, Sort::bv(8), 0, {ns[1]});
    const unsigned steps = 20 + unsigned(rnd(60));
    for (unsigned i = 0; i < steps && !bad; ++i) {
      ns.push_back(rnd(2) ? make() : A.mk(Op::BNeg, Sort::bv(8), 0, {live()}));
      if (rnd(4) == 0)
        A.addRoot(ns.back());
      if (rnd(3) == 0) {
        NodeId a = live(), b = live();
        if (a != b && A.rank(b) <= A.rank(a))
          A.replace(a, b, Reason(kTest));
      }
      if (rnd(6) == 0) {
        NodeId x = ns[rnd(ns.size())];
        if (A.alive(x) && A.fanout(x) == 0)
          A.collect(x);
      }
      if (rnd(8) == 0)
        A.hashcons();
      if (rnd(3) != 0)
        continue;
      const std::string before = A.state();
      const size_t mark = ns.size();
      bool keep = rnd(3) == 0;
      {
        Arena::Speculation spec(A);
        for (unsigned k = 0, m = 1 + unsigned(rnd(6)); k < m; ++k) {
          NodeId x = make();
          ns.push_back(x);
          if (A.tentative(x) && A.arity(x) == 0 && rnd(2))
            (void)A.termKey(x); // a new leaf's identity column
          if (rnd(5) == 0) {
            NodeId y = ns[mark + rnd(ns.size() - mark)];
            if (A.alive(y) && A.tentative(y) && A.fanout(y) == 0)
              A.collect(y);
          }
        }
        NodeId last = ns.back();
        if (keep && A.alive(last)) {
          const uint32_t rows = A.size();
          spec.commit({last});
          given += rows - A.size();
        } else {
          keep = false;
          if (rnd(2))
            spec.reject();
          // else: the destructor rejects
        }
      }
      if (!keep) {
        ++rejects;
        ns.resize(mark);
        const std::string after = A.state();
        if (after != before) {
          size_t at = 0;
          while (at < after.size() && at < before.size() &&
                 after[at] == before[at])
            ++at;
          const size_t line = before.rfind('\n', at);
          fail("a rejected speculation changed the arena at",
               before.substr(line == std::string::npos ? 0 : line + 1, 80) +
                   " / " +
                   after.substr(line == std::string::npos ? 0 : line + 1, 80));
        }
      } else {
        ns.erase(std::remove_if(ns.begin(), ns.end(),
                                [&](NodeId x) { return x.v >= A.size(); }),
                 ns.end());
      }
      std::string v = A.verify();
      if (!v.empty())
        fail("verify", v);
    }
  }
  llvm::outs() << "test: trunc-fuzz ok (" << seeds << " seeds, " << rejects
               << " rejected, " << given << " rows given back by commits)\n";
}

/// The live committed nodes in the term order.
std::vector<NodeId> byTermOrder(const Arena &A) {
  std::vector<NodeId> ns;
  for (uint32_t i = 0; i < A.size(); ++i)
    if (A.alive(NodeId(i)) && !A.tentative(NodeId(i)))
      ns.push_back(NodeId(i));
  std::sort(ns.begin(), ns.end(),
            [&](NodeId a, NodeId b) { return A.termLess(a, b); });
  return ns;
}

/// The live nodes' structures in the term order, printed (ids differ
/// between arenas; structures do not).
std::string structureByKey(const Arena &A, ExprBridge &B) {
  std::string s;
  llvm::raw_string_ostream os(s);
  for (NodeId n : byTermOrder(A)) {
    std::ostringstream e;
    e << *B.exportNode(n);
    os << e.str() << "\n";
  }
  return os.str();
}

void testNoTrace() {
  ExprFactory f;
  std::vector<Expr> in = zoo(f);
  Arena A;
  A.setParanoid(true);
  ExprBridge B(A, f);
  for (const Expr &e : in)
    B.importRoot(e);
  std::vector<uint64_t> keys;
  for (uint32_t i = 0; i < A.size(); ++i)
    keys.push_back(A.termKey(NodeId(i)));
  const uint32_t alive = A.numAlive();
  NodeId s = B.import(in.back()); // x + y
  NodeId x = A.arg(s, 0), y = A.arg(s, 1);
  {
    Arena::Speculation spec(A);
    // candidates: new nodes, a hit on an existing node, a deep cone
    NodeId c1 = A.mkApp(Op::BAdd, {y, x});
    NodeId hit = A.mkAppShared(Op::BAdd, {x, y});
    CHECK(hit == s && !A.tentative(hit), "a hit is the existing node");
    NodeId c2 = A.mkApp(Op::BMul, {c1, A.mkNum(mpz_class(3L), 8)});
    NodeId c3 = A.mkApp(Op::Concat, {c2, hit});
    CHECK(A.tentative(c1) && A.tentative(c3), "candidates are tentative");
    CHECK(A.termCompare(c1, s) != 0 && A.termKey(c3) != 0,
          "candidates have term keys of their own");
    spec.reject();
  }
  VERIFY(A);
  CHECK(A.numAlive() == alive, "reject removes every candidate");
  for (uint32_t i = 0; i < keys.size(); ++i)
    if (A.alive(NodeId(i)))
      CHECK(A.termKey(NodeId(i)) == keys[i], "key of " << i << " changed");
  {
    Arena::Speculation spec(A); // dropped without commit: rejected
    A.mkApp(Op::BSub, {x, y});
  }
  CHECK(A.numAlive() == alive, "destructor rejects");
  std::vector<Expr> out = B.exportRoots();
  for (size_t i = 0; i < in.size(); ++i)
    CHECK(out[i].get() == in[i].get(), "root " << i << " changed");

  // keys after a rejected speculation and a committed one order nodes as a
  // run without the rejected work does
  auto run = [&](bool junk, std::string &shape) {
    ExprFactory g;
    std::vector<Expr> roots = zoo(g);
    Arena C;
    ExprBridge D(C, g);
    for (const Expr &e : roots)
      D.importRoot(e);
    NodeId s2 = D.import(roots.back());
    NodeId x2 = C.arg(s2, 0), y2 = C.arg(s2, 1);
    if (junk) {
      Arena::Speculation spec(C);
      C.mkApp(Op::BAdd, {C.mkNum(mpz_class(7L), 8), x2});
      C.mkApp(Op::BUDiv, {y2, x2});
    }
    {
      Arena::Speculation spec(C);
      if (junk) {
        // explored in another order than the candidate's post-order: the
        // negation first, and a node the commit drops (unreachable)
        C.mkApp(Op::BNeg, {x2});
        C.mkApp(Op::BOr, {x2, x2});
      }
      NodeId sub = C.mkApp(Op::BSub, {y2, x2});
      NodeId k = C.mkApp(Op::BMul, {sub, C.mkApp(Op::BNeg, {x2})});
      spec.commit({k});
      C.addRoot(k);
    }
    C.mkApp(Op::BNot, {x2}); // after the speculations
    shape = structureByKey(C, D);
    VERIFY(C);
  };
  std::string plain, withJunk;
  run(false, plain);
  run(true, withJunk);
  CHECK(!plain.empty() && plain == withJunk,
        "order of keys depends on rejected work");
  llvm::outs() << "test: notrace ok\n";
}

// The term order (Arena::termKey / termCompare / termLess): a function of
// the terms, not of creation order, kept current across patches.
void testTermOrder() {
  // one set of terms, leaves and roots made in two orders: the same order
  auto build = [](bool reversed, std::string &shape) {
    ExprFactory f;
    Expr x, y, z;
    if (reversed) {
      z = bv(f, "z", 8), y = bv(f, "y", 8), x = bv(f, "x", 8);
    } else {
      x = bv(f, "x", 8), y = bv(f, "y", 8), z = bv(f, "z", 8);
    }
    std::vector<Expr> roots = {
        mk<BADD>(x, mk<BMUL>(y, z)), mk<EQ>(mk<BAND>(z, x), num(f, 3, 8)),
        mk<BXOR>(y, num(f, -1, 8)), mk<BXOR>(y, num(f, 255, 8))};
    if (reversed)
      std::reverse(roots.begin(), roots.end());
    Arena A;
    ExprBridge B(A, f);
    for (const Expr &e : roots)
      B.importRoot(e);
    shape = structureByKey(A, B);
  };
  std::string s1, s2;
  build(false, s1);
  build(true, s2);
  CHECK(!s1.empty() && s1 == s2, "the term order depends on creation order:\n"
                                     << s1 << "--\n"
                                     << s2);

  ExprFactory f;
  Expr x = bv(f, "x", 8), y = bv(f, "y", 8), w = bv(f, "w", 8);
  Expr xs = op::bv::bvConst(mkTerm<std::string>("x", f), 16);
  Arena A;
  A.setParanoid(true);
  ExprBridge B(A, f);
  NodeId nx = B.import(x), nxs = B.import(xs);
  CHECK(A.termCompare(nx, nxs) != 0, "two declarations of x are one leaf");
  NodeId m1 = B.import(num(f, -1, 8)), m255 = B.import(num(f, 255, 8));
  CHECK(A.termCompare(m1, m255) != 0, "-1 and 255 as written are one term");
  // congruent nodes (not merged): one term; termLess by id
  NodeId ny = B.import(y);
  NodeId s1n = A.mkApp(Op::BAdd, {nx, ny}), s2n = A.mkApp(Op::BAdd, {nx, ny});
  NodeId u1 = A.mkApp(Op::BNot, {s1n}), u2 = A.mkApp(Op::BNot, {s2n});
  CHECK(A.termCompare(u1, u2) == 0 && A.termLess(u1, u2) && !A.termLess(u2, u1),
        "congruent nodes: one term, ordered by id");
  // a patch below a node changes its term key to that of its new term;
  // the stale events name the nodes above the patch once
  NodeId root = A.mkApp(Op::BAnd, {u1, ny});
  A.addRoot(root);
  (void)A.termKey(root);
  std::vector<NodeId> ev;
  A.setStaleWatch(&ev);
  NodeId nw = B.import(w);
  A.replace(nx, nw, Reason(kTest)); // s1n, s2n patched
  VERIFY(A);
  CHECK(ev.size() == 5,
        "stale events: s1, s2, u1, u2 and the root (got " << ev.size() << ")");
  A.replace(ny, nw, Reason(kTest)); // every key above is stale already
  CHECK(ev.size() == 5, "a stale node is reported again");
  A.setStaleWatch(nullptr);
  {
    Arena C;
    ExprBridge D(C, f);
    NodeId r = D.import(mk<BAND>(mk<BNOT>(mk<BADD>(w, w)), w));
    CHECK(C.termKey(r) == A.termKey(root),
          "the key after the patches is not the key of the new term");
  }
  VERIFY(A);
  // the top first: p = ~(deep) and q = -(deep') compare as their operators
  // do, and a rewrite deep below p does not change that
  {
    Arena C;
    C.setParanoid(true);
    ExprBridge D(C, f);
    NodeId cx = D.import(x), cy = D.import(y), cw = D.import(w);
    NodeId d1 = C.mkApp(Op::BMul, {cw, C.mkApp(Op::BNeg, {cw})});
    NodeId d2 = C.mkApp(Op::BAdd, {cw, C.mkApp(Op::BNot, {cw})});
    NodeId p = C.mkApp(Op::BNot, {d1}), q = C.mkApp(Op::BNeg, {d2});
    C.addRoot(C.mkApp(Op::BAnd, {p, q}));
    const bool before = C.termLess(p, q);
    CHECK(before == (Op::BNot < Op::BNeg), "the operator does not decide");
    C.replace(cw, C.mkApp(Op::BAdd, {cx, cy}), Reason(kTest));
    CHECK(C.termLess(p, q) == before,
          "a rewrite deep below changed the order of p and q");
    CHECK(C.termLess(cx, cy) && !C.termLess(cy, cx),
          "leaves are not ordered by name");
    VERIFY(C);
  }
  llvm::outs() << "test: termorder ok\n";
}

void testLog() {
  ExprFactory f;
  std::vector<Expr> in = zoo(f);
  Arena A;
  ExprBridge B(A, f);
  std::string text;
  llvm::raw_string_ostream os(text);
  ArenaLog log(os);
  log.setNames(&B);
  A.setLog(&log);
  for (const Expr &e : in)
    B.importRoot(e);
  NodeId s = B.import(in.back());
  NodeId t = A.mkApp(Op::BAdd, {A.arg(s, 1), A.arg(s, 0)});
  FactId f0 = A.replace(s, t, Reason(kTest));
  NodeId t2 =
      A.mkApp(Op::BAdd, {A.arg(t, 0), A.arg(t, 1), A.mkNum(mpz_class(0L), 8)});
  A.replace(t2, t, Reason(Rule("bv.add.zero"), {f0}));
  A.collect(t2);
  B.exportRoots();
  os.flush();
  llvm::SmallVector<llvm::StringRef, 0> lines;
  llvm::StringRef(text).rtrim().split(lines, '\n');
  unsigned d = 0, e = 0, x = 0, q = 0, other = 0;
  bool hinted = false, atomText = false, opaque = false;
  for (size_t i = 0; i < lines.size(); ++i) {
    auto v = llvm::json::parse(lines[i]);
    if (!v) {
      llvm::consumeError(v.takeError());
      CHECK(false, "not JSON: " << lines[i]);
      continue;
    }
    const llvm::json::Object *o = v->getAsObject();
    auto tag = o->getString("t");
    if (i == 0) {
      CHECK(tag && *tag == "arena" && o->getInteger("version") == 1,
            "header first");
      continue;
    }
    if (*tag == "d") {
      ++d;
      CHECK(o->getInteger("id") && o->getString("op") && o->getString("sort") &&
                o->getArray("args"),
            "d fields: " << lines[i]);
      if (o->getString("op") == llvm::StringRef("atom") &&
          o->getString("text") && *o->getString("text") == "x")
        atomText = true;
      if (o->getBoolean("opaque"))
        opaque = true;
    } else if (*tag == "e") {
      ++e;
      CHECK(o->getInteger("a") && o->getInteger("b") && o->getString("rule") &&
                o->getArray("hints"),
            "e fields: " << lines[i]);
      if (o->getArray("hints")->size() == 1)
        hinted = true;
    } else if (*tag == "x") {
      ++x;
      CHECK(!o->get("into"), "a plain kill names no survivor: " << lines[i]);
    } else if (*tag == "q") {
      ++q;
      CHECK(i + 1 == lines.size(), "q is last");
    } else {
      ++other;
    }
  }
  CHECK(d == A.stats().made, "one d per node made: " << d);
  CHECK(e == 2 && hinted, "two e, one with a hint");
  CHECK(x == A.stats().kills, "one x per kill");
  CHECK(q == 1 && other == 0, "one q, nothing else");
  CHECK(atomText && opaque, "atoms carry text, foreign ops are marked");
  CHECK(log.steps() + 1 == lines.size(), "steps counted");
  llvm::outs() << "test: log ok\n";
}

//===----------------------------------------------------------------------===//
// bench
//===----------------------------------------------------------------------===//

/// A synthetic DAG for the bench: byte reassembly of a memory read chain,
/// sums over shared terms, comparisons; every 8th term a select. \p n is a
/// size knob: the DAG has about n / 3 Expr nodes (bench 100000: 30801).
Expr synth(ExprFactory &f, unsigned n) {
  Expr arr = op::bind::mkConst(
      mkTerm<std::string>("mem", f),
      op::sort::arrayTy(op::bv::bvsort(32, f), op::bv::bvsort(8, f)));
  std::vector<Expr> pool;
  for (int i = 0; i < 16; ++i)
    pool.push_back(bv(f, ("v" + std::to_string(i)).c_str(), 32));
  ExprVector conj;
  unsigned i = 0;
  while (pool.size() < n / 4) {
    const Expr &a = pool[(i * 7) % pool.size()];
    const Expr &b = pool[(i * 13 + 5) % pool.size()];
    Expr t;
    switch (i % 8) {
    case 0:
      t = mknary<BADD>(ExprVector{a, b, num(f, i, 32)});
      break;
    case 1:
      t = op::bv::concat(op::bv::extract(31, 16, a), op::bv::extract(15, 0, b));
      break;
    case 2:
      t = mk<BMUL>(a, num(f, 3, 32));
      break;
    case 3:
      t = op::bv::zext(op::bv::extract(7, 0, op::array::select(arr, a)), 32);
      break;
    case 4:
      t = mk<BXOR>(a, b);
      break;
    case 5:
      t = mk<ITE>(mk<BULT>(a, b), a, b);
      break;
    case 6:
      t = mk<BSUB>(a, b);
      break;
    default:
      conj.push_back(mk<EQ>(a, b));
      t = mk<BAND>(a, b);
    }
    pool.push_back(t);
    ++i;
  }
  conj.push_back(mk<EQ>(pool.back(), pool[pool.size() / 2]));
  return mknary<AND>(conj);
}

int bench(unsigned n) {
  ExprFactory f;
  Expr q = synth(f, n);
  using clock = std::chrono::steady_clock;
  auto ms = [](clock::duration d) {
    return std::chrono::duration<double, std::milli>(d).count();
  };
  const size_t exprNodes = dagSize(q);
  const int reps = 5;
  std::vector<double> imp, hinted, exp, walk, hc, logged;
  size_t nodes = 0, edges = 0;
  for (int r = 0; r < reps; ++r) {
    auto t0 = clock::now();
    size_t dag = dagSize(q); // a plain Expr DAG walk, for scale
    auto t1 = clock::now();
    Arena A;
    ExprBridge B(A, f);
    B.importRoot(q);
    auto t2 = clock::now();
    Expr out = B.exportRoots().front();
    auto t3 = clock::now();
    if (out != q)
      return llvm::errs() << "bench: round trip failed\n", 1;
    uint32_t merged = A.hashcons(); // the check: nothing to merge
    auto t4 = clock::now();
    if (merged != 0)
      return llvm::errs() << "bench: hashcons merged " << merged << "\n", 1;
    nodes = A.size();
    edges = 0;
    for (uint32_t i = 0; i < A.size(); ++i)
      edges += A.arity(NodeId(i));
    // the same import with a size hint (the caller knows the query's size)
    Arena H;
    ExprBridge HB(H, f);
    auto t5 = clock::now();
    HB.reserve(exprNodes, 2 * exprNodes);
    HB.importRoot(q);
    auto t6 = clock::now();
    // the same import with the log on (to a null stream: formatting only)
    llvm::raw_null_ostream sink;
    ArenaLog log(sink);
    Arena L;
    ExprBridge LB(L, f);
    log.setNames(&LB);
    L.setLog(&log);
    auto t7 = clock::now();
    LB.importRoot(q);
    LB.exportRoots();
    auto t8 = clock::now();
    walk.push_back(ms(t1 - t0));
    imp.push_back(ms(t2 - t1));
    exp.push_back(ms(t3 - t2));
    hc.push_back(ms(t4 - t3));
    hinted.push_back(ms(t6 - t5));
    logged.push_back(ms(t8 - t7));
    (void)dag;
  }
  auto med = [](std::vector<double> v) {
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
  };
  llvm::outs() << "bench: expr-nodes=" << exprNodes << " arena-nodes=" << nodes
               << " arena-edges=" << edges << " walk-ms=" << med(walk)
               << " import-ms=" << med(imp)
               << " import-hinted-ms=" << med(hinted)
               << " export-ms=" << med(exp) << " hashcons-ms=" << med(hc)
               << " import-export-logged-ms=" << med(logged) << "\n";
  return 0;
}

/// A scheduler that rejects every candidate (the port order otherwise).
class RejectAll final : public rw::Scheduler {
  rw::PortScheduler port;

public:
  unsigned offered = 0;
  void start(const Arena &A) override { port.start(A); }
  NodeId next(const Arena &A) override { return port.next(A); }
  void candidates(const Arena &A, const rw::RuleSet &r, NodeId n,
                  llvm::SmallVectorImpl<unsigned> &out) override {
    port.candidates(A, r, n, out);
  }
  bool accept(const Arena &, const rw::RuleDef &, const rw::Candidate &,
              NodeId) override {
    ++offered;
    return false;
  }
  void normal(const Arena &A, NodeId n) override { port.normal(A, n); }
  void added(const Arena &A, NodeId n) override { port.added(A, n); }
  void woken(const Arena &A, NodeId n) override { port.woken(A, n); }
};

unsigned countSteps(const std::string &log, const char *kind) {
  unsigned n = 0;
  std::string tag = std::string("\"t\":\"") + kind + "\"";
  for (size_t p = log.find(tag); p != std::string::npos;
       p = log.find(tag, p + 1))
    ++n;
  return n;
}

//===----------------------------------------------------------------------===//
// numerals in words: linearSwap and Machine::numVal64 against GMP
//===----------------------------------------------------------------------===//

/// linearSwap as specified (Machine.hh), in GMP for every width: the oracle
/// of its word arithmetic for w <= 64
bool linearSwapOracle(const Arena &A, llvm::ArrayRef<NodeId> P,
                      llvm::ArrayRef<NodeId> N, const mpz_class &cp,
                      const mpz_class &cn, unsigned w) {
  mpz_class m, p, n, d, nd;
  mpz_ui_pow_ui(m.get_mpz_t(), 2, w);
  auto mod = [&](mpz_class &r, const mpz_class &x) {
    mpz_fdiv_r(r.get_mpz_t(), x.get_mpz_t(), m.get_mpz_t());
  };
  mod(p, cp);
  mod(n, cn);
  mod(d, mpz_class(p - n));
  if (d != 0) {
    if ((p == 0) != (n == 0))
      return p == 0;
    if (P.size() != N.size())
      return N.size() < P.size();
    mod(nd, mpz_class(m - d));
    if (nd != d)
      return nd < d;
  }
  return std::lexicographical_compare(
      N.begin(), N.end(), P.begin(), P.end(),
      [&](NodeId x, NodeId y) { return rw::orderLess(A, x, y); });
}

mpz_class pow2Of(unsigned w) {
  mpz_class m;
  mpz_ui_pow_ui(m.get_mpz_t(), 2, w);
  return m;
}

void testWordArith() {
  Arena A;
  std::vector<NodeId> xs;
  for (unsigned i = 0; i < 3; ++i)
    xs.push_back(A.mk(Op::Atom, Sort::bv(8), i, {}));
  std::mt19937_64 rng(7);
  // constants near 0, near 2^w, of both signs and wider than a word
  auto value = [&](unsigned w) {
    mpz_class v((unsigned long)(rng() % 5));
    switch (rng() % 5) {
    case 0:
      break;
    case 1: // 2^w - small
      v = mpz_class(pow2Of(w) - v);
      break;
    case 2: // 2^(w-1) +- small
      v = mpz_class(pow2Of(w - 1) + v - mpz_class(2L));
      break;
    case 3: // random in [0, 2^64), and beyond
      v = mpz_class((unsigned long)rng());
      if (rng() % 2)
        v = mpz_class(v * pow2Of(64) + mpz_class((unsigned long)rng()));
      break;
    default:
      v = mpz_class((unsigned long)rng() % 1000);
      break;
    }
    return rng() % 3 == 0 ? mpz_class(mpz_class(0L) - v) : v;
  };
  unsigned bad = 0, runs = 0;
  for (unsigned w : {1u, 2u, 7u, 8u, 31u, 32u, 33u, 63u, 64u, 65u, 128u})
    for (unsigned i = 0; i < 400; ++i) {
      const mpz_class cp = value(w), cn = value(w);
      llvm::ArrayRef<NodeId> all(xs);
      llvm::ArrayRef<NodeId> P = all.take_front(rng() % 3),
                             N = all.drop_front(rng() % 3);
      ++runs;
      if (rw::linearSwap(A, P, N, cp, cn, w) !=
          linearSwapOracle(A, P, N, cp, cn, w))
        ++bad;
    }
  CHECK(bad == 0, "linearSwap differs from GMP in " << bad << " of " << runs);
  // numVal64: the value mod 2^w of a numeral of width <= 64 written as a
  // value in [0, 2^64) (possibly >= 2^w); none for a wider numeral, one
  // written outside a word (numVal reads it) or a non-numeral
  rw::Machine M(A);
  for (unsigned w : {1u, 8u, 63u, 64u, 65u, 100u})
    for (unsigned i = 0; i < 50; ++i) {
      const mpz_class v = value(w);
      const NodeId n = A.mkNum(v, w);
      uint64_t u = 0;
      mpz_class g;
      const bool small = M.numVal64(n, u);
      mpz_class r;
      mpz_fdiv_r(r.get_mpz_t(), v.get_mpz_t(), pow2Of(w).get_mpz_t());
      CHECK(M.numVal(n, g) && g == r,
            "numVal of " << v.to_string() << " at width " << w);
      const bool inWord = v >= 0L && mpz_fits_ulong_p(v.get_mpz_t());
      CHECK(small == (w <= 64 && inWord), "numVal64 at width " << w);
      if (small)
        CHECK(mpz_class((unsigned long)u) == g,
              "numVal64 of " << v.to_string() << " at width " << w);
    }
  uint64_t u = 0;
  CHECK(!M.numVal64(xs[0], u), "numVal64 of an atom");
}

/// Machine::linDiff by its definition, in GMP and one path at a time: adds
/// k * n to the coefficients of the leaves (\p coef) and the constant \p c
void linOracle(rw::Machine &M, NodeId n, const mpz_class &k,
               std::map<uint32_t, mpz_class> &coef, mpz_class &c) {
  const Arena &A = M.arena();
  mpz_class v;
  if (M.numVal(n, v)) {
    c = c + k * v;
    return;
  }
  const Op op = A.op(n);
  if (op == Op::BAdd) {
    for (NodeId y : A.args(n))
      linOracle(M, y, k, coef, c);
    return;
  }
  if (op == Op::BSub || op == Op::BNeg) {
    const bool sub = op == Op::BSub;
    if (sub)
      linOracle(M, A.arg(n, 0), k, coef, c);
    linOracle(M, A.arg(n, sub), mpz_class(mpz_class(0L) - k), coef, c);
    return;
  }
  if (op == Op::BMul) {
    mpz_class p = k;
    llvm::SmallVector<NodeId, 4> vars;
    for (NodeId y : A.args(n))
      if (M.numVal(y, v))
        p = p * v;
      else
        vars.push_back(y);
    if (vars.empty()) {
      c = c + p;
      return;
    }
    if (vars.size() == 1)
      return linOracle(M, vars[0], p, coef, c);
  }
  coef[n.v] = coef[n.v] + k;
}

/// linDiff and linCancels on (a, b) against the oracle; returns t
unsigned checkLinDiff(rw::Machine &M, NodeId a, NodeId b, unsigned w,
                      const char *what) {
  std::map<uint32_t, mpz_class> coef;
  mpz_class c0(0L), t, c;
  linOracle(M, a, mpz_class(1L), coef, c0);
  linOracle(M, b, mpz_class(-1L), coef, c0);
  auto mod = [&](const mpz_class &k) {
    mpz_class r;
    mpz_fdiv_r(r.get_mpz_t(), k.get_mpz_t(), pow2Of(w).get_mpz_t());
    return r;
  };
  unsigned tz = w;
  for (const auto &kv : coef) {
    const mpz_class r = mod(kv.second);
    if (r != 0)
      tz = std::min<unsigned>(tz, mpz_scan1(r.get_mpz_t(), 0));
  }
  CHECK(M.linDiff(a, b, t, c), what << ": no difference at width " << w);
  CHECK(t == (unsigned long)tz && c == mod(c0),
        what << ": width " << w << ": t=" << t.to_string()
             << " c=" << c.to_string() << ", expected t=" << tz
             << " c=" << mod(c0).to_string());
  CHECK(M.linCancels(a, b) == (tz == w),
        what << ": linCancels is not t == w at width " << w);
  return tz;
}

// linDiff in words (widths up to 64) and in GMP (above), and linCancels
void testLinDiff() {
  std::mt19937_64 rng(5);
  unsigned cancel = 0, partial = 0;
  for (unsigned w : {1u, 8u, 63u, 64u, 65u, 100u}) {
    Arena A;
    rw::Machine M(A);
    const Sort S = Sort::bv(w);
    const NodeId x = A.mk(Op::Atom, S, 0, {}), y = A.mk(Op::Atom, S, 1, {}),
                 z = A.mk(Op::Atom, S, 2, {});
    auto num = [&](const mpz_class &v) { return A.mkNum(v, w); };
    auto app = [&](Op o, llvm::ArrayRef<NodeId> as) { return A.mkApp(o, as); };
    // numerals written out of range: -3, 2^w + 5, 2^(w+70) + 1
    const NodeId neg = num(mpz_class(-3L)),
                 over = num(mpz_class(pow2Of(w) + mpz_class(5L))),
                 wide = num(mpz_class(pow2Of(w + 70) + mpz_class(1L)));
    CHECK(checkLinDiff(M, app(Op::BAdd, {x, neg, over}),
                       app(Op::BAdd, {wide, x}), w, "numerals as written") == w,
          "x cancels");
    checkLinDiff(M, app(Op::BMul, {over, x}), app(Op::BMul, {neg, x}), w,
                 "coefficients as written");
    // a product with two numerals; one of numerals only; one of two variables
    const NodeId three = num(mpz_class(3L)), four = num(mpz_class(4L));
    CHECK(checkLinDiff(M, app(Op::BMul, {three, x, four}),
                       app(Op::BMul, {num(mpz_class(12L)), x}), w,
                       "two numerals") == w,
          "3 * x * 4 - 12 * x cancels");
    checkLinDiff(M, app(Op::BMul, {three, x, four}),
                 app(Op::BMul, {three, four}), w, "numerals only");
    checkLinDiff(M, app(Op::BMul, {three, x, y}), app(Op::BMul, {x, y}), w,
                 "a product of two variables is a leaf");
    // a shared sum, doubled w - 1 times (2^(w-1) paths): the coefficient of
    // x and of y is 2^(w-1); doubled once more they cancel
    NodeId s = app(Op::BAdd, {x, y, three});
    for (unsigned i = 1; i < w; ++i)
      s = app(Op::BAdd, {s, s});
    mpz_class t, c;
    const mpz_class half = pow2Of(w - 1);
    CHECK(M.linDiff(s, num(mpz_class(0L)), t, c) &&
              t == (unsigned long)(w - 1) && c == half,
          "a shared sum at width " << w << ": t=" << t.to_string());
    CHECK(!M.linCancels(s, num(mpz_class(0L))), "2^(w-1) * x does not cancel");
    s = app(Op::BAdd, {s, s});
    CHECK(M.linDiff(s, num(mpz_class(0L)), t, c) && t == (unsigned long)w &&
              c == 0 && M.linCancels(s, num(mpz_class(0L))),
          "2^w * x cancels at width " << w);
    // random linear terms, and each against itself in another shape
    std::vector<NodeId> ns{x, y, z, neg, over, wide, three, four};
    auto pick = [&] { return ns[rng() % ns.size()]; };
    for (unsigned i = 0; i < 24; ++i) {
      const NodeId a = pick(), b = pick(), d = pick();
      switch (rng() % 5) {
      case 0:
        ns.push_back(app(Op::BSub, {a, b}));
        break;
      case 1:
        ns.push_back(app(Op::BNeg, {a}));
        break;
      case 2:
        ns.push_back(app(Op::BMul, {ns[3 + rng() % 5], a, ns[3 + rng() % 5]}));
        break;
      default:
        ns.push_back(app(Op::BAdd, {a, b, d}));
        break;
      }
    }
    for (unsigned i = 0; i < 200; ++i) {
      const NodeId a = pick(), b = pick(), d = pick();
      const unsigned tz = checkLinDiff(M, a, b, w, "random");
      partial += tz > 0 && tz < w;
      // (a + b) - d against b - (d - a)
      cancel += checkLinDiff(M, app(Op::BSub, {app(Op::BAdd, {a, b}), d}),
                             app(Op::BSub, {b, app(Op::BSub, {d, a})}), w,
                             "reshaped") == w;
    }
    const NodeId other = A.mk(Op::Atom, Sort::bv(w + 1), 3, {});
    CHECK(!M.linDiff(x, other, t, c) && !M.linCancels(x, other),
          "no difference of two widths");
  }
  CHECK(cancel == 6 * 200, "a - a cancels (" << cancel << " of 1200)");
  CHECK(partial > 0, "no random pair had 0 < t < w");
  llvm::outs() << "test: lindiff ok\n";
}

/// A diff lemma that proves every pair whose difference is c mod 2^t (no
/// test that it cancels), flagged needsCancel or not, and a ne lemma that
/// cites it, flagged.
void needsCancelRules(rw::RuleSet &rs, bool diffFlag, bool withNe) {
  auto lemma = [&](const char *name, FactKind k, rw::Asm a, bool flag) {
    rw::RuleDef r;
    r.name = name;
    r.root = Op::NumOps;
    r.lemma = k;
    r.cls = "lin";
    r.code = a.take();
    r.needsCancel = flag;
    rs.rules.push_back(std::move(r));
  };
  lemma("t.mod", FactKind::Diff,
        rw::Asm().lindiff(0, 1, 0, 1).conclDiff(0, 1, 1), diffFlag);
  if (withNe)
    lemma("t.ne", FactKind::Ne,
          rw::Asm().factDiff(0, 1, 0).iconst(1, 0).ine(0, 1).conclNe(0, 1),
          true);
  rs.finish();
}

// The rule engine (Machine.hh): candidates that a scheduler rejects leave
// no trace (Expr, keys, log); the port policy reaches a fixpoint in the
// arena; the rule file is stable; fanout events.
void testRules() {
  const rw::RuleSet &rules = rw::bvSlice();
  CHECK(rules.hash() == rw::bvSlice().hash() && !rules.json().empty(),
        "the rule file and its hash are stable");
  // cmp.ite-push: appended (the ids before it stay), tried first at `=`
  {
    const auto &eq = rules.byOp[size_t(Op::Eq)];
    CHECK(!eq.empty() && rules.rules[eq.front()].name == "cmp.ite-push" &&
              *std::max_element(eq.begin(), eq.end()) == eq.front(),
          "cmp.ite-push is not the appended first rule of =");
  }
  for (const char *fam : {"bytes", "bool", "ac", "sum-dag", "mixed"}) {
    ExprFactory f;
    Expr root = rwbench::families::make(f, fam, 40);
    std::vector<Expr> in = zoo(f);
    in.push_back(root);
    // every candidate rejected
    {
      Arena A;
      A.setParanoid(true);
      ExprBridge B(A, f);
      std::string text;
      llvm::raw_string_ostream os(text);
      ArenaLog log(os, rules.hash());
      log.setNames(&B);
      A.setLog(&log);
      for (const Expr &e : in)
        B.importRoot(e);
      const uint32_t defs = countSteps(text, "d");
      RejectAll sched;
      rw::Rewriter R(A, rules, sched);
      R.machine().setSortResolver([&](NodeId n) { return B.resolveSort(n); });
      R.run();
      VERIFY(A);
      std::vector<Expr> out = B.exportRoots();
      for (size_t i = 0; i < in.size(); ++i)
        CHECK(out[i].get() == in[i].get(),
              fam << ": root " << i
                  << " changed with every candidate rejected");
      CHECK(sched.offered > 0 && R.stats().fired == 0,
            fam << ": candidates were offered, none fired");
      CHECK(countSteps(text, "d") == defs && countSteps(text, "e") == 0 &&
                countSteps(text, "x") == 0,
            fam << ": rejected candidates left log steps");
      A.setLog(nullptr);
    }
    // the port policy, then a second run in the same arena: nothing fires
    {
      Arena A;
      A.setParanoid(true);
      ExprBridge B(A, f);
      for (const Expr &e : in)
        B.importRoot(e);
      rw::PortScheduler sched;
      rw::Rewriter R(A, rules, sched);
      R.machine().setSortResolver([&](NodeId n) { return B.resolveSort(n); });
      R.run();
      VERIFY(A);
      CHECK(R.stats().fired > 0, fam << ": the port policy fired nothing");
      rw::PortScheduler again;
      rw::Rewriter R2(A, rules, again);
      R2.machine().setSortResolver([&](NodeId n) { return B.resolveSort(n); });
      R2.run();
      CHECK(R2.stats().fired == 0, fam << ": not a fixpoint in the arena ("
                                       << R2.stats().fired << " firings)");
      // the output read into a fresh arena: still a fixpoint (the order is
      // a function of the terms)
      std::vector<Expr> out = B.exportRoots();
      Arena C;
      ExprBridge D(C, f);
      for (const Expr &e : out)
        D.importRoot(e);
      rw::PortScheduler fresh;
      rw::Rewriter R3(C, rules, fresh);
      R3.machine().setSortResolver([&](NodeId n) { return D.resolveSort(n); });
      R3.run();
      CHECK(R3.stats().fired == 0, fam << ": not a fixpoint under re-import ("
                                       << R3.stats().fired << " firings)");
    }
  }
  // orientation of linear equations (linearSwap): a constant on one side
  // stays there; with constants on both sides the side with fewer terms
  // takes the difference, so the larger sum is shared by a family
  {
    ExprFactory f;
    Expr x = bv(f, "x", 8), y = bv(f, "y", 8), a = bv(f, "a", 8),
         b = bv(f, "b", 8), c = bv(f, "c", 8), t = bv(f, "t", 8),
         u = bv(f, "u", 8);
    Expr abc = mk<BADD>(mk<BADD>(a, b), c);
    std::vector<Expr> in = {
        mk<EQ>(mk<BADD>(x, num(f, 255, 8)), y),
        mk<EQ>(mk<BADD>(abc, num(f, 7, 8)), mk<BADD>(t, num(f, 5, 8))),
        mk<EQ>(mk<BADD>(abc, num(f, 9, 8)), mk<BADD>(u, num(f, 5, 8)))};
    Arena A;
    A.setParanoid(true);
    ExprBridge B(A, f);
    for (const Expr &e : in)
      B.importRoot(e);
    rw::PortScheduler sched;
    rw::Rewriter R(A, rules, sched);
    R.machine().setSortResolver([&](NodeId n) { return B.resolveSort(n); });
    R.run();
    VERIFY(A);
    std::vector<Expr> out = B.exportRoots();
    auto str = [](const Expr &e) {
      std::ostringstream s;
      s << *e;
      return s.str();
    };
    auto sum = [&](const Expr &e) {
      std::ostringstream s;
      s << *e->left();
      return s.str();
    };
    CHECK(out.size() == 3 && str(out[0]).find("255") != std::string::npos &&
              sum(out[0]).find("x") != std::string::npos,
          "x + 255 = y: the constant left its side: " << str(out[0]));
    CHECK(sum(out[1]).find("t") != std::string::npos &&
              sum(out[2]).find("u") != std::string::npos &&
              out[1]->right() == out[2]->right(),
          "a + b + c + k = t + 5: the difference is not on the smaller side "
          "or a + b + c is not shared: "
              << str(out[1]) << " / " << str(out[2]));
  }
  // a wide and / or with x and not x: the zero, wherever the pair sits; a
  // not of a term outside the list leaves it an and / or
  for (const Op op : {Op::And, Op::Or})
    for (const unsigned at : {0u, 150u, 299u})
      for (const bool member : {true, false}) {
        Arena A;
        A.setParanoid(true);
        llvm::SmallVector<NodeId, 304> args;
        for (unsigned i = 0; i < 300; ++i)
          args.push_back(A.mk(Op::Atom, Sort::boolean(), i, {}));
        const NodeId other = A.mk(Op::Atom, Sort::boolean(), 1000, {});
        args.push_back(A.mkApp(Op::Not, {member ? args[at] : other}));
        A.addRoot(A.mkApp(op, args));
        rw::PortScheduler sched;
        rw::Rewriter R(A, rules, sched);
        R.run();
        VERIFY(A);
        const NodeId r = A.root(0);
        const Op zero = op == Op::And ? Op::False : Op::True;
        CHECK(member ? A.op(r) == zero : A.op(r) == op && A.arity(r) == 301,
              "complement in a wide " << (op == Op::And ? "and" : "or")
                                      << " at " << at << " member " << member
                                      << ": op " << int(A.op(r)));
      }
  // Machine::sumLeaves: through nested sums, numerals dropped, capped; the
  // memo follows an edge patch below a nested sum (Arena::epoch)
  for (const bool check : {false, true}) {
    Arena A;
    A.setParanoid(true);
    auto atom = [&](uint32_t i) { return A.mk(Op::Atom, Sort::bv(8), i, {}); };
    const NodeId x = atom(0), y = atom(1), z = atom(2), w = atom(3);
    const NodeId k = A.mk(Op::Num, Sort::bv(8), 5, {});
    const NodeId s1 = A.mkApp(Op::BAdd, {x, y});
    const NodeId s2 = A.mkApp(Op::BAdd, {s1, z, k, s1});
    A.addRoot(s2);
    A.addRoot(w);
    rw::Machine M(A);
    M.setCheck(check);
    auto leaves = [&](NodeId s, size_t cap, std::set<uint32_t> &out) {
      llvm::ArrayRef<uint32_t> l;
      out.clear();
      if (!M.sumLeaves(s, cap, l))
        return false;
      out.insert(l.begin(), l.end());
      return out.size() == l.size(); // each leaf once
    };
    auto set3 = [](NodeId a, NodeId b, NodeId c) {
      return std::set<uint32_t>({a.v, b.v, c.v});
    };
    std::set<uint32_t> got;
    CHECK(leaves(s2, 64, got) && got == set3(x, y, z),
          "sum leaves of (x + y) + z + 5 + (x + y)");
    CHECK(!leaves(s2, 2, got), "three leaves are over a cap of 2");
    CHECK(leaves(s2, 3, got) && got.size() == 3, "three leaves, cap 3");
    A.replace(y, w, Reason(kTest)); // patches s1: x + w
    CHECK(leaves(s2, 3, got) && got == set3(x, w, z),
          "sum leaves after a patch below the nested sum");
    {
      Arena::Speculation spec(A);
      const NodeId t = A.mkApp(Op::BAdd, {s2, y});
      CHECK(leaves(t, 64, got) && got.size() == 4 && got.count(y.v) &&
                got.count(w.v),
            "sum leaves of a tentative sum");
    }
    // a tentative sum is never memoized: its id is given back at reject and
    // the next sum reuses it
    {
      uint32_t first = 0;
      {
        Arena::Speculation spec(A);
        const NodeId t1 = A.mkApp(Op::BAdd, {x, y});
        first = t1.v;
        CHECK(leaves(t1, 64, got) && got == std::set<uint32_t>({x.v, y.v}),
              "leaves of a tentative sum before reject");
      }
      const NodeId t2 = A.mkApp(Op::BAdd, {z, w});
      CHECK(t2.v == first, "the id of a rejected tentative sum is reused");
      CHECK(leaves(t2, 64, got) && got == std::set<uint32_t>({z.v, w.v}),
            "a tentative sum is not memoized across reject");
    }
  }
  // fanout events: x used by two sums; collecting one drops x to fanout 1
  {
    Arena A;
    NodeId x = A.mk(Op::Atom, Sort::bv(8), 0, {});
    NodeId y = A.mk(Op::Atom, Sort::bv(8), 1, {});
    NodeId s1 = A.mkApp(Op::BAdd, {x, y});
    NodeId s2 = A.mkApp(Op::BAdd, {x, x});
    A.addRoot(s1);
    std::vector<NodeId> ev;
    A.setFanoutWatch(1, &ev);
    A.collect(s2); // x: 3 -> 1
    CHECK(ev.size() == 1 && ev[0] == x, "fanout event of x");
    {
      Arena::Speculation spec(A);
      A.mkApp(Op::BSub, {x, y}); // x: 2, back to 1 at reject: no event
    }
    CHECK(ev.size() == 1, "a speculation's kills report no fanout event");
    A.setFanoutWatch(1, nullptr);
  }
  llvm::outs() << "test: rules ok\n";
}

//===----------------------------------------------------------------------===//
// emit: a log and its two queries, for the certificate checker
//===----------------------------------------------------------------------===//

/// Writes the cone of \p roots in the term format (TermFormat.hh).
bool writeTermFile(const Arena &A, ExprBridge &B, llvm::ArrayRef<NodeId> roots,
                   const std::string &path) {
  std::string text, err;
  llvm::raw_string_ostream ts(text);
  if (!writeTerms(
          ts, A, roots, B, [&](NodeId n) { return B.peekSort(n); }, err))
    return llvm::errs() << "emit: " << path << ": " << err << "\n", false;
  std::error_code ec;
  llvm::raw_fd_ostream os(path, ec, llvm::sys::fs::OF_Text);
  if (ec)
    return llvm::errs() << "emit: " << path << ": " << ec.message() << "\n",
           false;
  os << text;
  return true;
}

/// The input roots of \p scenario, or empty for an unknown one.
std::vector<Expr> emitRoots(ExprFactory &f, llvm::StringRef scenario) {
  std::vector<Expr> r;
  if (scenario == "roundtrip" || scenario == "foreign") {
    std::vector<Expr> z = zoo(f);
    // the Boolean roots without foreign bit-vector operators (5: rotate,
    // nand; 6: redor); 9 is a term. foreign: rotate and nand, and redor
    // under an extract (bvredor is bv1, so z[6] is well sorted; its
    // operator is foreign to the term format, hence not a roundtrip root)
    if (scenario == "roundtrip")
      for (unsigned i : {0u, 1u, 2u, 3u, 4u, 7u, 8u})
        r.push_back(z[i]);
    else
      r = {mk<EQ>(mk<BNAND>(bv(f, "x", 8), bv(f, "y", 8)), bv(f, "x", 8)), z[5],
           mk<EQ>(op::bv::extract(0, 0, mk<BREDOR>(bv(f, "y", 8))),
                  z[6]->right())};
    return r;
  }
  Expr x = bv(f, "x", 8), y = bv(f, "y", 8);
  if (scenario == "merge" || scenario == "speculation") {
    // a = -1 + 2 (numerals as written) is 1; u = ~a and v = ~1 merge after
    // a := 1, then r = u & v into w = v & v, then the roots over them
    Expr a = mk<BADD>(num(f, -1, 8), num(f, 2, 8));
    Expr u = mk<BNOT>(a), v = mk<BNOT>(num(f, 1, 8));
    Expr rr = mk<BAND>(u, v), w = mk<BAND>(v, v);
    r = {mk<EQ>(rr, x), mk<EQ>(w, x), mk<BULT>(u, y)};
    return r;
  }
  if (scenario == "rule") {
    r = {mk<EQ>(mk<BMUL>(mk<BADD>(x, y), y), x)};
    return r;
  }
  if (scenario == "share") {
    // the binding's size (no rewrite): a doubling sum s_i = s_(i-1) +
    // s_(i-1) of 40 levels (2^40 leaves as a tree); an unshared left chain
    // of 20000 sums; a 3-ary sum whose suffix b + c is also a root's term
    Expr s = x;
    for (int i = 0; i < 40; ++i)
      s = mk<BADD>(s, s);
    Expr c = bv(f, "a0", 8);
    for (int i = 1; i <= 20000; ++i)
      c = mk<BADD>(c, bv(f, ("a" + std::to_string(i)).c_str(), 8));
    Expr a = bv(f, "a", 8), b = bv(f, "b", 8), cc = bv(f, "c", 8);
    ExprVector abc = {a, b, cc};
    r = {mk<EQ>(s, y), mk<EQ>(c, y),
         mk<EQ>(mknary<BADD>(abc.begin(), abc.end()), x),
         mk<BULT>(mk<BADD>(b, cc), y)};
    return r;
  }
  return r;
}

int emit(llvm::StringRef scenario, const std::string &prefix) {
  ExprFactory f;
  std::vector<Expr> in = emitRoots(f, scenario);
  if (in.empty())
    return llvm::errs() << "emit: unknown scenario " << scenario << "\n", 2;
  std::error_code ec;
  llvm::raw_fd_ostream logOs(prefix + ".log", ec, llvm::sys::fs::OF_Text);
  if (ec)
    return llvm::errs() << "emit: " << prefix << ".log: " << ec.message()
                        << "\n",
           2;
  Arena A;
  A.setParanoid(true);
  ExprBridge B(A, f);
  ArenaLog log(logOs);
  log.setNames(&B);
  A.setLog(&log);
  for (const Expr &e : in)
    B.importRoot(e);
  std::vector<NodeId> inRoots;
  for (unsigned i = 0; i < A.numRoots(); ++i)
    inRoots.push_back(A.rootAtStart(i));
  if (!writeTermFile(A, B, inRoots, prefix + ".in.terms"))
    return 2;
  if (scenario == "merge" || scenario == "speculation") {
    NodeId a = A.arg(A.arg(B.import(in[2]), 0), 0); // -1 + 2 under u
    if (scenario == "speculation") {
      NodeId xx = A.arg(B.import(in[0]), 1);
      {
        Arena::Speculation spec(A); // a candidate cone, rejected
        NodeId c = A.mkApp(Op::BMul, {xx, A.mkNum(mpz_class(3L), 8)});
        A.mkApp(Op::Concat, {c, a});
        spec.reject();
      }
      NodeId one;
      {
        Arena::Speculation spec(A); // the committed candidate: 1
        A.mkApp(Op::BNeg, {xx});    // explored, dropped by the commit
        one = A.mkNum(mpz_class(1L), 8);
        spec.commit({one});
      }
      A.replace(a, one, Reason(Rule("eval.fold")));
    } else {
      A.replace(a, A.mkNum(mpz_class(1L), 8), Reason(Rule("eval.fold")));
    }
    A.hashcons(); // u and v, then r and w: the merges
    A.collect(a);
  } else if (scenario == "rule") {
    NodeId s = A.arg(A.arg(B.import(in[0]), 0), 0); // x + y
    NodeId t = A.mkApp(Op::BAdd, {A.arg(s, 1), A.arg(s, 0)});
    A.replace(s, t, Reason(Rule("bv.comm")));
    A.collect(s);
  }
  std::string v = A.verify();
  if (!v.empty())
    return llvm::errs() << "emit: verify: " << v << "\n", 1;
  B.exportRoots(); // logs the q step
  std::vector<NodeId> outRoots;
  for (unsigned i = 0; i < A.numRoots(); ++i)
    outRoots.push_back(A.root(i));
  if (!writeTermFile(A, B, outRoots, prefix + ".out.terms"))
    return 2;
  return 0;
}

//===----------------------------------------------------------------------===//
// crash modes
//===----------------------------------------------------------------------===//

int crash(llvm::StringRef mode) {
  Arena A;
  NodeId x = A.mk(Op::Num, Sort::bv(8), 1, {});
  NodeId y = A.mk(Op::Num, Sort::bv(8), 2, {});
  NodeId s = A.mkApp(Op::BAdd, {x, y});
  if (mode == "kill-used") {
    A.addRoot(s);
    A.kill(x); // used by s
  } else if (mode == "replace-cycle") {
    A.setParanoid(true);
    NodeId t = A.mkApp(Op::BNot, {s});
    A.replace(s, t, Reason(kTest)); // t contains s
  } else if (mode == "replace-cycle-default") {
    // no paranoid mode: the rank guard; b = s & s, deeper below a user
    NodeId t = A.mkApp(Op::BAnd, {s, s});
    A.addRoot(A.mkApp(Op::BNot, {t}));
    A.replace(s, t, Reason(kTest));
  } else if (mode == "replace-in-speculation") {
    Arena::Speculation spec(A);
    NodeId t = A.mkApp(Op::BAdd, {y, x});
    A.replace(s, t, Reason(kTest));
  } else if (mode == "replace-unknown") {
    A.replace(NodeId(1000), s, Reason(kTest)); // no read out of bounds
  } else if (mode == "hint-future") {
    NodeId t = A.mkApp(Op::BAdd, {y, x});
    A.replace(s, t, Reason(kTest, {FactId(0)})); // fact 0 is this one
  } else if (mode == "kill-in-speculation") {
    Arena::Speculation spec(A);
    A.kill(s); // unused, but it existed before the speculation
  } else if (mode == "collect-in-speculation") {
    Arena::Speculation spec(A);
    A.collect(s);
  } else if (mode == "export-tentative") {
    ExprFactory f;
    ExprBridge B(A, f);
    Arena::Speculation spec(A);
    B.exportNode(A.mkApp(Op::BSub, {x, y}));
  } else if (mode == "import-factory") {
    ExprFactory f, g;
    ExprBridge B(A, f);
    B.import(bv(g, "x", 8));
  } else if (mode == "needs-cancel-wrong") {
    // t.mod proves x - y, which does not cancel, and is flagged needsCancel:
    // check mode runs it and compares
    rw::RuleSet rs;
    needsCancelRules(rs, /*diffFlag=*/true, /*withNe=*/false);
    rw::Machine M(A);
    M.setRules(&rs);
    M.setCheck(true);
    const NodeId ab[] = {A.mk(Op::Atom, Sort::bv(8), 0, {}),
                         A.mk(Op::Atom, Sort::bv(8), 1, {})};
    Firing top;
    FactId id(0);
    llvm::SmallVector<mpz_class, 2> ints;
    M.prove(top, FactKind::Diff, ab, id, ints);
  } else if (mode == "needs-cancel-diff") {
    // t.ne is flagged, the diff lemma it cites is not
    rw::RuleSet rs;
    needsCancelRules(rs, /*diffFlag=*/false, /*withNe=*/true);
  } else if (mode == "needs-cancel-ok") {
    rw::RuleSet rs;
    needsCancelRules(rs, /*diffFlag=*/true, /*withNe=*/true);
  } else if (mode == "setsort-conflict") {
    NodeId a = A.mk(Op::Opaque, Sort::unknown(), 0, {x});
    NodeId b = A.mk(Op::Opaque, Sort::unknown(), 1, {x});
    A.replace(a, b, Reason(kTest));
    A.setSort(b, Sort::bv(8));
    A.setSort(a, Sort::bv(16)); // a = b
  } else {
    llvm::errs() << "unknown mode\n";
    return 2;
  }
  llvm::errs() << "no crash\n";
  return 0;
}
// Facts (P3b): lemma programs prove atoms for a firing (pending, cited by
// pending ids, dependencies first), a commit states them (f steps) with
// their premises, the memo answers a stated atom by its fact id, and the
// linear difference sees through sums, differences, negations and products
// by numerals.
void testFacts() {
  ExprFactory f;
  Expr x = bv(f, "x", 8), y = bv(f, "y", 8);
  auto n8 = [&](unsigned v) { return op::bv::bvnum(mpz_class(v), 8, f); };
  Arena A;
  ExprBridge B(A, f);
  std::string text;
  llvm::raw_string_ostream os(text);
  rw::RuleSet rs;
  rw::PremiseDef p;
  p.name = "T-NE";
  p.nodes = 2;
  p.statement = "the nodes differ";
  p.smt = "(not (= $0 $1))";
  rs.premises.push_back(p);
  auto lemma = [&](const char *name, FactKind k, rw::Asm a) {
    rw::RuleDef r;
    r.name = name;
    r.root = Op::NumOps;
    r.lemma = k;
    r.cls = "lin";
    r.code = a.take();
    rs.rules.push_back(std::move(r));
  };
  lemma("t.cancel", FactKind::Diff,
        rw::Asm().lindiff(0, 1, 0, 1).width(0, 2).ieq(0, 2).conclDiff(0, 1, 1));
  lemma("t.ne", FactKind::Ne,
        rw::Asm()
            .assume(0, {0, 1})
            .factDiff(0, 1, 0)
            .iconst(1, 0)
            .ine(0, 1)
            .conclNe(0, 1));
  rs.finish();
  CHECK(rs.byAtom[size_t(FactKind::Ne)].size() == 1 &&
            std::all_of(rs.byOp.begin(), rs.byOp.end(),
                        [](const auto &v) { return v.empty(); }),
        "lemmas are indexed by atom, not by operator");
  CHECK(rs.json().find("\"kind\":\"lemma\"") != std::string::npos &&
            rs.json().find("\"premise\":\"T-NE\"") != std::string::npos &&
            rs.obligationHash(0).rfind("fnv1a64:", 0) == 0,
        "the rule file has lemmas, premises and obligation hashes");
  ArenaLog log(os, rs.hash());
  log.setNames(&B);
  A.setLog(&log);
  // a = (x + 4) - (-(3 * y)), b = 3y + x + 9: a - b = -5 (mod 2^8)
  Expr ea = mk<BSUB>(mk<BADD>(x, n8(4)), mk<BNEG>(mk<BMUL>(n8(3), y)));
  Expr eb = mk<BADD>(mk<BMUL>(n8(3), y), x, n8(9));
  B.importRoot(mk<EQ>(ea, eb));
  NodeId a = B.import(ea), b = B.import(eb);
  rw::Machine M(A);
  M.setRules(&rs);
  mpz_class t, c;
  CHECK(M.linDiff(a, b, t, c) && t == 8 && c == 251, "linear difference");
  // 2x vs 2y + 1: odd difference, t = 1
  NodeId tx = B.import(mk<BMUL>(n8(2), x)),
         ty = B.import(mk<BADD>(mk<BMUL>(n8(2), y), n8(1)));
  CHECK(M.linDiff(tx, ty, t, c) && t == 1 && c == 255,
        "linear difference with a variable part");
  Firing top;
  FactId id(0);
  llvm::SmallVector<mpz_class, 2> ints;
  const NodeId ab[] = {a, b};
  CHECK(M.prove(top, FactKind::Ne, ab, id, ints) &&
            (id.v & Firing::kPendingFact) && top.lemmas.size() == 2 &&
            top.lemmas[0].kind == FactKind::Diff &&
            top.lemmas[1].rec.hints.size() == 1 &&
            top.lemmas[1].rec.premises.size() == 1,
        "prove: the diff lemma first, cited by the ne lemma, which assumes");
  const NodeId ba[] = {tx, ty};
  CHECK(!M.prove(top, FactKind::Diff, ba, id, ints) && top.lemmas.size() == 2,
        "a failed proof leaves no lemma");
  top.hints.push_back(id);
  M.stateLemmas(top);
  CHECK(top.lemmas.empty() && !(top.hints[0].v & Firing::kPendingFact) &&
            A.premisesUsed().size() == 1,
        "stateLemmas states the facts and resolves the hints");
  Firing again;
  CHECK(M.prove(again, FactKind::Ne, ab, id, ints) && id.v == top.hints[0].v &&
            again.lemmas.empty(),
        "a stated fact is answered by its id");
  A.logQuery();
  CHECK(text.find("\"t\":\"f\"") != std::string::npos &&
            text.find("\"atom\":\"diff\"") != std::string::npos &&
            text.find("\"ints\":[\"251\"]") != std::string::npos &&
            text.find("\"assume\":[[\"T-NE\"") != std::string::npos,
        "f steps and premises in the log");
  A.setLog(nullptr);
  llvm::outs() << "test: facts ok\n";
}

// Facts in dry runs (P3b; docs/design/Arena.md, "Dry-run estimators"): a dry
// run proves from the state a build starts from. Test estimators: prove a
// diff atom over the root's arguments; prove one over a planned node.
bool dryProveArgs(rw::Machine &M, const rw::RuleDef &, rw::Candidate &c,
                  NodeId &out, const char *&) {
  Arena &A = M.arena();
  const NodeId lr[] = {A.arg(c.root, 0), A.arg(c.root, 1)};
  FactId id(0);
  llvm::SmallVector<mpz_class, 2> ints;
  if (!M.prove(c.rec, FactKind::Diff, lr, id, ints))
    return false;
  out = M.mkBool(ints[0] == 0);
  return true;
}
bool dryProvePlanned(rw::Machine &M, const rw::RuleDef &, rw::Candidate &c,
                     NodeId &out, const char *&) {
  const NodeId a = M.arena().arg(c.root, 0);
  const NodeId p = M.mk(Op::BNeg, {a}); // not in the arena: planned
  const NodeId pa[] = {p, a};
  FactId id(0);
  llvm::SmallVector<mpz_class, 2> ints;
  if (!M.prove(c.rec, FactKind::Diff, pa, id, ints))
    return false;
  out = p;
  return true;
}
bool noBuiltin(rw::Machine &, NodeId, NodeId &, Firing &, const char *&) {
  return false;
}

void testFactsDry() {
  ExprFactory f;
  Expr x = bv(f, "x", 8), y = bv(f, "y", 8);
  auto n8 = [&](unsigned v) { return op::bv::bvnum(mpz_class(v), 8, f); };
  rw::RuleSet rs;
  rw::PremiseDef p;
  p.name = "T-NE";
  p.nodes = 2;
  p.statement = "the nodes differ";
  p.smt = "(not (= $0 $1))";
  rs.premises.push_back(p);
  auto add = [&](const char *name, Op root, FactKind k, rw::Asm a) {
    rw::RuleDef r;
    r.name = name;
    r.root = root;
    r.lemma = k;
    r.cls = "lin";
    r.code = a.take();
    rs.rules.push_back(std::move(r));
  };
  add("t.cancel", Op::NumOps, FactKind::Diff,
      rw::Asm().lindiff(0, 1, 0, 1).width(0, 2).ieq(0, 2).conclDiff(0, 1, 1));
  add("t.ne", Op::NumOps, FactKind::Ne,
      rw::Asm()
          .assume(0, {0, 1})
          .factDiff(0, 1, 0)
          .iconst(1, 0)
          .ine(0, 1)
          .conclNe(0, 1));
  // a rewrite rule whose match cites a fact: a = b -> false when a != b
  add("t.eq-ne", Op::Eq, FactKind::NumKinds,
      rw::Asm()
          .op(0, Op::Eq)
          .arg(0, 0, 1)
          .arg(0, 1, 2)
          .factNe(1, 2)
          .mkbool(3, false)
          .result(3));
  auto builtin = [&](const char *name, rw::EstimateFn est) {
    rw::RuleDef r;
    r.name = name;
    r.root = Op::Eq;
    r.cls = "lin";
    r.builtin = noBuiltin;
    r.estimate = est;
    rs.rules.push_back(std::move(r));
  };
  builtin("t.dry-args", dryProveArgs);
  builtin("t.dry-planned", dryProvePlanned);
  rs.finish();
  const rw::RuleDef &eqNe = rs.rules[2], &dryArgs = rs.rules[3],
                    &dryPlanned = rs.rules[4];
  CHECK(eqNe.estimate == rw::estimateProgram, "a program estimates itself");

  // a = (x + 4) - (-(3 * y)), b = 3y + x + 9: a - b = -5, a != b
  Expr ea = mk<BSUB>(mk<BADD>(x, n8(4)), mk<BNEG>(mk<BMUL>(n8(3), y)));
  Expr eb = mk<BADD>(mk<BMUL>(n8(3), y), x, n8(9));
  auto setup = [&](Arena &A, ExprBridge &B) {
    B.importRoot(mk<EQ>(ea, eb));
    return B.import(mk<EQ>(ea, eb));
  };
  const char *label = nullptr;
  bool unsupported = false;
  NodeId out;

  // the failure memo: a failed proof over a row a rejected speculation gave
  // back does not answer for the node that reuses the row
  {
    Arena A;
    ExprBridge B(A, f);
    setup(A, B);
    rw::Machine M(A);
    M.setRules(&rs);
    const NodeId xa = B.import(x), ya = B.import(y);
    const NodeId n1 = M.mkNum(mpz_class(1L), 8);
    uint32_t row = 0;
    {
      Arena::Speculation spec(A);
      const NodeId u = M.mk(Op::BAdd, {ya, n1}); // y + 1 - x: not a numeral
      row = u.v;
      FactId id(0);
      llvm::SmallVector<mpz_class, 2> ints;
      Firing top;
      const NodeId ux[] = {u, xa};
      CHECK(!M.prove(top, FactKind::Diff, ux, id, ints),
            "no diff of y + 1 and x");
      spec.reject();
    }
    const NodeId w = M.mk(Op::BAdd, {xa, n1}); // x + 1 - x = 1
    CHECK(w.v == row, "the row is reused");
    rw::Candidate c;
    c.root = M.mk(Op::Eq, {w, xa});
    c.rec.ruleId = 3;
    CHECK(M.dryBuild(dryArgs, c, out, label, nullptr, unsupported) &&
              !unsupported && c.rec.lemmas.size() == 1 &&
              c.rec.lemmas[0].ints[0] == 1,
          "a dry run proves the diff of the node at a reused row");
  }

  // the estimator of a program replays the fact a match cited from its
  // candidate: after a build of another candidate (its hint read), and
  // after a match into another candidate (its lemmas pending there)
  {
    Arena A;
    ExprBridge B(A, f);
    const NodeId root = setup(A, B);
    rw::Machine M(A);
    M.setRules(&rs);
    rw::Candidate c1;
    CHECK(M.match(eqNe, root, c1) && c1.rec.hints.size() == 1 &&
              c1.rec.lemmas.size() == 2,
          "the match cites a != b, proved by two lemmas");
    rw::Candidate c2 = c1;
    c1.rec.lemmas.clear(); // the matched candidate is gone
    CHECK(M.dryBuild(eqNe, c2, out, label, nullptr, unsupported) &&
              !unsupported && out.valid(),
          "a dry run reads its own candidate's pending lemmas");
  }
  {
    Arena A;
    ExprBridge B(A, f);
    const NodeId root = setup(A, B);
    rw::Machine M(A);
    M.setRules(&rs);
    rw::Candidate c;
    CHECK(M.match(eqNe, root, c), "the match cites a != b");
    {
      Arena::Speculation spec(A);
      rw::Candidate b = c;
      NodeId built;
      CHECK(M.build(eqNe, b, built, label) && built.valid(),
            "the build replays the hint");
      spec.reject();
    }
    CHECK(M.dryBuild(eqNe, c, out, label, nullptr, unsupported) &&
              !unsupported && out.valid(),
          "a dry run after a build reads the hints from the first");
  }

  // a fact over a planned node: the dry run gives up (the lemma programs
  // read nodes in the arena)
  {
    Arena A;
    ExprBridge B(A, f);
    const NodeId root = setup(A, B);
    rw::Machine M(A);
    M.setRules(&rs);
    rw::Candidate c;
    c.root = root;
    c.rec.ruleId = 4;
    M.dryBuild(dryPlanned, c, out, label, nullptr, unsupported);
    CHECK(unsupported && M.plan().size() == 1 && c.rec.lemmas.empty(),
          "a fact over a planned node gives the dry run up");
  }

  // the memo of stated facts names rows of the table (Rewriter::checkIds)
  {
    Arena A;
    ExprBridge B(A, f);
    setup(A, B);
    NodeId a = B.import(ea), b = B.import(eb);
    rw::Machine M(A);
    M.setRules(&rs);
    Firing top;
    FactId id(0);
    llvm::SmallVector<mpz_class, 2> ints;
    const NodeId ab[] = {a, b};
    CHECK(M.prove(top, FactKind::Ne, ab, id, ints), "a != b");
    CHECK(!M.factBeyond(A.size()).valid(), "no stated fact yet");
    M.stateLemmas(top);
    const uint32_t hi = std::max(a.v, b.v);
    CHECK(!M.factBeyond(A.size()).valid() && M.factBeyond(hi) == NodeId(hi),
          "factBeyond names the first node of a stated fact past the rows");
  }
  llvm::outs() << "test: facts in dry runs ok\n";
}

//===----------------------------------------------------------------------===//
// dropdefs: the order of the dropped definitions
//===----------------------------------------------------------------------===//

// y = x + 1 and x = z + 5 and z != 0: x occurs in y's definition, so only y
// is droppable in the first pass; with that conjunct gone x has one use and
// drops in the second. onDrop is called once per pass, in drop order, and a
// later pass's atom may occur in an earlier pass's term (x in y = x + 1):
// the order a model extends by (the reverse of this one).
void testDropDefs() {
  ExprFactory f;
  Expr x = bv(f, "x", 8), y = bv(f, "y", 8), z = bv(f, "z", 8);
  Arena A;
  ExprBridge B(A, f);
  B.importRoot(mk<AND>(mk<EQ>(y, mk<BADD>(x, num(f, 1, 8))),
                       mk<EQ>(x, mk<BADD>(z, num(f, 5, 8))),
                       mk<NEQ>(z, num(f, 0, 8))));
  const NodeId xa = B.import(x), ya = B.import(y), za = B.import(z);
  solve::Stats st;
  std::vector<std::vector<NodeId>> rounds;
  const uint64_t n = solve::dropDefs(
      A, st, nullptr, [&](llvm::ArrayRef<std::pair<NodeId, NodeId>> defs) {
        std::vector<NodeId> atoms;
        for (const auto &d : defs)
          atoms.push_back(d.second);
        rounds.push_back(std::move(atoms));
      });
  CHECK(n == 2 && st.dropped == 2, "drop-def drops two definitions");
  CHECK(rounds.size() == 2, "drop-def took two rounds");
  if (rounds.size() == 2) {
    CHECK(rounds[0].size() == 1 && rounds[0][0] == ya,
          "the first pass drops y's definition");
    CHECK(rounds[1].size() == 1 && rounds[1][0] == xa,
          "the second pass drops x's definition");
  }
  (void)za;
  VERIFY(A);
  llvm::outs() << "test: drop-def order ok\n";
}

} // namespace

int main(int argc, char **argv) {
  if (argc >= 2 && std::strcmp(argv[1], "bench") == 0)
    return bench(argc >= 3 ? unsigned(std::atoi(argv[2])) : 100000);
  if (argc >= 2 && std::strcmp(argv[1], "fuzz") == 0) {
    testFuzz(argc >= 3 ? unsigned(std::atoi(argv[2])) : 500);
    llvm::outs() << "failures: " << failures << "\n";
    return failures ? 1 : 0;
  }
  if (argc >= 3 && std::strcmp(argv[1], "index-mutant") == 0) {
    // the index fuzz with one maintenance site dropped: must stop with
    // arena.index (test/Expr/arena.test)
    const llvm::StringRef site(argv[2]);
    const uint8_t drop = site == "mk"          ? Arena::kIndexSiteMk
                         : site == "kill"      ? Arena::kIndexSiteKill
                         : site == "patch-out" ? Arena::kIndexSitePatchOut
                         : site == "patch-in"  ? Arena::kIndexSitePatchIn
                         : site == "hash"      ? Arena::kIndexSiteHash
                                               : 0;
    if (!drop) {
      llvm::errs() << "unknown site\n";
      return 2;
    }
    testIndexFuzz(500, drop);
    llvm::errs() << "no crash\n";
    return 0;
  }
  if (argc >= 3 && std::strcmp(argv[1], "trunc-mutant") == 0) {
    // the truncation fuzz with one restore skipped: must stop with
    // arena.truncate (test/Expr/arena.test)
    const llvm::StringRef site(argv[2]);
    const uint16_t drop = site == "nodes"      ? Arena::kTruncNodes
                          : site == "edges"    ? Arena::kTruncEdges
                          : site == "uses"     ? Arena::kTruncUses
                          : site == "index"    ? Arena::kTruncIndex
                          : site == "leaves"   ? Arena::kTruncLeaves
                          : site == "keys"     ? Arena::kTruncKeys
                          : site == "wide"     ? Arena::kTruncWide
                          : site == "leaf-ids" ? Arena::kTruncLeafIds
                          : site == "alive"    ? Arena::kTruncAlive
                          : site == "fanouts"  ? Arena::kTruncFanouts
                                               : 0;
    if (!drop) {
      llvm::errs() << "unknown site\n";
      return 2;
    }
    testTruncFuzz(500, drop);
    llvm::errs() << "no crash\n";
    return 0;
  }
  if (argc >= 3 && std::strcmp(argv[1], "rules-json") == 0) {
    // the rule file of a rule set (utils/arena-obligations.py reads it)
    const bool dag = argc >= 4 && std::strcmp(argv[3], "dag") == 0;
    std::error_code ec;
    llvm::raw_fd_ostream os(argv[2], ec, llvm::sys::fs::OF_Text);
    if (ec) {
      llvm::errs() << "sea-arena-test: " << argv[2] << ": " << ec.message()
                   << "\n";
      return 1;
    }
    os << (dag ? rw::bvSliceDag() : rw::bvSlice()).json();
    return 0;
  }
  if (argc >= 4 && std::strcmp(argv[1], "emit") == 0)
    return emit(argv[2], argv[3]);
  if (argc >= 2)
    return crash(argv[1]);
  testRoundTrip();
  testUses();
  testHashcons();
  testShared();
  testLookupCone();
  testMemo();
  testGuards();
  testFuzz(500);
  testIndexFuzz(500);
  testTruncFuzz(500);
  testNoTrace();
  testTermOrder();
  testLog();
  testRules();
  testWordArith();
  testLinDiff();
  testFacts();
  testFactsDry();
  testDropDefs();
  llvm::outs() << "failures: " << failures << "\n";
  return failures ? 1 : 0;
}
