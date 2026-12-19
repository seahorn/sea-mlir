// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- Assume.h - the ledger of named assumptions ---------------*- C++ -*-===//
//
// The named assumptions an answer rests on (conditional soundness): every
// `assume.<name>:` line of the tools comes from one Ledger, so a count
// cannot be dropped or misspelled on the way to the output.
//
//  Name    the named assumptions, in their printed order:
//            memset-bound        sea-expand-memset's bound (VC)
//            symbolic-size-bound every allocation of non-constant size fits
//                                the room placement gave it (VC)
//            a-sep               SeaM's rewrites that rest on separation,
//                                the lowering's dropped memhavocs (VC)
//            a-null              SeaM's rewrites that rest on "no access
//                                through an object of size 0" (VC)
//            a-nowrap            SeaM's rewrites that rest on "an access
//                                address does not wrap" (VC)
//            a-inb               every access stays in its object, used
//                                directly: --narrow-offsets (VC)
//            addr0-is-null       address 0 is null (VC and runs)
//            memhavoc-null-noop  memhavoc(null) is a no-op (VC and runs)
//            ptrint-provenance   a pointer select written through integers
//                                keeps the pointer's object: the rewrites
//                                of sea-ptr-int-idiom (VC, --ptr-int-idiom)
//            ptr-meta-intact     a pointer loaded from memory carries the
//                                metadata (fat-pointer offset and size) of
//                                the pointer whose bytes the cell holds:
//                                the metadata queries of loaded pointers
//                                without an address check (VC,
//                                --ptr-meta-addr=off)
//            ptr-int-copy-inb    pointer bytes that reach another
//                                pointer's cell other than whole (copied
//                                as integers, a partial pointer write) come
//                                from pointers in their object or one past
//                                their end: the address checks of loaded
//                                pointers (VC, --ptr-meta-addr=check)
//            unroll-bound        no execution reaches a cut of sea-unroll
//                                (every loop runs within its bound; VC,
//                                --unroll=k, at=<head>:<k>,... the
//                                per-loop bounds; cuts counted before the
//                                folds; discharged by the cut check,
//                                sea-vc --unroll-check-cuts, which then
//                                does not report it)
//            lemma-obligations   every lemma's obligation holds: the
//                                ensures assumed at each application
//                                (VC, --reach on a module with lemmas,
//                                whose queries check no assert; lemmas=
//                                the module's lemmas; discharged by the
//                                program's own run, sea-vc --lower, which
//                                checks every obligation)
//            uf-axiom            the axioms of the program's axiom
//                                instances hold for the real functions
//                                (VC; lemmas= the axioms applied,
//                                instances= their applications, counted
//                                before any pass; checked by no job yet:
//                                runs report a false instance,
//                                docs/design/UninterpretedFunctions.md,
//                                9.6)
//            pair-iteration      the asserts of the iteration program a
//                                pair program of sea-summarize-loops
//                                (pair=) assumes hold (VC; program= the
//                                iteration program, asserts= how many,
//                                kPairIterationAttr; discharged by that
//                                program's own run)
//            fp-nan-bits         the bits of a NaN result of a sea.fp op
//                                are the environment's (`nan =
//                                canonical`), where LLVM leaves sign and
//                                payload open (runs: the NaN results;
//                                docs/design/FloatingPoint.md, 7.3, O16)
//            fp-to-int-in-range  a sea.fp.to_si / to_ui without
//                                `saturating` is not given a NaN or a
//                                value out of range (poison in LLVM), whose
//                                value the environment over-defines by
//                                saturation (runs: the saturated
//                                conversions; FloatingPoint.md, D10, O6)
//            uf-function         every sea.uf declaration the VC applies is
//                                a deterministic, total, stateless function
//                                of its argument bits: the functional-
//                                consistency pairs of its applications (VC;
//                                funcs= the declarations, calls= the
//                                encoded sea.call ops, names= the symbols;
//                                trusted, as the front end's flags;
//                                docs/design/UninterpretedFunctions.md,
//                                section 4)
//  Ledger  what one run / one VC / one report relied on:
//            use(name, n)          n steps of a run rested on it (summed;
//                                  a call with n > 0 counts one run)
//            site(name, field, n)  a fact of the VC: the field `field=n`
//                                  of its VC line (in call order)
//            report(r)             the lines, in Name order, per name the
//                                  VC line, then the uses line:
//                assume.<name>:[ vc] <field>=<n>...  (any site() call)
//                assume.<name>: uses=<n>             (n > 0)
//              the state word `vc` marks the VC line of the names runs
//              also count (addr0-is-null, memhavoc-null-noop, fp-nan-bits,
//              fp-to-int-in-range). The lines'
//              BRUNCH_STAT form is Parts (`assume.<name>-<field> <n>`,
//              `assume.<name> vc`, `assume.<name>-uses <n>`) unless the
//              report's rule is Off.
//            runFields(os, runs)   the run names' counts as one k=v list,
//                                  `addr0-is-null=<n>[ addr0-is-null-runs=
//                                  <r>] memhavoc-null-noop=... fp-nan-bits=
//                                  ... fp-to-int-in-range=...` (corpus
//                                  headers, fuzz.assumptions)
//
// The premises of --seam (A-SEP, A-NULL, A-NOWRAP: docs/design/SeaM.md,
// "Soundness stance") are names here: `assume.a-sep: seam=<n>` counts the
// rewrites that rest on it (0: the answer does not). Whether they are on, and
// the accesses they are about, is sea-vc's `seam.premises:` line (parsed by
// utils/query-diff.py and fuzz-seam), in its SeaM block.
//
//===----------------------------------------------------------------------===//

#ifndef SEA_SUPPORT_ASSUME_H
#define SEA_SUPPORT_ASSUME_H

#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/raw_ostream.h"

#include <array>
#include <cstdint>
#include <string>
#include <utility>

namespace sea {
namespace stats {
class Report;
} // namespace stats

namespace assume {

/// The named assumptions, in their printed order.
enum class Name : unsigned {
  MemsetBound,
  SymbolicSizeBound,
  ASep,
  ANull,
  ANoWrap,
  AInb,
  Addr0IsNull,
  MemhavocNullNoop,
  PtrintProvenance,
  PtrMetaIntact,
  PtrIntCopyInb,
  UnrollBound,
  LemmaObligations,
  UfAxiom,
  PairIteration,
  FpNanBits,
  FpToIntInRange,
  UfFunction,
};
constexpr unsigned kNames = 18;

/// `memset-bound`, `a-sep`, ...
llvm::StringRef nameOf(Name a);
/// Whether runs (the interpreter) count uses of \p a.
bool countedByRuns(Name a);

/// What one run / VC / report relied on (see the file comment).
class Ledger {
public:
  /// \p n steps of a run rested on \p a (summed; n > 0 counts one run).
  void use(Name a, uint64_t n);
  /// The uses of a run result (Interpreter's RunResult, a ReachHit: any
  /// type with addr0IsNullUses, memhavocNullNoopUses, fpNanBitsUses and
  /// fpToIntInRangeUses).
  template <typename RunT>
  void useRun(const RunT &r) {
    use(Name::Addr0IsNull, r.addr0IsNullUses);
    use(Name::MemhavocNullNoop, r.memhavocNullNoopUses);
    use(Name::FpNanBits, r.fpNanBitsUses);
    use(Name::FpToIntInRange, r.fpToIntInRangeUses);
  }
  /// A fact of the VC: `<field>=<n>` on the VC line of \p a.
  void site(Name a, llvm::StringRef field, uint64_t n);
  /// A fact of the VC that is not a count: `<field>=<text>`.
  void site(Name a, llvm::StringRef field, llvm::StringRef text);
  /// Adds the uses, runs and sites of \p o.
  void add(const Ledger &o);

  uint64_t uses(Name a) const { return at(a).uses; }
  uint64_t runs(Name a) const { return at(a).runs; }
  /// Whether some run used a run-counted name.
  bool anyUse() const;

  /// The lines (see the file comment), appended to \p r.
  void report(stats::Report &r) const;
  /// `<name>=<uses>[ <name>-runs=<runs>]` for each run-counted name,
  /// separated by blanks.
  void runFields(llvm::raw_ostream &os, bool withRuns) const;
  std::string runFields(bool withRuns) const;

private:
  struct Entry {
    uint64_t uses = 0, runs = 0;
    bool hasSites = false;
    llvm::SmallVector<std::pair<std::string, std::string>, 2> sites;
  };
  const Entry &at(Name a) const { return all[static_cast<unsigned>(a)]; }
  Entry &at(Name a) { return all[static_cast<unsigned>(a)]; }
  std::array<Entry, kNames> all;
};

} // namespace assume
} // namespace sea

#endif // SEA_SUPPORT_ASSUME_H
