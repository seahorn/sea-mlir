// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#pragma once
// The certificate log of the Expr rewriter (docs/design/RewriteLog.md): the
// rule calls of an ExprRewriter (RewriteListener) written as an arena log v1
// (docs/design/Arena.md, "Log format") with its two term files
// (docs/design/ArenaFormat.md), so that utils/arena-check.py and the Lean
// checker check the rewrite.
//
// The writer imports the Expr nodes it names into an arena of its own
// (ExprBridge) only to give them ids and write their d steps; it never
// rewrites there, so the arena's structure is the Expr structure:
//   - a node: one d step when a step or a root first names it, its sort
//     resolved through the type checker (no `?`);
//   - a firing (a rule call that changed its term): `e lhs rhs`, the label
//     and the class of rewriteRuleClass; when lhs already has users in the
//     log, lhs is a fresh copy (same operator and arguments, congruent),
//     so the checker's patches move no edge;
//   - rebuilt parents and cache hits: no step (congruence; the cache starts
//     empty, so every cached result was logged before it is reused);
//   - the roots: the input by reference (its file's lines are the log's
//     first d steps), q.in / q.out.
#include "sea/Expr/Expr.hh"
#include "sea/Expr/ExprRewriter.hh"

#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringRef.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace expr {
namespace arena {

/// The checker class of a rule label of the Expr rewriter (the table of
/// docs/design/RewriteLog.md), e.g. "bool", "ac(and)"; null when no class
/// decides it (the step then has no class field).
const char *rewriteRuleClass(llvm::StringRef label);
/// The class of a rule label at a pointer operator under the ptr-erasure
/// extension ("ptr(<class>)", docs/design/RewriteLog.md "Pointers"); empty
/// when no class decides it.
std::string rewritePtrRuleClass(llvm::StringRef label);
/// The class of a rule label at an array operator under the arrays
/// layer ("array"); null when no class decides it.
const char *rewriteArrayRuleClass(llvm::StringRef label);

/// What a log holds.
struct RewriteLogStats {
  uint64_t firings = 0; ///< e steps of rule calls
  uint64_t steps = 0;   ///< e steps stated by the caller (relate)
  uint64_t copies = 0;  ///< left sides defined again (they had users)
  uint64_t defined = 0; ///< d steps (the input's file lines excluded)
  uint64_t inputNodes = 0;
  uint64_t unclassed = 0;     ///< e steps with no class
  uint64_t nested = 0;        ///< rule calls inside a rule call (not logged)
  uint64_t ptrWithoutExt = 0; ///< pointer firings in a log without ptr-erasure
  llvm::StringMap<uint64_t> byLabel;
};

class RewriteLog final : public RewriteListener {
public:
  explicit RewriteLog(ExprFactory &efac);
  ~RewriteLog() override;
  RewriteLog(const RewriteLog &) = delete;

  /// Writes select, store and const-array with the arrays layer (the
  /// extension "arrays", docs/design/RewriteLog.md "Arrays") when the input
  /// has them; off: they stay foreign apps. Call before start().
  void setArrays(bool on);

  /// Writes <prefix>.out.terms from the output terms alone, as
  /// writeExprTerms does (TermsIO.hh: a fresh arena, ids 0, 1, ... in post
  /// order, the arrays layer only when the output has an array): the file a
  /// later stage reads and writes again byte for byte, so that its log can
  /// name this file by hash (sea-qfabv; docs/design/QfbvDriver.md, "QF_ABV").
  /// The checker compares the output file as trees, so the claim is the same.
  /// Off (default): the file has the log's own node ids and layers. Call
  /// before finish().
  void setPlainOutput(bool on);

  /// Starts the log of the rewrite of \p in (Boolean roots) under the file
  /// prefix \p prefix: imports them and renders the input file, whose name
  /// and hash the log header names; the files are written by finish().
  /// False with \p err if a node of the input has no sort.
  bool start(llvm::ArrayRef<Expr> in, const std::string &prefix,
             std::string &err);

  // RewriteListener
  void begin() override;
  void note(llvm::StringRef rule) override;
  void end(const Expr &lhs, const Expr &rhs) override;

  /// A step the caller states (not a rule call): a = b with \p label and
  /// checker class \p cls (null: none). Nothing if a and b are one node.
  void relate(const Expr &a, const Expr &b, llvm::StringRef label,
              const char *cls);

  /// One read of an Ackermann step: the select of the input, the cell's
  /// fresh constant and the select's index with the reads below replaced.
  struct AckRead {
    Expr select, value, index;
  };
  /// The Ackermann reduction of root \p a (docs/design/ArrayAckermann.md):
  /// the step `ack` from a to \p b = and(\p body, \p lemmas...) (or body),
  /// body a with each read replaced by its value, the arrays \p arrays
  /// hidden on the input side and the values on the output side. The final
  /// phase: no e step may follow. False with \p err without the arrays
  /// layer.
  bool ackermann(const Expr &a, const Expr &b, const Expr &body,
                 llvm::ArrayRef<Expr> arrays, llvm::ArrayRef<AckRead> reads,
                 llvm::ArrayRef<Expr> lemmas, std::string &err);

  /// Ends the log with the output roots \p out (as many as the input's) and
  /// writes <prefix>.in.terms, <prefix>.out.terms and <prefix>.log. False
  /// with \p err if a file cannot be written or a node has no sort.
  bool finish(llvm::ArrayRef<Expr> out, std::string &err);

  const RewriteLogStats &stats() const { return m_stats; }

private:
  struct Impl;
  std::unique_ptr<Impl> m_impl;
  RewriteLogStats m_stats;
};

} // namespace arena
} // namespace expr
