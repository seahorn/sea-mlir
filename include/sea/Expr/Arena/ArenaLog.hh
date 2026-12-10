// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#pragma once
// The certificate log of an arena (docs/design/Arena.md, "Log format"):
// JSON lines, one record per step, written as the arena mutates.
//
//   {"t":"arena","version":1}                          first line
//        + "rules":"<hash>" (below); "input":"<file>","input-hash":
//          "sha256:<hex>" (the input by reference: the log has no d step
//          of the input, whose nodes are the lines of that term file,
//          docs/design/ArenaFormat.md). A log with a layer beyond the
//          bit-vector core is version 2 and lists its layers:
//          {"t":"arena","version":2,"layers":["bv","ptr-erasure"]}
//          (docs/design/RewriteLog.md, "Header")
//   {"t":"d","id":N,"op":"bvadd","sort":"bv8","args":[..]}
//        + "hi","lo" (extract), "val":"<decimal>" (num, as written),
//          "text":"..." (atom: the printed leaf), "opaque":true (Opaque:
//          "op" is the foreign operator's name)
//   {"t":"e","id":F,"a":A,"b":B,"rule":"...","hints":[F1,..]}
//        + "rid":R,"class":"...","bind":[N..],"adv":[I..] (a rule
//          program's firing: rule file index, checker class, node registers,
//          advice tape); the header then has "rules":"<hash of rule file>"
//        + "hints" also lists the facts the firing cites (P3b), and
//          "assume"/"oblige":[["NAME",N..],..] the premises it used
//   {"t":"f","id":F,"atom":"ne"|"diff"|"range","args":[N..],
//    "ints":["<decimal>"..],"rule":"...","rid":R,"class":"...","bind":[..],
//    "adv":[..],"hints":[F1,..]} (+ "assume"/"oblige")
//        a lemma step: the atom a lemma program concluded (P3b)
//   {"t":"x","id":N}                 a kill (fanout 0)
//   {"t":"x","id":N,"into":V}        a merge: N's uses move to V, N = V by
//                                    congruence (hashcons)
//   {"t":"q","in":[N..],"out":[N..]} (+ "assume"/"oblige": every premise a
//                                    step used)
//
// Node ids (d, x, args, a, b, in, out) and fact ids (e's and f's id, hints)
// are two counters; neither is reused. Edge patches emit nothing.
#include "sea/Expr/Arena/Arena.hh"

#include "llvm/ADT/StringRef.h"
#include "llvm/Support/JSON.h"
#include "llvm/Support/raw_ostream.h"

namespace expr {
namespace arena {

/// What the core cannot name: the client's leaves and foreign operators.
class LogNames {
public:
  virtual ~LogNames() = default;
  /// The printed leaf of atom key \p key.
  virtual void atomText(uint64_t key, llvm::raw_ostream &os) const = 0;
  /// The name of foreign operator key \p key.
  virtual std::string opaqueName(uint64_t key) const = 0;
  /// The identity of an Atom (\p op = Atom) or foreign operator (Opaque)
  /// key for the term order (Arena::termKey): a text that does not depend on
  /// the order in which the client met its leaves (a declaration's name and
  /// sort). Default: the printed leaf, the operator's name.
  virtual std::string leafIdentity(Op op, uint64_t key) const;
};

class ArenaLog {
  llvm::raw_ostream &m_os;
  const LogNames *m_names = nullptr;
  uint64_t m_steps = 0;

public:
  /// Writes the header line to \p os; \p rulesHash, if not empty, is the
  /// hash of the rule file the e steps' rule ids index ("rules"); \p
  /// inputFile, if not empty, names the term file of the input and \p
  /// inputHash its hash (TermFormat.hh, termsHash): the log refers to its
  /// nodes, the caller attaches the log after the import.
  /// \p ext, if not empty, lists the layers beyond the bit-vector core the
  /// term files and steps use (ptr-erasure, arrays): the header is then
  /// version 2 with "layers":["bv", ext...] (docs/design/RewriteLog.md,
  /// "Header"); a checker refuses a layer it does not know. Empty: version
  /// 1, the core only.
  explicit ArenaLog(llvm::raw_ostream &os, llvm::StringRef rulesHash = {},
                    llvm::StringRef inputFile = {},
                    llvm::StringRef inputHash = {},
                    llvm::ArrayRef<llvm::StringRef> ext = {});
  void setNames(const LogNames *n) { m_names = n; }
  /// Records written (the header excluded).
  uint64_t steps() const { return m_steps; }

  void define(const Arena &A, NodeId n);
  void equal(FactId f, NodeId a, NodeId b, const Reason &why);
  /// x of \p n; \p into: the survivor of a merge (hashcons), else none
  void kill(NodeId n, NodeId into = NodeId());
  /// a drop-def step: {"t":"w","a":a,"b":b,"e":e,"var":var,"rule":..} for
  /// one definition, "defs":[[e,var],..] for several
  void weaken(NodeId a, NodeId b,
              llvm::ArrayRef<std::pair<NodeId, NodeId>> defs,
              const char *label);
  /// f of lemma \p l, stated as fact \p f
  void fact(FactId f, const Lemma &l);
  void query(llvm::ArrayRef<NodeId> in, llvm::ArrayRef<NodeId> out,
             llvm::ArrayRef<PremiseUse> premises = {});

private:
  static void premisesOut(llvm::json::OStream &j, llvm::ArrayRef<PremiseUse> p);
};

} // namespace arena
} // namespace expr
