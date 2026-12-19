// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#pragma once
// Eager Ackermann lowering of uninterpreted functions (UFs;
// docs/design/UninterpretedFunctions.md, section 5).
//
// A UF is an Expr function: a declaration FDECL named `fn.<name>` with a
// domain (arity above 0), applied as FAPP(decl, args...). The first version
// has one source, sea.fp.exp under sea-vc --fp-exp=uf: FAPP(fn.sea.fp.exp.fT,
// x), (bv w) -> (bv w). An encoding step of the solver-facing query, after
// the boundary (SeaOpSem::solverTerm) and before the Ackermann lowering of
// arrays (Ackermann.hh), which then sees no UF: every distinct application
// f(a_k) becomes a fresh constant u_{f,k} of the range sort (`ack.<f>.<k>`),
// with the functional-consistency constraints
//
//     a_k = a_l  ->  u_{f,k} = u_{f,l}        for k < l
//
// and each argument named by a fresh constant, `ack.<f>.<k>.arg = a_k`: the
// argument stays in the query when no pair mentions it, so every model
// fixes its value (a model's table is keyed by it; Bitwuzla reads an FP
// term's bits only if their constraint was in the check).
//
// The lowered query is equisatisfiable with "some function of these sorts".
// Always eager, whatever --ackermannize says and for every solver: after it
// no application of a UF is left (UninterpretedFunctions.md, D2).
//
// Only the premise-free pair deciders apply (an invariant, tested): two
// applications with the same linear form of the argument (LinearForms)
// share one constant; same symbolic part and different numerals, a residue
// difference, leaf by leaf (LeafDecider without values) and the difference
// decider without the layout values (DiffDecider) drop a pair, each an exact
// identity of w-bit arithmetic. None of the memory drops of the array
// lowering (the stride rule, --ack-own, --ack-arm, --narrow-offsets, the
// cells plan, the layout values) is reachable from here: this class has no
// access origins, no tables and no values.
//
// Binders: a query with a quantifier or a lambda is not lowered (an
// application may depend on a bound variable); the caller refuses it
// (vc.uf-binder).
//
// The table of applications (9.3, 9.8): addApplication() takes applications
// from any source before lower(); lower() adds those of the query. Each
// table entry keeps the application terms merged into it.
//
// The model (UfModel): the model of the lowered query has values for the
// arguments and the constants; each UF becomes the finite function
// {value(a_k) -> value(u_k)} with default 0 elsewhere. UfModel is a
// solver::Model whose eval replaces every application by that function's
// value at its argument's value, then evaluates the rest by the next model.

#include "sea/Expr/Ackermann.hh"
#include "sea/Expr/DiffDecider.hh"
#include "sea/Expr/Expr.hh"
#include "sea/Expr/LinearForms.hh"
#include "sea/Expr/Smt/Model.hh"
#include "sea/Support/Stats.h"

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

/// The declaration fn.<name> of a function (bv w) -> (bv w).
inline Expr bvDecl(const std::string &name, unsigned w, ExprFactory &ef) {
  Expr s = op::bv::bvsort(w, ef);
  ExprVector sig{s, s};
  return op::bind::fdecl(mkTerm<std::string>(std::string(kPrefix) + name, ef),
                         sig);
}
} // namespace uf

/// The lowering (see the header). One instance per query; it keeps the table
/// UfModel needs: destroy it before the ExprFactory.
class UfAckermann {
public:
  struct Stats {
    uint64_t apps = 0;  ///< distinct applications (after sharing)
    uint64_t pairs = 0; ///< application pairs, n(n-1)/2
    uint64_t numeralPairs = 0, offsetPairs = 0, residuePairs = 0, leafPairs = 0,
             deciderPairs = 0;
    uint64_t constraints = 0; ///< constraints added (the other pairs)
  };
  /// One distinct application: its argument (lowered: in terms of the
  /// fresh constants of inner applications), the fresh constant standing
  /// for its value, the argument's linear form (group, offset) and the
  /// application terms merged into it.
  struct App {
    Expr arg;
    Expr value;
    /// the fresh constant naming the argument (argName = arg is conjoined)
    Expr argName;
    size_t group = 0;
    mpz_class offset;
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
        conj.push_back(mk<EQ>(ap.argName, ap.arg));
      pairs(f, conj);
    }
    return conj.size() == 1 ? body : mknary<AND>(conj.begin(), conj.end());
  }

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
    if (!sort)
      sort = op::bind::rangeTy(f.decl);
    return op::bind::mkConst(mkTerm<std::string>(os.str(), f.decl->efac()),
                             sort);
  }

  /// The constant of application \p n (kids: the lowered declaration and
  /// argument): an existing one when the argument's linear form is one
  /// already read, else a new one.
  Expr read(ENode *n, llvm::SmallVectorImpl<Expr> &kids) {
    assert(n->arity() == 2 && "the first version lowers 1-ary UFs only");
    ENode *decl = n->first();
    auto [fi, freshF] = m_index.emplace(decl, m_funcs.size());
    if (freshF)
      m_funcs.push_back(Function{Expr(decl), {}, {}});
    Function &f = m_funcs[fi->second];
    Expr arg = kids[1];
    unsigned w = op::bv::width(op::bind::domainTy(f.decl, 0));
    ackermann_detail::LinearForms &lf = m_forms.try_emplace(w, w).first->second;
    const ackermann_detail::Linear &lin = lf.of(arg.get());
    auto g = m_groups.emplace(lf.key(lin), m_groups.size()).first;
    if (g->second == m_groupKey.size())
      m_groupKey.push_back(&g->first);
    auto &byKey = m_byKey[fi->second];
    auto [p, fresh] =
        byKey.emplace(std::make_pair(g->second, lin.c), f.apps.size());
    if (!fresh) {
      f.apps[p->second].terms.push_back(Expr(n));
      return f.apps[p->second].value;
    }
    Expr r = freshConstant(f);
    Expr an = freshConstant(f, ".arg", op::bind::domainTy(f.decl, 0));
    f.apps.push_back(App{arg, r, an, g->second, lin.c, {Expr(n)}});
    ++f.stats.apps;
    return r;
  }

  /// The constraints of the application pairs of \p f, conjoined to
  /// \p conj, with the premise-free drops (see the header).
  void pairs(Function &f, std::vector<Expr> &conj) {
    unsigned w = op::bv::width(op::bind::domainTy(f.decl, 0));
    LeafDecider leaf(w, nullptr);
    Stats &s = f.stats;
    const auto &as = f.apps;
    for (size_t k = 0; k < as.size(); ++k)
      for (size_t l = k + 1; l < as.size(); ++l) {
        ++s.pairs;
        if (as[k].group == as[l].group) {
          // S + c_k = S + c_l is false: c_k != c_l (else one application)
          ++(as[k].group == 0 ? s.numeralPairs : s.offsetPairs);
          continue;
        }
        {
          unsigned t = Ackermannizer::diffTrailingZeros(
              *m_groupKey[as[k].group], *m_groupKey[as[l].group], w);
          mpz_class dc = as[l].offset - as[k].offset;
          if (t > 0 && Ackermannizer::mpzTrailingZeros(dc, w) < t) {
            ++s.residuePairs;
            continue;
          }
        }
        if (leaf.neverEqual(as[k].arg.get(), as[l].arg.get())) {
          ++s.leafPairs;
          continue;
        }
        if (m_deciderOn) {
          auto &d = m_deciders[w];
          if (!d)
            d = std::make_unique<DiffDecider>(w, nullptr, m_deciderOpt);
          if (d->decide(as[k].arg.get(), as[l].arg.get()).verdict ==
              DiffDecider::Verdict::Never) {
            ++s.deciderPairs;
            continue;
          }
        }
        ++s.constraints;
        conj.push_back(mk<OR>(mk<NEG>(mk<EQ>(as[k].arg, as[l].arg)),
                              mk<EQ>(as[k].value, as[l].value)));
      }
  }

  bool m_analyzed = false, m_identity = false;
  uint64_t m_appTerms = 0, m_binders = 0;
  bool m_deciderOn = true;
  DiffDecider::Options m_deciderOpt;
  std::vector<Expr> m_extra;
  std::vector<Function> m_funcs;
  std::unordered_map<ENode *, size_t> m_index;
  // per function: (group, offset) -> application number
  std::unordered_map<size_t, std::map<std::pair<size_t, mpz_class>, size_t>>
      m_byKey;
  std::map<ackermann_detail::LinearForms::Key, size_t> m_groups{
      {ackermann_detail::LinearForms::Key(), 0}};
  std::vector<const ackermann_detail::LinearForms::Key *> m_groupKey{
      &m_groups.begin()->first};
  std::map<unsigned, ackermann_detail::LinearForms> m_forms;
  std::map<unsigned, std::unique_ptr<DiffDecider>> m_deciders;
  std::unordered_map<ENode *, Expr> m_memo;
  std::unordered_map<ENode *, bool> m_mentions;
  std::vector<Expr> m_keep;
};

/// The model of a query whose UFs were lowered (see the header): every
/// application f(a) is f's finite function at a's value (0 where no
/// application of the query has it, counted in defaulted()); the rest is
/// evaluated by \p next. The arguments are evaluated by \p next, which
/// must evaluate the lowered argument terms and the terms of the query
/// before the lowering (an AckermannModel for lowered arrays). Null if an
/// argument has no value.
class UfModel : public sea::solver::Model {
public:
  UfModel(sea::solver::Model &next, const UfAckermann &uf)
      : m_next(next), m_uf(uf), m_funcs(uf.functions().size()),
        m_built(uf.functions().size(), false) {}

  /// The finite function of function number \p f: argument value -> value
  /// (numerals), built from the next model on first use.
  const std::map<mpz_class, Expr> &function(size_t f) {
    build(f);
    return m_funcs[f];
  }
  /// The value of \p decl at \p arg (a numeral): the table's, or 0 when no
  /// application has that argument value (\p isDefault set). Null if
  /// \p decl has no application.
  Expr apply(ENode *decl, const Expr &arg, bool &isDefault) {
    long f = m_uf.functionIndex(decl);
    isDefault = true;
    unsigned w = op::bv::width(op::bind::rangeTy(Expr(decl)));
    if (f < 0) {
      // no application of this function is left in the query
      ++m_defaulted;
      return op::bv::bvnum(mpz_class(0UL), w, decl->efac());
    }
    build(size_t(f));
    auto it = m_funcs[f].find(ackermann_detail::reducedValue(arg));
    if (it == m_funcs[f].end()) {
      ++m_defaulted;
      return op::bv::bvnum(mpz_class(0UL), w, decl->efac());
    }
    isDefault = false;
    return it->second;
  }
  /// Application pairs at one argument value with different values in the
  /// next model: 0 unless the constraints were not given to the solver (a
  /// bug).
  uint64_t inconsistent() const { return m_inconsistent; }
  /// Applications evaluated at an argument value no application of the
  /// query has: default 0.
  uint64_t defaulted() const { return m_defaulted; }

  Expr eval(Expr e, bool complete) override {
    using namespace ackermann_detail;
    if (!hasApp(e.get()))
      return m_next.eval(e, complete);
    bool broken = false;
    Expr t = rewriteDag(
        e, m_memo, m_keep, [](ENode *n) { return Expr(n); },
        [&](ENode *n, llvm::SmallVectorImpl<Expr> &kids) -> Expr {
          if (broken || !uf::isApp(n))
            return withKids(n, kids);
          Expr a = m_next.eval(kids[1], /*complete=*/true);
          if (!a || !op::bv::is_bvnum(a)) {
            broken = true;
            return withKids(n, kids);
          }
          bool dflt;
          return apply(n->first(), a, dflt);
        });
    if (broken) {
      // a later evaluation must not reuse an image built on a failure
      m_memo.clear();
      return Expr();
    }
    return m_next.eval(t, complete);
  }

  /// A UF declaration's cell (\p arr a declaration, \p idx its argument):
  /// a default iff no application of the query has that argument value;
  /// anything else: the next model's answer.
  bool defaultCell(Expr arr, Expr idx) override {
    if (!arr || !uf::isDecl(arr.get()))
      return m_next.defaultCell(arr, idx);
    long f = m_uf.functionIndex(arr.get());
    if (f < 0 || !idx || !op::bv::is_bvnum(idx))
      return true;
    build(size_t(f));
    return !m_funcs[f].count(ackermann_detail::reducedValue(idx));
  }

  void print(llvm::raw_ostream &o) const override {
    m_next.print(o);
    const auto &fs = m_uf.functions();
    for (size_t f = 0; f < fs.size(); ++f) {
      o << "; uf " << uf::declName(fs[f].decl.get()) << ":";
      if (m_built[f])
        for (const auto &[a, v] : m_funcs[f])
          o << " " << a.to_string() << "->" << v;
      else
        o << " (not evaluated)";
      o << " else 0\n";
    }
  }

private:
  void build(size_t f) {
    if (m_built[f])
      return;
    m_built[f] = true;
    for (const UfAckermann::App &ap : m_uf.functions()[f].apps) {
      Expr a = m_next.eval(ap.argName, /*complete=*/true);
      Expr v = m_next.eval(ap.value, /*complete=*/true);
      if (!a || !v || !op::bv::is_bvnum(a) || !op::bv::is_bvnum(v)) {
        ++m_inconsistent;
        continue;
      }
      unsigned w = op::bv::widthBvNum(v);
      Expr vn = op::bv::bvnum(ackermann_detail::reducedValue(v), w, v->efac());
      auto [it, fresh] =
          m_funcs[f].emplace(ackermann_detail::reducedValue(a), vn);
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
  std::vector<std::map<mpz_class, Expr>> m_funcs;
  std::vector<bool> m_built;
  uint64_t m_inconsistent = 0, m_defaulted = 0;
  std::unordered_map<ENode *, Expr> m_memo;
  std::unordered_map<ENode *, bool> m_has;
  std::vector<Expr> m_keep;
};

} // namespace expr
