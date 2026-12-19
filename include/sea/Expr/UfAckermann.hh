// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#pragma once
// Eager Ackermann lowering of uninterpreted functions (UFs;
// docs/design/UninterpretedFunctions.md, section 5).
//
// A UF is an Expr function: a declaration FDECL named `fn.<name>` with a
// domain (arity above 0), applied as FAPP(decl, args...). Two sources:
// the math ops sea-vc --fp-math=uf abstracts (isFpMathUf),
// FAPP(fn.sea.fp.<op>.fT[.<mode>.ulp<n>], x), (bv w) -> (bv w); and a
// sea.call of a `sea.uf` declaration @f, FAPP(fn.f, a_1, ..., a_n), each
// argument and the result a bit-vector of its type's width (section 7). An
// encoding step of the solver-facing query, after the boundary
// (SeaOpSem::solverTerm) and before the Ackermann lowering of arrays
// (Ackermann.hh), which then sees no UF: every distinct application f(a_k)
// (a_k the argument tuple) becomes a fresh constant u_{f,k} of the range
// sort (`ack.<f>.<k>`), with the functional-consistency constraints
//
//     /\_i a_k[i] = a_l[i]  ->  u_{f,k} = u_{f,l}        for k < l
//
// and each argument named by a fresh constant, `ack.<f>.<k>.arg = a_k` for
// a 1-ary function, `ack.<f>.<k>.arg.<i> = a_k[i]` for an n-ary one: the
// argument stays in the query when no pair mentions it, so every model
// fixes its value (a model's table is keyed by it; Bitwuzla reads an FP
// term's bits only if their constraint was in the check). The table entry
// is the tuple, never a concatenation of the arguments (section 7, 9.7).
//
// The lowered query is equisatisfiable with "some function of these sorts".
// Always eager, whatever --ackermannize says and for every solver: after it
// no application of a UF is left (UninterpretedFunctions.md, D2).
// Congruence is per function (the pairs of one declaration): a declaration
// kind without it (a nondeterministic model, an open question) would skip
// pairs() for its declarations and keep everything else.
//
// Only the premise-free pair deciders apply (an invariant, tested), per
// argument component: two applications whose components have the same
// linear forms (LinearForms) share one constant; a component with the same
// symbolic part and different numerals, a residue difference, leaf by leaf
// (LeafDecider without values) or the difference decider without the layout
// values (DiffDecider) apart drops the pair, each an exact identity of
// w-bit arithmetic; a component with equal linear forms is left out of the
// premise (true). None of the memory drops of the array lowering (the
// stride rule, --ack-own, --ack-arm, --narrow-offsets, the cells plan, the
// layout values) is reachable from here: this class has no access origins,
// no tables and no values.
//
// Binders: a query with a quantifier or a lambda is not lowered (an
// application may depend on a bound variable); the caller refuses it
// (vc.uf-binder).
//
// The table of applications (9.3, 9.8): addApplication() takes applications
// from any source before lower(); lower() adds those of the query. Each
// table entry keeps the application terms merged into it.
//
// Fresh names: `ack.<f>.<k>[.arg[.<i>]]` with a user's symbol in <f> could
// meet another function's (a function `f.1.arg` against `f`'s arguments):
// nameClash() reports the first such name, which the caller refuses.
//
// The model (UfModel): the model of the lowered query has values for the
// arguments and the constants; each UF becomes the finite function
// {value(a_k) -> value(u_k)} with default 0 elsewhere. UfModel is a
// solver::Model whose eval replaces every application by that function's
// value at its arguments' values, then evaluates the rest by the next model.

#include "sea/Expr/Ackermann.hh"
#include "sea/Expr/DiffDecider.hh"
#include "sea/Expr/Expr.hh"
#include "sea/Expr/LinearForms.hh"
#include "sea/Expr/Smt/Model.hh"
#include "sea/Support/Stats.h"

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/raw_ostream.h"

#include <cstdint>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace expr {

namespace uf {
/// The prefix of every UF declaration's name (D6), reserved in the
/// unique-name check (sea::verifyUniqueNames).
inline constexpr llvm::StringLiteral kPrefix = "fn.";

/// The name of a declaration (its first kid printed).
inline std::string declName(ENode *decl) {
  std::ostringstream os;
  os << *decl->first();
  return os.str();
}

/// A UF declaration: an FDECL with a domain whose name starts with fn.
inline bool isDecl(ENode *n) {
  return isOpX<FDECL>(n) && op::bind::domainSz(Expr(n)) > 0 &&
         llvm::StringRef(declName(n)).starts_with(kPrefix);
}

/// An application of a UF declaration.
inline bool isApp(ENode *n) {
  return isOpX<FAPP>(n) && n->arity() >= 2 && isDecl(n->first());
}

/// The declaration fn.<name> of a function (bv w_1) ... (bv w_n) -> (bv r)
/// (n = \p argWidths.size() > 0).
inline Expr bvDecl(const std::string &name, llvm::ArrayRef<unsigned> argWidths,
                   unsigned resultWidth, ExprFactory &ef) {
  assert(!argWidths.empty() && "a UF has arguments");
  ExprVector sig;
  for (unsigned w : argWidths)
    sig.push_back(op::bv::bvsort(w, ef));
  sig.push_back(op::bv::bvsort(resultWidth, ef));
  return op::bind::fdecl(mkTerm<std::string>(std::string(kPrefix) + name, ef),
                         sig);
}

/// The declaration fn.<name> of a function (bv w) -> (bv w).
inline Expr bvDecl(const std::string &name, unsigned w, ExprFactory &ef) {
  return bvDecl(name, llvm::ArrayRef<unsigned>{w}, w, ef);
}
} // namespace uf

/// The lowering (see the header). One instance per query; it keeps the table
/// UfModel needs: destroy it before the ExprFactory.
class UfAckermann {
public:
  struct Stats {
    uint64_t apps = 0;  ///< distinct applications (after sharing)
    uint64_t pairs = 0; ///< application pairs, n(n-1)/2
    /// dropped pairs, by the reason of the first component decided apart
    uint64_t numeralPairs = 0, offsetPairs = 0, residuePairs = 0, leafPairs = 0,
             deciderPairs = 0;
    uint64_t constraints = 0; ///< constraints added (the other pairs)
  };
  /// One distinct application: its arguments (lowered: in terms of the
  /// fresh constants of inner applications), the fresh constant standing
  /// for its value, the fresh constants naming the arguments, each
  /// argument's linear form (group, offset) and the application terms
  /// merged into it.
  struct App {
    std::vector<Expr> args;
    Expr value;
    /// the fresh constants naming the arguments (argNames[i] = args[i] is
    /// conjoined)
    std::vector<Expr> argNames;
    std::vector<std::pair<size_t, mpz_class>> forms;
    std::vector<Expr> terms;
  };
  struct Function {
    Expr decl;
    std::vector<App> apps;
    Stats stats;
  };

  /// Adds an application (a UF application term) to the table from a source
  /// other than the query (9.3); lowered by lower() with the query's, its
  /// constant and pairs conjoined. Call before lower().
  void addApplication(const Expr &app) {
    assert(uf::isApp(app.get()) && "not a UF application");
    m_extra.push_back(app);
  }

  /// Scans \p root: counts the UF applications and the binders. Called by
  /// lower() if not called before.
  void analyze(const Expr &root) {
    m_analyzed = true;
    std::unordered_set<ENode *> seen;
    std::vector<ENode *> stack{root.get()};
    for (const Expr &e : m_extra)
      stack.push_back(e.get());
    while (!stack.empty()) {
      ENode *n = stack.back();
      stack.pop_back();
      if (!seen.insert(n).second)
        continue;
      if (uf::isApp(n))
        ++m_appTerms;
      if (isOpX<FORALL>(n) || isOpX<EXISTS>(n) || isOpX<LAMBDA>(n))
        ++m_binders;
      if (ackermann_detail::isLeaf(n))
        continue;
      for (size_t i = 0; i < n->arity(); ++i)
        stack.push_back(n->arg(i));
    }
  }
  /// UF application terms (distinct nodes) in the analyzed query.
  uint64_t applicationTerms() const { return m_appTerms; }
  /// Quantifier / lambda nodes in the analyzed query: with an application,
  /// nothing is lowered (the caller refuses: vc.uf-binder).
  uint64_t binders() const { return m_binders; }

  /// The difference decider (DiffDecider.hh) without values, as the array
  /// lowering's --ack-decider.
  void setDecider(bool on, DiffDecider::Options opt = DiffDecider::Options()) {
    m_deciderOn = on;
    m_deciderOpt = opt;
  }

  /// \p root with every UF application replaced by its constant and the
  /// constraints conjoined; \p root itself if it has no application, or a
  /// binder (binders()).
  Expr lower(const Expr &root) {
    using namespace ackermann_detail;
    if (!m_analyzed)
      analyze(root);
    if (m_appTerms == 0 || m_binders) {
      m_identity = true;
      return root;
    }
    auto node = [&](ENode *n, llvm::SmallVectorImpl<Expr> &kids) -> Expr {
      if (!uf::isApp(n))
        return withKids(n, kids);
      return read(n, kids);
    };
    auto leaf = [](ENode *n) { return Expr(n); };
    for (const Expr &e : m_extra)
      (void)rewriteDag(e, m_memo, m_keep, leaf, node);
    Expr body = rewriteDag(root, m_memo, m_keep, leaf, node);
    std::vector<Expr> conj{body};
    for (Function &f : m_funcs) {
      for (const App &ap : f.apps)
        for (size_t i = 0; i < ap.args.size(); ++i)
          conj.push_back(mk<EQ>(ap.argNames[i], ap.args[i]));
      pairs(f, conj);
    }
    return conj.size() == 1 ? body : mknary<AND>(conj.begin(), conj.end());
  }

  /// A fresh name that two functions' constants share (empty: none). The
  /// lowered query is then wrong: the caller refuses it.
  const std::string &nameClash() const { return m_nameClash; }

  /// Does \p e contain a UF application? Memoized (across calls).
  bool mentions(const Expr &e) {
    std::vector<std::pair<ENode *, bool>> stack{{e.get(), false}};
    while (!stack.empty()) {
      auto [n, expanded] = stack.back();
      if (m_mentions.count(n)) {
        stack.pop_back();
        continue;
      }
      if (ackermann_detail::isLeaf(n)) {
        stack.pop_back();
        m_mentions.emplace(n, false);
        m_keep.push_back(Expr(n));
        continue;
      }
      if (!expanded) {
        stack.back().second = true;
        for (size_t i = 0; i < n->arity(); ++i)
          if (!m_mentions.count(n->arg(i)))
            stack.push_back({n->arg(i), false});
        continue;
      }
      stack.pop_back();
      bool h = uf::isApp(n);
      for (size_t i = 0; i < n->arity() && !h; ++i)
        h = m_mentions.at(n->arg(i));
      m_mentions.emplace(n, h);
      m_keep.push_back(Expr(n));
    }
    return m_mentions.at(e.get());
  }

  /// The node lower() made of \p n (null: not in its input).
  Expr image(const Expr &n) const {
    if (m_identity)
      return n;
    auto it = m_memo.find(n.get());
    return it == m_memo.end() ? Expr() : it->second;
  }

  const std::vector<Function> &functions() const { return m_funcs; }
  /// The position of \p decl in functions(); -1 if it has no application.
  long functionIndex(ENode *decl) const {
    auto it = m_index.find(decl);
    return it == m_index.end() ? -1 : long(it->second);
  }
  /// Is \p app (an application term) one of the lowered query's
  /// applications, so its arguments are named in the query?
  bool lowered(ENode *app) const {
    return uf::isApp(app) && !m_identity && m_memo.count(app);
  }
  /// The sum of the functions' counters.
  Stats total() const {
    Stats t;
    for (const Function &f : m_funcs) {
      t.apps += f.stats.apps;
      t.pairs += f.stats.pairs;
      t.numeralPairs += f.stats.numeralPairs;
      t.offsetPairs += f.stats.offsetPairs;
      t.residuePairs += f.stats.residuePairs;
      t.leafPairs += f.stats.leafPairs;
      t.deciderPairs += f.stats.deciderPairs;
      t.constraints += f.stats.constraints;
    }
    return t;
  }

  /// One `<key>: <decl name>` line per function with its counters (sea-vc
  /// `vc.ackermann-uf`): apps, pairs, the dropped pairs by reason,
  /// constraints.
  void report(sea::stats::Report &r, llvm::StringRef key) const {
    for (const Function &f : m_funcs) {
      const Stats &s = f.stats;
      r.line(key.str())
          .value(uf::declName(f.decl.get()))
          .kv("apps", s.apps)
          .kv("pairs", s.pairs)
          .kv("numeral-pairs", s.numeralPairs)
          .kv("offset-pairs", s.offsetPairs)
          .kv("residue-pairs", s.residuePairs)
          .kv("leaf-pairs", s.leafPairs)
          .kv("decider-pairs", s.deciderPairs)
          .kv("constraints", s.constraints);
    }
  }

private:
  /// The fresh constant of a new application of function \p f (of sort
  /// \p sort, default the range; its name with \p suffix).
  Expr freshConstant(const Function &f, llvm::StringRef suffix = "",
                     Expr sort = Expr()) {
    std::string name;
    llvm::raw_string_ostream os(name);
    os << "ack." << uf::declName(f.decl.get()) << "." << f.apps.size()
       << suffix;
    if (!m_names.insert(os.str()).second && m_nameClash.empty())
      m_nameClash = os.str();
    if (!sort)
      sort = op::bind::rangeTy(f.decl);
    return op::bind::mkConst(mkTerm<std::string>(os.str(), f.decl->efac()),
                             sort);
  }

  /// The linear forms of width \p w.
  ackermann_detail::LinearForms &forms(unsigned w) {
    return m_forms.try_emplace(w, w).first->second;
  }

  /// The constant of application \p n (kids: the lowered declaration and
  /// arguments): an existing one when every argument's linear form is the
  /// one of an application already read, else a new one.
  Expr read(ENode *n, llvm::SmallVectorImpl<Expr> &kids) {
    ENode *decl = n->first();
    const size_t arity = op::bind::domainSz(Expr(decl));
    assert(kids.size() == arity + 1 && "an application of its declaration");
    auto [fi, freshF] = m_index.emplace(decl, m_funcs.size());
    if (freshF)
      m_funcs.push_back(Function{Expr(decl), {}, {}});
    Function &f = m_funcs[fi->second];
    std::vector<std::pair<size_t, mpz_class>> key;
    for (size_t i = 0; i < arity; ++i) {
      unsigned w = op::bv::width(op::bind::domainTy(f.decl, i));
      ackermann_detail::LinearForms &lf = forms(w);
      const ackermann_detail::Linear &lin = lf.of(kids[i + 1].get());
      auto g = m_groups.emplace(lf.key(lin), m_groups.size()).first;
      if (g->second == m_groupKey.size())
        m_groupKey.push_back(&g->first);
      key.emplace_back(g->second, lin.c);
    }
    auto &byKey = m_byKey[fi->second];
    auto [p, fresh] = byKey.emplace(key, f.apps.size());
    if (!fresh) {
      f.apps[p->second].terms.push_back(Expr(n));
      return f.apps[p->second].value;
    }
    App ap;
    ap.value = freshConstant(f);
    for (size_t i = 0; i < arity; ++i) {
      ap.args.push_back(kids[i + 1]);
      std::string suffix =
          arity == 1 ? std::string(".arg") : ".arg." + std::to_string(i);
      ap.argNames.push_back(
          freshConstant(f, suffix, op::bind::domainTy(f.decl, i)));
    }
    ap.forms = std::move(key);
    ap.terms.push_back(Expr(n));
    Expr r = ap.value;
    f.apps.push_back(std::move(ap));
    ++f.stats.apps;
    return r;
  }

  /// Why components \p i of applications \p a and \p b are never equal
  /// (a counter of Stats), or null: they may be.
  uint64_t Stats::*apart(const Function &f, const App &a, const App &b,
                         size_t i) {
    unsigned w = op::bv::width(op::bind::domainTy(f.decl, i));
    const auto &[ga, ca] = a.forms[i];
    const auto &[gb, cb] = b.forms[i];
    if (ga == gb)
      // S + c_a = S + c_b is false iff c_a != c_b
      return ca == cb  ? nullptr
             : ga == 0 ? &Stats::numeralPairs
                       : &Stats::offsetPairs;
    unsigned t =
        Ackermannizer::diffTrailingZeros(*m_groupKey[ga], *m_groupKey[gb], w);
    mpz_class dc = cb - ca;
    if (t > 0 && Ackermannizer::mpzTrailingZeros(dc, w) < t)
      return &Stats::residuePairs;
    auto &leaf = m_leaves[w];
    if (!leaf)
      leaf = std::make_unique<LeafDecider>(w, nullptr);
    if (leaf->neverEqual(a.args[i].get(), b.args[i].get()))
      return &Stats::leafPairs;
    if (m_deciderOn) {
      auto &d = m_deciders[w];
      if (!d)
        d = std::make_unique<DiffDecider>(w, nullptr, m_deciderOpt);
      if (d->decide(a.args[i].get(), b.args[i].get()).verdict ==
          DiffDecider::Verdict::Never)
        return &Stats::deciderPairs;
    }
    return nullptr;
  }

  /// The constraints of the application pairs of \p f, conjoined to
  /// \p conj, with the premise-free drops (see the header).
  void pairs(Function &f, std::vector<Expr> &conj) {
    Stats &s = f.stats;
    const auto &as = f.apps;
    for (size_t k = 0; k < as.size(); ++k)
      for (size_t l = k + 1; l < as.size(); ++l) {
        ++s.pairs;
        uint64_t Stats::*why = nullptr;
        std::vector<Expr> premise;
        for (size_t i = 0; i < as[k].args.size() && !why; ++i) {
          why = apart(f, as[k], as[l], i);
          if (!why && as[k].forms[i] != as[l].forms[i])
            premise.push_back(mk<EQ>(as[k].args[i], as[l].args[i]));
        }
        if (why) {
          ++(s.*why);
          continue;
        }
        assert(!premise.empty() && "equal forms make one application");
        ++s.constraints;
        Expr eq = premise.size() == 1
                      ? premise.front()
                      : mknary<AND>(premise.begin(), premise.end());
        conj.push_back(mk<OR>(mk<NEG>(eq), mk<EQ>(as[k].value, as[l].value)));
      }
  }

  bool m_analyzed = false, m_identity = false;
  uint64_t m_appTerms = 0, m_binders = 0;
  bool m_deciderOn = true;
  DiffDecider::Options m_deciderOpt;
  std::vector<Expr> m_extra;
  std::vector<Function> m_funcs;
  std::unordered_map<ENode *, size_t> m_index;
  // per function: the (group, offset) of each argument -> application number
  std::unordered_map<
      size_t, std::map<std::vector<std::pair<size_t, mpz_class>>, size_t>>
      m_byKey;
  std::map<ackermann_detail::LinearForms::Key, size_t> m_groups{
      {ackermann_detail::LinearForms::Key(), 0}};
  std::vector<const ackermann_detail::LinearForms::Key *> m_groupKey{
      &m_groups.begin()->first};
  std::map<unsigned, ackermann_detail::LinearForms> m_forms;
  std::map<unsigned, std::unique_ptr<LeafDecider>> m_leaves;
  std::map<unsigned, std::unique_ptr<DiffDecider>> m_deciders;
  std::unordered_set<std::string> m_names;
  std::string m_nameClash;
  std::unordered_map<ENode *, Expr> m_memo;
  std::unordered_map<ENode *, bool> m_mentions;
  std::vector<Expr> m_keep;
};

/// The model of a query whose UFs were lowered (see the header): every
/// application f(a) is f's finite function at a's values (0 where no
/// application of the query has them, counted in defaulted()); the rest is
/// evaluated by \p next. The arguments are evaluated by \p next, which
/// must evaluate the lowered argument terms and the terms of the query
/// before the lowering (an AckermannModel for lowered arrays). Null if an
/// argument has no value. An application the query lacks (its result
/// unused, so no constraint mentions it) at an argument the next model
/// does not fix (a term, or NONDET: Bitwuzla's model of an FP term whose
/// bits no check constrained) leaves the term unfixed: unevaluated, or
/// NONDET with completion, as the solvers' models answer (unfixed()). The
/// replay gives such an application a value of its own (ModelSource::
/// ufValue at the run's argument values: the table's, else the default,
/// origin=default).
class UfModel : public sea::solver::Model {
public:
  /// A table key: the arguments' values (reduced numerals), in order.
  using Key = std::vector<mpz_class>;

  UfModel(sea::solver::Model &next, const UfAckermann &uf)
      : m_next(next), m_uf(uf), m_funcs(uf.functions().size()),
        m_built(uf.functions().size(), false) {}

  /// The finite function of function number \p f: argument values ->
  /// value (numerals), built from the next model on first use.
  const std::map<Key, Expr> &function(size_t f) {
    build(f);
    return m_funcs[f];
  }
  /// The value of \p decl at \p args (numerals, one per argument): the
  /// table's, or 0 when no application has those argument values
  /// (\p isDefault set).
  Expr apply(ENode *decl, llvm::ArrayRef<Expr> args, bool &isDefault) {
    long f = m_uf.functionIndex(decl);
    isDefault = true;
    unsigned w = op::bv::width(op::bind::rangeTy(Expr(decl)));
    if (f < 0) {
      // no application of this function is left in the query
      ++m_defaulted;
      return op::bv::bvnum(mpz_class(0UL), w, decl->efac());
    }
    build(size_t(f));
    auto it = m_funcs[f].find(keyOf(args));
    if (it == m_funcs[f].end()) {
      ++m_defaulted;
      return op::bv::bvnum(mpz_class(0UL), w, decl->efac());
    }
    isDefault = false;
    return it->second;
  }
  Expr apply(ENode *decl, const Expr &arg, bool &isDefault) {
    return apply(decl, llvm::ArrayRef<Expr>{arg}, isDefault);
  }
  /// Application pairs at one argument tuple with different values in the
  /// next model: 0 unless the constraints were not given to the solver (a
  /// bug).
  uint64_t inconsistent() const { return m_inconsistent; }
  /// Applications evaluated at argument values no application of the
  /// query has: default 0.
  uint64_t defaulted() const { return m_defaulted; }
  /// Evaluations of a term with an application the query lacks at an
  /// argument the next model does not fix: the term is not fixed either
  /// (a don't-care of the replay's validation).
  uint64_t unfixed() const { return m_unfixed; }

  Expr eval(Expr e, bool complete) override {
    using namespace ackermann_detail;
    if (!hasApp(e.get()))
      return m_next.eval(e, complete);
    bool broken = false, unfixed = false;
    Expr t = rewriteDag(
        e, m_memo, m_keep, [](ENode *n) { return Expr(n); },
        [&](ENode *n, llvm::SmallVectorImpl<Expr> &kids) -> Expr {
          if (broken || unfixed || !uf::isApp(n))
            return withKids(n, kids);
          std::vector<Expr> as;
          bool argUnfixed = false;
          for (size_t i = 1; i < kids.size() && !broken; ++i) {
            Expr a = m_next.eval(kids[i], /*complete=*/true);
            if (!a)
              broken = true;
            else if (!op::bv::is_bvnum(a))
              argUnfixed = true;
            as.push_back(a);
          }
          // an argument the next model does not fix (Bitwuzla: an FP
          // term whose bits no check constrained): free only for an
          // application the query lacks, whose result no constraint
          // mentions; one of the query's has its arguments named in the
          // query, so an unfixed one there stays a failure
          if (!broken && argUnfixed) {
            if (m_uf.lowered(n))
              broken = true;
            else
              unfixed = true;
          }
          if (broken || unfixed)
            return withKids(n, kids);
          bool dflt;
          return apply(n->first(), as, dflt);
        });
    if (broken || unfixed) {
      // a later evaluation must not reuse an image built on a failure or
      // around an application left in place
      m_memo.clear();
      if (broken)
        return Expr();
      // the term mentions an application the model leaves free: not fixed
      // by the model, as the solvers' models answer for a term they do not
      // fix (unevaluated; NONDET with completion)
      ++m_unfixed;
      return complete ? mk<NONDET>(e->efac()) : e;
    }
    return m_next.eval(t, complete);
  }

  /// A UF declaration's cell (\p arr a declaration, \p idx its argument, or
  /// for any arity an application of \p arr to numerals): a default iff no
  /// application of the query has those argument values; anything else:
  /// the next model's answer.
  bool defaultCell(Expr arr, Expr idx) override {
    if (!arr || !uf::isDecl(arr.get()))
      return m_next.defaultCell(arr, idx);
    long f = m_uf.functionIndex(arr.get());
    if (f < 0 || !idx)
      return true;
    std::vector<Expr> args;
    if (uf::isApp(idx.get()) && idx->first() == arr.get())
      for (size_t i = 1; i < idx->arity(); ++i)
        args.push_back(Expr(idx->arg(i)));
    else
      args.push_back(idx);
    for (const Expr &a : args)
      if (!a || !op::bv::is_bvnum(a))
        return true;
    build(size_t(f));
    return !m_funcs[f].count(keyOf(args));
  }

  void print(llvm::raw_ostream &o) const override {
    m_next.print(o);
    const auto &fs = m_uf.functions();
    for (size_t f = 0; f < fs.size(); ++f) {
      o << "; uf " << uf::declName(fs[f].decl.get()) << ":";
      if (m_built[f])
        for (const auto &[k, v] : m_funcs[f]) {
          o << " ";
          if (k.size() != 1)
            o << "(";
          for (size_t i = 0; i < k.size(); ++i)
            o << (i ? "," : "") << k[i].to_string();
          if (k.size() != 1)
            o << ")";
          o << "->" << v;
        }
      else
        o << " (not evaluated)";
      o << " else 0\n";
    }
  }

private:
  static Key keyOf(llvm::ArrayRef<Expr> args) {
    Key k;
    for (const Expr &a : args)
      k.push_back(ackermann_detail::reducedValue(a));
    return k;
  }

  void build(size_t f) {
    if (m_built[f])
      return;
    m_built[f] = true;
    for (const UfAckermann::App &ap : m_uf.functions()[f].apps) {
      Expr v = m_next.eval(ap.value, /*complete=*/true);
      bool ok = v && op::bv::is_bvnum(v);
      std::vector<Expr> as;
      for (const Expr &n : ap.argNames) {
        Expr a = m_next.eval(n, /*complete=*/true);
        ok = ok && a && op::bv::is_bvnum(a);
        as.push_back(a);
      }
      if (!ok) {
        ++m_inconsistent;
        continue;
      }
      unsigned w = op::bv::widthBvNum(v);
      Expr vn = op::bv::bvnum(ackermann_detail::reducedValue(v), w, v->efac());
      auto [it, fresh] = m_funcs[f].emplace(keyOf(as), vn);
      if (!fresh && it->second != vn)
        ++m_inconsistent;
    }
  }

  /// Does \p root contain a UF application? Memoized, iterative.
  bool hasApp(ENode *root) {
    using namespace ackermann_detail;
    std::vector<std::pair<ENode *, bool>> stack{{root, false}};
    while (!stack.empty()) {
      auto [n, expanded] = stack.back();
      if (m_has.count(n)) {
        stack.pop_back();
        continue;
      }
      if (isLeaf(n)) {
        stack.pop_back();
        m_has.emplace(n, false);
        m_keep.push_back(Expr(n));
        continue;
      }
      if (!expanded) {
        stack.back().second = true;
        for (size_t i = 0; i < n->arity(); ++i)
          if (!m_has.count(n->arg(i)))
            stack.push_back({n->arg(i), false});
        continue;
      }
      stack.pop_back();
      bool h = uf::isApp(n);
      for (size_t i = 0; i < n->arity() && !h; ++i)
        h = m_has.at(n->arg(i));
      m_has.emplace(n, h);
      m_keep.push_back(Expr(n));
    }
    return m_has.at(root);
  }

  sea::solver::Model &m_next;
  const UfAckermann &m_uf;
  std::vector<std::map<Key, Expr>> m_funcs;
  std::vector<bool> m_built;
  uint64_t m_inconsistent = 0, m_defaulted = 0, m_unfixed = 0;
  std::unordered_map<ENode *, Expr> m_memo;
  std::unordered_map<ENode *, bool> m_has;
  std::vector<Expr> m_keep;
};

} // namespace expr
