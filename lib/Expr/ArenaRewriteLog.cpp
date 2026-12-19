// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

// The certificate log of the Expr rewriter: include/sea/Expr/Arena/
// RewriteLog.hh, docs/design/RewriteLog.md.
#include "sea/Expr/Arena/RewriteLog.hh"

#include "sea/Expr/Arena/Arena.hh"
#include "sea/Expr/Arena/ArenaLog.hh"
#include "sea/Expr/Arena/ArrayTerms.hh"
#include "sea/Expr/Arena/ExprBridge.hh"
#include "sea/Expr/Arena/TermFormat.hh"
#include "sea/Expr/Arena/TermsIO.hh"
#include "sea/Expr/ExprOpPtr.hh"
#include "sea/Support/WriteFile.h"

#include "llvm/ADT/StringSwitch.h"
#include "llvm/Support/JSON.h"
#include "llvm/Support/raw_ostream.h"

#include <array>

namespace expr {
namespace arena {

const char *rewriteRuleClass(llvm::StringRef l) {
  // the table of docs/design/RewriteLog.md ("Rule labels and classes")
  return llvm::StringSwitch<const char *>(l)
      .Case("bool.and", "ac(and)")
      .Case("bool.or", "ac(or)")
      .Cases({"bool.neg", "bool.neg-ite", "bool.impl"}, "bool")
      .Cases({"bool.ite-neg-cond", "bool.ite-and-or", "bool.ite-same-cond"},
             "bool")
      .Cases({"ite.true", "ite.false", "ite.bool", "ite.neg-cond", "ite.same"},
             "bool")
      .Cases({"bv.ite-merge", "cmp.neq", "cmp.ite-push"}, "bool")
      .Cases({"bv.eq.order", "bv.eq.bool", "bv.eq.ite-const"}, "bool")
      .Case("cmp.bvnum", "eval")
      .Cases({"cmp.refl", "cmp.cancel", "cmp.congruence"}, "lin")
      .Cases(
          {"bv.eq.refl", "bv.eq.linear", "bv.eq.low-zero", "bv.eq.low-zero2"},
          "lin")
      .Cases({"add.normalize", "add.cancel-neg", "sub.const", "sub.self"},
             "lin")
      .Case("bv.ac.mul", "ac(bvmul)")
      .Case("bv.ac.and", "ac(bvand)")
      .Case("bv.ac.or", "ac(bvor)")
      .Case("bv.ac.xor", "ac(bvxor)")
      .Cases({"bv.concat.flatten", "bv.concat.merge", "bv.concat.num"}, "slice")
      .Cases({"bv.extract.concat", "bv.extract.extract", "bv.extract.full",
              "bv.extract.num"},
             "slice")
      .Cases({"bv.zext.num", "bv.sext.num"}, "eval")
      .Case("vc.query-fold", "bool")
      .Default(nullptr);
}

const char *rewriteArrayRuleClass(llvm::StringRef l) {
  // a rule at an array operator of the arrays layer (docs/design/
  // RewriteLog.md, "Arrays"): the shapes the class `array` decides
  return llvm::StringSwitch<const char *>(l)
      .Cases({"row.const-array", "row.store", "row.store-hit", "row.store-skip",
              "row.ite"},
             "array")
      .Cases({"wow.collapse", "wow.squash", "wow.const-same", "wow.self"},
             "array")
      .Case("arr.const-eq", "array")
      .Default(nullptr);
}

std::string rewritePtrRuleClass(llvm::StringRef l) {
  // a rule at a pointer operator: the class that decides its erased sides
  // (docs/design/RewriteLog.md, "Pointers")
  const char *inner =
      llvm::StringSwitch<const char *>(l)
          .Cases({"ptr.eq.order", "ptr.overlap.order", "ptr.overlap.decided",
                  "ptr.overlap.ite-push"},
                 "bool")
          // a decision at a pointer compare: an ite push over the
          // addresses (its leaves decided by numerals)
          .Cases({"cmp.ite-push", "cmp.bvnum"}, "bool")
          .Cases({"ptrindex.pull-ite", "ptrindex.pull-ite-index",
                  "diff.ite-same-base"},
                 "bool")
          .Cases({"ptrindex.trivial", "ptrindex.fold",
                  "ptrindex.fold-dropped-flags", "ptrindex.merge",
                  "ptrindex.absorb-k", "ptrindex.cancel-neg",
                  "ptrindex.base-num", "ptr.eq.cancel-num",
                  "ptr.overlap.cancel-num"},
                 "lin")
          .Case("ptr.load-resolve", "slice")
          .Cases({"diff.self", "diff.same-base", "diff.erase", "cmp.same-base"},
                 "lin")
          .Default(nullptr);
  if (!inner)
    inner = rewriteRuleClass(l);
  if (!inner)
    return std::string();
  return (llvm::Twine("ptr(") + inner + ")").str();
}

struct RewriteLog::Impl {
  Arena A;
  ExprBridge B;
  std::string prefix;
  std::string inText;
  std::string logText;
  llvm::raw_string_ostream os{logText};
  std::unique_ptr<ArenaLog> log;
  std::vector<NodeId> in;
  uint32_t next = 0;  ///< the first node without a d step
  uint32_t facts = 0; ///< the next fact id
  /// the names counted by the open rule calls (one list per nesting level)
  std::vector<std::vector<std::string>> pending;
  bool started = false;
  /// the input has pointer operators or sorts: the log has the ptr-erasure
  /// layer, pointer sorts are bv(w)
  bool ptr = false;
  /// which terms hold a pointer operator or sort (memoized)
  PtrIndexExpander scan;
  /// the arrays layer (setArrays and an input with array operators): the
  /// log has the layer arrays (version 2), the files `sea-terms 2 bv
  /// arrays`
  bool wantArrays = false;
  std::unique_ptr<ArrayTermLayer> arr;
  /// setPlainOutput
  bool plainOutput = false;
  ExprFactory &efac;

  explicit Impl(ExprFactory &efac) : B(A, efac), efac(efac) {}

  /// d steps of the nodes made since the last call, sorts resolved
  void defineNew(RewriteLogStats &st) {
    for (; next < A.size(); ++next) {
      NodeId n(next);
      if (!A.sort(n).known())
        B.resolveSort(n);
      if (!arr || !defineLayer(n))
        log->define(A, n);
      ++st.defined;
    }
  }

  /// the d step of a node of the arrays layer (its sort or operator),
  /// as ArenaLog::define writes the others; false: not one
  bool defineLayer(NodeId n) {
    std::string sort, op, err;
    std::vector<NodeId> args;
    arr->line(n, sort, op, args, err);
    if (sort.empty() && op.empty())
      return false;
    const Op aop = A.op(n);
    llvm::json::OStream j(os);
    j.object([&] {
      j.attribute("t", "d");
      j.attribute("id", n.v);
      if (!op.empty())
        j.attribute("op", op);
      else if (aop == Op::Opaque && A.args(n).empty())
        j.attribute("op", "atom");
      else if (aop == Op::Opaque) {
        j.attribute("op", B.opaqueName(A.param(n)));
        j.attribute("opaque", true);
      } else
        j.attribute("op", opInfo(aop).name);
      j.attribute("sort", sort.empty() ? A.sort(n).str() : sort);
      if (op.empty() && aop == Op::Atom) {
        std::string text;
        llvm::raw_string_ostream ts(text);
        B.atomText(A.param(n), ts);
        j.attribute("text", ts.str());
      }
      j.attributeArray("args", [&] {
        if (!op.empty())
          for (NodeId a : args)
            j.value(a.v);
        else
          for (NodeId a : A.args(n))
            j.value(a.v);
      });
    });
    os << "\n";
    return true;
  }

  NodeId node(const Expr &e, RewriteLogStats &st) {
    NodeId n = B.import(e);
    defineNew(st);
    return n;
  }

  void equal(NodeId a, NodeId b, llvm::StringRef label, llvm::StringRef cls) {
    llvm::json::OStream j(os);
    j.object([&] {
      j.attribute("t", "e");
      j.attribute("id", facts++);
      j.attribute("a", a.v);
      j.attribute("b", b.v);
      j.attribute("rule", label);
      // no class: "none", so that the checker does not read a class from
      // the label's first component (cmp.bvnum is not a `cmp` step)
      j.attribute("class", cls.empty() ? llvm::StringRef("none") : cls);
      j.attributeArray("hints", [] {});
    });
    os << "\n";
  }

  /// the term file of the cone of \p roots
  bool termFile(llvm::ArrayRef<NodeId> roots, std::string &text,
                std::string &err) {
    llvm::raw_string_ostream ts(text);
    // the term file lists the layers the log declares (bv, ptr-erasure,
    // arrays)
    TermLayer layer = makeTermLayer(arr.get(), ptr);
    if (!writeTerms(
            ts, A, roots, B, [&](NodeId n) { return B.peekSort(n); }, err,
            ptr || arr ? &layer : nullptr))
      return false;
    ts.flush();
    return true;
  }

  /// e lhs rhs; lhs a fresh copy when it has users (no patch)
  void step(const Expr &lhs, const Expr &rhs, llvm::StringRef label,
            llvm::StringRef cls, RewriteLogStats &st) {
    NodeId a = node(lhs, st), b = node(rhs, st);
    if (a == b)
      return;
    if (A.fanout(a) > 0) {
      llvm::SmallVector<NodeId, 4> args(A.args(a).begin(), A.args(a).end());
      a = A.mk(A.op(a), A.sort(a), A.param(a), args);
      defineNew(st);
      ++st.copies;
    }
    equal(a, b, label, cls);
    ++st.byLabel[label];
    if (cls.empty())
      ++st.unclassed;
  }
};

RewriteLog::RewriteLog(ExprFactory &efac)
    : m_impl(std::make_unique<Impl>(efac)) {}

RewriteLog::~RewriteLog() = default;

void RewriteLog::setArrays(bool on) { m_impl->wantArrays = on; }

void RewriteLog::setPlainOutput(bool on) { m_impl->plainOutput = on; }

bool RewriteLog::start(llvm::ArrayRef<Expr> in, const std::string &prefix,
                       std::string &err) {
  Impl &I = *m_impl;
  I.prefix = prefix;
  for (const Expr &e : in)
    I.ptr |= I.scan.has(e);
  I.B.setPtrSortAsBv(I.ptr);
  if (I.wantArrays)
    for (const Expr &e : in)
      if (hasArrayOps(e)) {
        I.arr = std::make_unique<ArrayTermLayer>(I.A, I.B, I.ptr);
        break;
      }
  for (const Expr &e : in)
    I.in.push_back(I.B.import(e));
  for (uint32_t n = 0; n < I.A.size(); ++n)
    if (!I.A.sort(NodeId(n)).known())
      I.B.resolveSort(NodeId(n));
  if (!I.termFile(I.in, I.inText, err))
    return false;
  // the input by reference: the file's node lines are the log's first d
  // steps (ArenaFormat.md, "The input by reference")
  I.next = I.A.size();
  m_stats.inputNodes = I.next;
  llvm::StringRef base = prefix;
  base = base.substr(base.find_last_of('/') + 1);
  llvm::SmallVector<llvm::StringRef, 1> ext;
  if (I.ptr)
    ext.push_back("ptr-erasure");
  if (I.arr)
    ext.push_back("arrays");
  I.log = std::make_unique<ArenaLog>(I.os, llvm::StringRef(),
                                     (base + ".in.terms").str(),
                                     termsHash(I.inText), ext);
  I.log->setNames(&I.B);
  I.started = true;
  return true;
}

void RewriteLog::begin() {
  Impl &I = *m_impl;
  if (!I.pending.empty())
    ++m_stats.nested;
  I.pending.emplace_back();
}

void RewriteLog::note(llvm::StringRef rule) {
  Impl &I = *m_impl;
  if (I.pending.empty())
    return;
  std::vector<std::string> &p = I.pending.back();
  for (const std::string &s : p)
    if (s == rule)
      return;
  p.push_back(rule.str());
}

void RewriteLog::end(const Expr &lhs, const Expr &rhs) {
  Impl &I = *m_impl;
  std::vector<std::string> names;
  if (!I.pending.empty()) {
    names = std::move(I.pending.back());
    I.pending.pop_back();
  }
  // a nested rule call is part of the call around it; only the outer one
  // is logged (sea-vc refuses a log with nested calls, which the rewriter
  // does not make today: its cache would hold unlogged results)
  if (!I.started || lhs == rhs || !I.pending.empty())
    return;
  // a rule at a foreign operator (ptr-eq, select, ...): the BV classes do
  // not interpret its root; its label is the first pointer or array rule
  // the call counted, if any (a call at ptr-eq may count a
  // sub-normalization of its operands first)
  const NodeId lhsNode = I.node(lhs, m_stats);
  const bool foreign = I.A.op(lhsNode) == Op::Opaque;
  // the arrays layer: a select, store or const-array it writes
  const bool arrayOp = I.arr && I.arr->isLayerOp(lhsNode);
  // an equation of two const-arrays (arr.const-eq) is decided by the class
  // array too; its lhs is an EQ, not an operator of the layer
  const bool arrayEq = I.arr && I.A.op(lhsNode) == Op::Eq &&
                       llvm::any_of(names, [](const std::string &n) {
                         return n == "arr.const-eq";
                       });
  const bool ptrOp = lhs->op().getFamilyId() == OpFamilyId::PtrOp;
  if (ptrOp && !I.ptr)
    ++m_stats.ptrWithoutExt;
  // the label: the ite push when the call made it (its decisions are
  // counted first), else the first name that is not bookkeeping
  std::string label;
  for (const std::string &n : names) {
    llvm::StringRef r(n);
    if (foreign && (r.starts_with("ptr.") || r.starts_with("row."))) {
      label = n;
      break;
    }
  }
  // the ite push (not at an array operator: its rules come first there)
  if (label.empty() && (!foreign || ptrOp))
    for (const std::string &n : names)
      if (n == "cmp.ite-push") {
        label = n;
        break;
      }
  if (label.empty())
    for (const std::string &n : names)
      if (!llvm::StringRef(n).starts_with("decide.") &&
          !llvm::StringRef(n).starts_with("premise.")) {
        label = n;
        break;
      }
  if (label.empty())
    label = "rw.unlabeled";
  std::string cls;
  if (arrayEq) {
    cls = "array";
  } else if (arrayOp) {
    // an array rule the class decides; another (wow.commute) has no class
    if (const char *c = rewriteArrayRuleClass(label))
      cls = c;
  } else if (!foreign) {
    // an ite of arrays included: its rules (ite.same, bv.ite-merge) are
    // propositional, the arrays atoms of the class bool
    if (const char *c = rewriteRuleClass(label))
      cls = c;
    // a BV step over pointer terms keeps its class: in a ptr-erasure log
    // the checker tries the class on the erased sides when it fails on the
    // sides as they are (docs/design/RewriteLog.md, "Pointers")
  } else if (ptrOp && I.ptr) {
    // a pointer operator: its erased sides (ptr-erasure)
    cls = rewritePtrRuleClass(label);
  }
  // another foreign step (an array operator, or a pointer rule no class
  // decides) has no class and a label apart: trusting it
  // (--allow-unchecked) must not trust the BV steps of the same rule
  if (foreign && cls.empty())
    label = "foreign." + label;
  I.step(lhs, rhs, label, cls, m_stats);
  ++m_stats.firings;
}

void RewriteLog::relate(const Expr &a, const Expr &b, llvm::StringRef label,
                        const char *cls) {
  Impl &I = *m_impl;
  if (!I.started || a == b)
    return;
  I.step(a, b, label, cls ? llvm::StringRef(cls) : llvm::StringRef(), m_stats);
  ++m_stats.steps;
}

bool RewriteLog::ackermann(const Expr &a, const Expr &b, const Expr &body,
                           llvm::ArrayRef<Expr> arrays,
                           llvm::ArrayRef<AckRead> reads,
                           llvm::ArrayRef<Expr> lemmas, std::string &err) {
  Impl &I = *m_impl;
  if (!I.started) {
    err = "the log was not started";
    return false;
  }
  if (!I.arr) {
    err = "the Ackermann step needs the arrays layer (--rewrite-log-arrays "
          "and an input with arrays)";
    return false;
  }
  NodeId an = I.node(a, m_stats);
  // a root with users in the log: a fresh copy (congruent, no users), as a
  // firing's left side
  if (I.A.fanout(an) > 0) {
    llvm::SmallVector<NodeId, 4> args(I.A.args(an).begin(), I.A.args(an).end());
    an = I.A.mk(I.A.op(an), I.A.sort(an), I.A.param(an), args);
    I.defineNew(m_stats);
    ++m_stats.copies;
  }
  std::vector<NodeId> arrIds, lemIds;
  std::vector<std::array<NodeId, 3>> readIds;
  for (const Expr &m : arrays)
    arrIds.push_back(I.node(m, m_stats));
  for (const AckRead &r : reads)
    readIds.push_back({I.node(r.select, m_stats), I.node(r.value, m_stats),
                       I.node(r.index, m_stats)});
  NodeId bodyId = I.node(body, m_stats);
  for (const Expr &l : lemmas)
    lemIds.push_back(I.node(l, m_stats));
  NodeId bn = I.node(b, m_stats);
  llvm::json::OStream j(I.os);
  j.object([&] {
    j.attribute("t", "ack");
    j.attribute("a", an.v);
    j.attribute("b", bn.v);
    j.attribute("body", bodyId.v);
    j.attributeArray("arrays", [&] {
      for (NodeId n : arrIds)
        j.value(n.v);
    });
    j.attributeArray("reads", [&] {
      for (const auto &r : readIds)
        j.array([&] {
          for (NodeId n : r)
            j.value(n.v);
        });
    });
    j.attributeArray("lemmas", [&] {
      for (NodeId n : lemIds)
        j.value(n.v);
    });
    j.attribute("rule", "ackermann");
  });
  I.os << "\n";
  ++m_stats.steps;
  return true;
}

static bool writeText(const std::string &path, const std::string &text,
                      std::string &err) {
  return succeeded(sea::writeFileAtomic(
      path,
      [&](llvm::raw_ostream &os) {
        os << text;
        return llvm::success();
      },
      err));
}

bool RewriteLog::finish(llvm::ArrayRef<Expr> out, std::string &err) {
  Impl &I = *m_impl;
  if (!I.started) {
    err = "the log was not started";
    return false;
  }
  if (m_stats.ptrWithoutExt) {
    err = "a rule fired at a pointer operator in a query whose input has "
          "none (the log has no ptr-erasure layer)";
    return false;
  }
  if (out.size() != I.in.size()) {
    err = "the output has another number of roots than the input";
    return false;
  }
  std::vector<NodeId> outIds;
  for (const Expr &e : out)
    outIds.push_back(I.node(e, m_stats));
  I.log->query(I.in, outIds);
  I.os.flush();
  std::string outText;
  if (I.plainOutput) {
    if (I.ptr) {
      err = "a plain output file of a query with pointer operators (the "
            "plain writer has no ptr-erasure layer)";
      return false;
    }
    llvm::raw_string_ostream ts(outText);
    TermsError te;
    if (!writeExprTerms(ts, I.efac, out, /*pureBv=*/false, te, nullptr,
                        /*arrays=*/I.arr != nullptr)) {
      err = te.msg;
      return false;
    }
    ts.flush();
  } else if (!I.termFile(outIds, outText, err)) {
    return false;
  }
  for (auto [suffix, text] :
       {std::pair<const char *, const std::string *>{".in.terms", &I.inText},
        {".out.terms", &outText},
        {".log", &I.logText}})
    if (!writeText(I.prefix + suffix, *text, err))
      return false;
  return true;
}

} // namespace arena
} // namespace expr
