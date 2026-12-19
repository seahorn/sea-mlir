// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- SummarizeLoops.cpp - sea.loop -> its summary -----------------------===//
//
// sea-summarize-loops (docs/design/PureLoops.md, "Formal semantics and
// summaries", D6, D8): a sea.loop in block P that carries a summary (Inv
// over (state, ins); Post_j over (ins, s0, v_j) for some exits j) becomes
//
//   P:   ... ; assert Inv(s0, x)                       (sea.summary.init)
//        s := sea.nondet / sea.mem.nondet "sea.summary.state" ctx [*]
//        assume Inv(s, x) ; br ^head(s)
//   the body's blocks, moved into P's region; the inputs replaced by the
//   `ins` operands; every site of the body at context [*];
//   loop.next s'     -> assert Inv(s', x) (sea.summary.step) ; unreachable
//   loop.exit j (v)  -> without Post_j: br ^exit_j(v)
//                       with Post_j:    assert Post_j(x, s0, v)
//                                                   (sea.summary.exit)
//                                       v' := nondet "sea.summary.exit"
//                                             ctx [*]
//                                       assume Post_j(x, s0, v')
//                                       br ^exit_j(v')
//
// The asserts carry NameLocs (sea.summary.init / .step / .exit around the
// loop's location), so a failed obligation is named where the run stops.
// The body's asserts stay (Body safety). The summary's ops are cloned
// once per use (Inv three times, Post_j twice); the verifier made them
// pure integer and float ops that cannot fail.
//
// Replay prints (PureLoops.md, "Replay prints"): strong sea.print ops in
// scopes `loop.<head>.<what>` (`<head>` the loop's name, loopNameOf;
// `loop.#<index>` without a name or block ids) show the values each
// obligation reads: `init` (s0) and `in` (x) before Init, `state` (the
// fresh s) after its assume, `next` (s') and `exit.<j>` (v) in the
// terminator's block, as soon as the values are defined (before the loop
// rules' asserts there and the obligation). A value is tagged by its
// block argument's NameLoc name (as the manifest's `name`), else by its
// position; only integer, float, address, pointer and struct values are
// printed
// (a memory has no range to show), and a value sea::mayPrintStrong
// refuses (a sea.box.all claim, which must reach asserts only) gets a tag
// line instead. OpSem encodes no print and the VC takes the asserts'
// cone: the query is byte-identical without them
// (test/VC/loop-summary-prints.mlir), though a print may keep a value
// alive that the lowering and the replay then compute.
//
// Fresh values (D6). The fresh state and v' are sea.nondet (integers and
// floats; docs/design/FloatingPoint.md, 7.1 item 8) or
// sea.mem.nondet (memories) at new sites, numbered after every site of the
// program (in loop order: the state, then each Post exit's values), with
// the context [*]: c·[*] with c the loop's context, which is empty here
// (below). The body's sites read at [*] too. No execution of the original
// reads a key with `*`, so a model of the summarized program that reads
// one is not an input of the original: its counterexample is unconfirmed
// (sea-vc --summarize-loops: result unknown, exit status 10).
//
// First slice: refusals. A loop with a summary that the pass does not
// handle keeps its summary and stays a sea.loop (sea-vc then inlines and
// unrolls it under --unroll, or refuses it, vc.loop-unlowered); one
// warning per loop, kinds:
//   summarize.nested       the loop is in a sea.loop body or a CFG loop:
//                          its context c is not a constant, so the copy's
//                          sites cannot carry c·[*];
//   summarize.inner-loop   the body holds a sea.loop (its sites would need
//                          the context [*]·[m], which a sea.loop body's
//                          sites cannot carry);
//   summarize.state-type   a state value, or a value of an exit with Post,
//                          is neither an integer, a float nor a memory (no
//                          fresh pointer or struct: sea.ptr.nondet would
//                          make an object, sea.struct.nondet makes null
//                          pointers);
//   summarize.mem-pointer-pieces / summarize.mem-tracked (D8)
//                          a memory is havocked (a memory state, or a
//                          memory value of an exit with Post) and the
//                          program may put pointer pieces in a memory (a
//                          sea.store of an address or pointer value; a
//                          float reaches memory only as the integer of a
//                          sea.bitcast) or tracked
//                          marks (an op with `tracked`, sea.tracking_on /
//                          off): a fresh memory has neither, so it would
//                          not cover such a state. Program-wide and
//                          conservative; a footprint-restricted havoc is
//                          later work (D8).
//
// Two stages (docs/design/PureLoops.md, "Summaries in two stages"):
// `manifest=<file>` writes, per program, each loop with a summary: its
// head and position, the fresh site of each state component and exit
// value, the body's sites, and the role of each obligation assert and
// body assert (named by its location); `strip-markers=true` (needs a
// manifest) then drops kSummarizedAttr and the context entry `*` of every
// site, so the output is a plain obligation program: sea-vc reports its
// sat as any sat, replayed exactly (the summarized loop is top-level, so
// c·[*] becomes the empty context, the one its run reads at). The manifest
// needs the output's locations: text printed without
// --mlir-print-debuginfo (and not as bytecode: sea-opt's --emit-bytecode
// value, setBytecodeOutputQuery) is error
// summarize.manifest-no-debuginfo.
//
// Contract.
//   Accepts: any verified sea.program; with strip-markers, one without
//     kSummarizedAttr and without a site at a context with `*` (error
//     summarize.strip-marked-input).
//   Produces: no sea.loop with a summary but the refused ones (checked:
//     sea-summarize-loops.postcondition). Loops without a summary are
//     left alone. With strip-markers: no kSummarizedAttr, no site at a
//     context with `*`, (site, context) still unique (checked). Each
//     loop with the rule pair adds a program @<p>.pair.<h> right after
//     @<p>, and each pair of loops `<h1>+<h2>` a program
//     @<p>.pair.<h1>.<h2> (docs/design/LoopWriteRules.md, section 4.3),
//     with no sea.loop left in it (checked). A sea.loop_name stays only on
//     the head of a sea.loop (the summarized loops' and the pair
//     programs' copies are dropped).
//   Reports: the warnings above; the log event lower.summarize-loops
//     (summarized=<n> refused=<m> ... pair-programs=<k>); kSummarizedAttr on
//     the program (the loops summarized, added up), read by sea-vc: a sat is
//     unconfirmed (not with strip-markers); warning
//     summarize.manifest-ambiguous when a manifest assert's location is not
//     unique among the program's asserts.
//
//===----------------------------------------------------------------------===//

#include "sea/Transforms/SummarizeLoops.h"
#include "PassUtils.h"
#include "sea/Analysis/Wto.h"
#include "sea/Dialect/Sea/ShadowMemory.h"
#include "sea/Interp/Interpreter.h"
#include "sea/Support/Diag.h"
#include "sea/Support/Log.h"
#include "sea/Support/WriteFile.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/IRMapping.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/Support/FormatVariadic.h"

using namespace mlir;
namespace json = llvm::json;

namespace sea {

static log::Tag logSummarize("lower.summarize-loops", 2,
                             "sea-summarize-loops: loops replaced by their "
                             "summary");

namespace {

/// Facts of the whole program that decide D8.
struct LoopProgramFacts {
  Operation *pointerStore = nullptr; // a store of an address or pointer
  Operation *tracking = nullptr;     // tracked update or tracking marker
  /// the memory classes: a shadow chain's fresh value is a shadow
  /// sea.mem.nondet, a data chain's a data one
  std::shared_ptr<MemoryRoles> roles;
};

LoopProgramFacts programFacts(ProgramOp program) {
  LoopProgramFacts f;
  f.roles = std::make_shared<MemoryRoles>(program.getOperation());
  program.walk([&](Operation *op) {
    if (auto st = dyn_cast<StoreOp>(op);
        st && isa<AddrType, PtrType>(st.getValue().getType()) &&
        !f.pointerStore)
      f.pointerStore = op;
    if ((isa<TrackingOnOp, TrackingOffOp>(op) || op->hasAttr("tracked")) &&
        !f.tracking)
      f.tracking = op;
  });
  return f;
}

/// A type with a fresh value: an integer or a float (sea.nondet), a memory
/// (sea.mem.nondet).
bool freshType(Type t) { return isa<IntegerType, MemType>(t) || isSeaFloat(t); }

std::string typeText(Type t) {
  std::string s;
  llvm::raw_string_ostream os(s);
  t.print(os);
  return s;
}

/// A manifest value entry: `type`, and `name`, the name of the NameLoc
/// at the top of `v`'s location (only at the top: a nested NameLoc gives
/// no name), else of `alias`'s, a value `v` stands for (a loop input's
/// operand); no name when neither has one.
json::Object valueJson(Value v, Value alias = {}) {
  json::Object o;
  o["type"] = typeText(v.getType());
  if (auto n = dyn_cast<NameLoc>(v.getLoc()))
    o["name"] = n.getName().str();
  else if (alias)
    if (auto n = dyn_cast<NameLoc>(alias.getLoc()))
      o["name"] = n.getName().str();
  return o;
}

/// The loop name a producer gave `loop` (kLoopNameAttr on its head's
/// terminator), or null.
Attribute givenLoopName(LoopOp loop) {
  Block &h = loop.getHead();
  if (h.empty() || !h.back().hasTrait<OpTrait::IsTerminator>())
    return {};
  return h.getTerminator()->getAttr(kLoopNameAttr);
}

/// The name of `loop` in generated declarations and rule options
/// (docs/design/PureLoops.md, "Loop names"): its sea.loop_name, else the
/// first sea.block_ids id of its head; empty when it has neither.
/// checkLoopNames has checked the given ones.
std::string loopNameOf(LoopOp loop) {
  if (auto n = dyn_cast_or_null<StringAttr>(givenLoopName(loop)))
    return n.str();
  if (ArrayAttr ids = blockIdsOf(&loop.getHead()); ids && !ids.empty())
    if (auto id = dyn_cast<StringAttr>(ids[0]))
      return id.str();
  return "";
}

/// A loop name a producer may give: `[A-Za-z_][A-Za-z0-9_]*` (no `.`, so
/// a declaration name splits at its roles; none of `,` `+` `@`, which the
/// rule options use; never a position id, which is a number).
bool validLoopName(StringRef n) {
  if (n.empty() || !(llvm::isAlpha(n[0]) || n[0] == '_'))
    return false;
  return llvm::all_of(n, [](char c) { return llvm::isAlnum(c) || c == '_'; });
}

/// The given loop names of `program` (kLoopNameAttr), before anything is
/// named by them: each a valid name (error summarize.loop-name) on the
/// head of a sea.loop (elsewhere: warning summarize.loop-name-ignored),
/// and no two loops of the program with one name when one of them is
/// given (error summarize.loop-name-clash). Two loops with one head id and
/// no given name are refused where the name is used: by generate's
/// declarations (summarize.generate-name-clash) and by a rule option that
/// names it (summarize.rule-head, summarizeLoops).
LogicalResult checkLoopNames(ProgramOp program) {
  llvm::SmallPtrSet<Operation *, 8> heads;
  llvm::StringMap<std::pair<LoopOp, bool>> seen;
  bool ok = true;
  program.walk<WalkOrder::PreOrder>([&](LoopOp l) {
    Block &h = l.getHead();
    if (!h.empty() && h.back().hasTrait<OpTrait::IsTerminator>())
      heads.insert(h.getTerminator());
    Attribute a = givenLoopName(l);
    if (a && !(isa<StringAttr>(a) && validLoopName(cast<StringAttr>(a)))) {
      std::string text;
      llvm::raw_string_ostream os(text);
      a.print(os);
      diag::error("summarize.loop-name",
                  "sea-summarize-loops: sea.loop_name " + text +
                      " of a loop of program @" + program.getSymName() +
                      " is not a string [A-Za-z_][A-Za-z0-9_]*",
                  l.getLoc());
      ok = false;
      return;
    }
    std::string n = loopNameOf(l);
    if (n.empty())
      return;
    auto [it, fresh] = seen.try_emplace(n, l, bool(a));
    if (!fresh && (a || it->second.second)) {
      diag::error("summarize.loop-name-clash",
                  "sea-summarize-loops: two loops of program @" +
                      program.getSymName() + " are named '" + n +
                      "' (sea.loop_name, or a head id equal to one; a loop "
                      "name keys the generated declarations and the rule "
                      "options)",
                  l.getLoc());
      ok = false;
    }
  });
  program.walk([&](Operation *op) {
    if (op->hasAttr(kLoopNameAttr) && !heads.contains(op))
      diag::warn("summarize.loop-name-ignored",
                 "sea-summarize-loops: a sea.loop_name not on the terminator "
                 "of a sea.loop's head block names nothing (a CFG loop "
                 "sea-lift-loops did not lift?)",
                 op->getLoc());
  });
  return success(ok);
}

/// The manifest entry of a loop: index, head (when its entry block has
/// sea.block_ids), name (when it has a sea.loop_name), position.
json::Object loopJson(LoopOp loop, unsigned index) {
  json::Object o;
  o["index"] = index;
  if (ArrayAttr ids = blockIdsOf(&loop.getHead()); ids && !ids.empty())
    if (auto id = dyn_cast<StringAttr>(ids[0]))
      o["head"] = id.str();
  if (auto n = dyn_cast_or_null<StringAttr>(givenLoopName(loop)))
    o["name"] = n.str();
  json::Object at;
  addManifestLocFields(at, loop.getLoc());
  for (auto &kv : at)
    o[kv.first] = std::move(kv.second);
  return o;
}

json::Object assertJson(StringRef role, Operation *a) {
  json::Object o;
  o["role"] = role.str();
  addManifestLocFields(o, a->getLoc());
  return o;
}

/// The refusal kind and message for `loop`, or none. `postEverywhere`:
/// decide as if every exit had a Post (the loop generate=inv-post would
/// make), so a loop is refused before anything is generated for it.
std::optional<std::pair<std::string, std::string>>
refusal(LoopOp loop, ProgramOp program, const Wto &wto,
        const LoopProgramFacts &facts, bool postEverywhere = false) {
  Block *pre = loop->getBlock();
  if (loop->getParentOp() != program.getOperation() ||
      (wto.contains(pre) && wto.depth(pre) > 0))
    return std::make_pair(
        std::string("summarize.nested"),
        std::string("the loop is in a sea.loop body or a CFG loop: its "
                    "context is not a constant (first slice: top-level "
                    "loops only)"));
  if (loop.getBody()
          .walk([](LoopOp) { return WalkResult::interrupt(); })
          .wasInterrupted())
    return std::make_pair(std::string("summarize.inner-loop"),
                          std::string("the body holds a sea.loop (first "
                                      "slice: no nested loops)"));
  // a cover in the body would be reached from the summary's fresh state,
  // which no execution need reach (the loop is kept: unrolled, its covers
  // are copied)
  if (loop.getBody()
          .walk([](CoverOp) { return WalkResult::interrupt(); })
          .wasInterrupted())
    return std::make_pair(
        std::string("summarize.cover"),
        std::string("the body holds a sea.cover: the summary runs one "
                    "iteration from a fresh state, which no execution need "
                    "reach, so the cover's answer would not be the loop's"));
  // havocsMem: the summary havocs a memory; havocsData: a data memory
  bool havocsMem = false, havocsData = false;
  auto check = [&](ValueRange vs) {
    for (Value v : vs) {
      if (!freshType(v.getType()))
        return false;
      if (isa<MemType>(v.getType())) {
        havocsMem = true;
        havocsData |= facts.roles->roleOf(v) == MemoryRoles::Role::Data;
      }
    }
    return true;
  };
  bool typesOk = check(loop.getStateArgs());
  for (unsigned j = 0, e = loop.getExits().size(); j < e && typesOk; ++j)
    if (postEverywhere || loop.getPost(j))
      typesOk = check(loop.getExits()[j]->getArguments());
  if (!typesOk)
    return std::make_pair(
        std::string("summarize.state-type"),
        std::string("a state value or a value of an exit with post is "
                    "neither an integer, a float nor a memory (no fresh "
                    "pointer or struct in the first slice)"));
  // a shadow memory in the state (or a post exit's values) is havocked by
  // an arbitrary shadow memory (sea.mem.nondet ... shadow); a memory value
  // that is shadow on some runs and data on others has no fresh value
  // (sea-verify-shadow refuses it too, shadow.mixed-chain)
  auto mixedIn = [&](ValueRange vs) {
    return llvm::any_of(vs, [&](Value v) {
      return facts.roles->roleOf(v) == MemoryRoles::Role::Mixed;
    });
  };
  bool mixedState = mixedIn(loop.getStateArgs());
  for (unsigned j = 0, e = loop.getExits().size(); j < e; ++j)
    if (postEverywhere || loop.getPost(j))
      mixedState |= mixedIn(loop.getExits()[j]->getArguments());
  if (mixedState)
    return std::make_pair(
        std::string("summarize.shadow-state"),
        std::string("the summary would havoc a memory that is a shadow "
                    "memory on some runs and a data memory on others (no "
                    "fresh value has both roles; docs/design/"
                    "ShadowMemories.md)"));
  // a shadow memory holds no pointer (shadow.pointer-cell): its fresh value
  // misses no pointer pieces
  if (havocsData && facts.pointerStore)
    return std::make_pair(
        std::string("summarize.mem-pointer-pieces"),
        std::string("the summary havocs a memory, and the program stores a "
                    "pointer into memory (a fresh memory holds no pointer "
                    "pieces; docs/design/PureLoops.md, D8)"));
  if (havocsMem && facts.tracking)
    return std::make_pair(
        std::string("summarize.mem-tracked"),
        std::string("the summary havocs a memory, and the program tracks "
                    "modifications (a fresh memory has no tracked marks; "
                    "docs/design/PureLoops.md, D8)"));
  return std::nullopt;
}

class Summarizer {
public:
  Summarizer(ProgramOp program, std::shared_ptr<MemoryRoles> roles)
      : program(program), b(program.getContext()), roles(std::move(roles)) {
    program.walk([&](Operation *op) {
      if (auto s = op->getAttrOfType<IntegerAttr>("site"))
        nextSite =
            std::max<uint64_t>(nextSite, s.getValue().getZExtValue() + 1);
    });
    star = b.getArrayAttr({b.getI64IntegerAttr(kSummaryCtxEntry)});
  }

  /// `rec`, when set: the loop's manifest entry, completed; `ruleRoles`:
  /// the roles of the asserts the loop rules added to the body (`body`
  /// for every other assert of the body)
  /// `effect`, when set: the written memory's value at each exit is the
  /// effect's sea.box.set (docs/design/LoopWriteRules.md, section 4.2), never
  /// a fresh memory
  /// `index`: the loop's pre-order index (its print scope without a name)
  void
  summarize(LoopOp loop, unsigned index, json::Object *rec,
            const llvm::DenseMap<Operation *, std::string> *ruleRoles = nullptr,
            const LoopEffectPlan *effect = nullptr);

private:
  /// The value the summary region `r` yields on `args` (its ops cloned at
  /// the builder's insertion point).
  Value apply(Region &r, ValueRange args) {
    IRMapping map;
    Block &blk = r.front();
    map.map(blk.getArguments(), args);
    for (Operation &op : blk.without_terminator())
      b.clone(op, map);
    return map.lookup(cast<YieldOp>(blk.getTerminator()).getValue());
  }
  /// A fresh value for `of` (its type) at a new site, context [*]; `site`,
  /// when set, gets its site number. A memory of a shadow class gets an
  /// arbitrary shadow memory (docs/design/ShadowMemories.md, 11).
  Value fresh(Location loc, Value of, StringRef name,
              uint64_t *siteOut = nullptr) {
    if (siteOut)
      *siteOut = nextSite;
    IntegerAttr site = b.getI64IntegerAttr(nextSite++);
    Type t = of.getType();
    if (isa<MemType>(t)) {
      auto mn =
          MemNondetOp::create(b, loc, t, b.getStringAttr(name), site, star);
      if (roles->roleOf(of) == MemoryRoles::Role::Shadow)
        mn.setShadow(true);
      return mn;
    }
    return NondetOp::create(b, loc, t, b.getStringAttr(name), site, star);
  }
  Location named(StringRef what, Location loc) {
    return obligationLoc(what, loc);
  }
  /// Strong prints of `vals` in the scope `<loopTag>.<what>`, each tagged
  /// by `names[k]`; a value of another type than integer, float, address,
  /// pointer or struct (a memory) is skipped (a sea.print shows a register
  /// value). A value no strong print may show (sea::mayPrintStrong: a
  /// box.all claim) gets the tag line `<name> = <unprinted: box.all
  /// claim>`. Nothing when no value is printable.
  void printValues(Location loc, const Twine &what, ValueRange vals,
                   ArrayRef<std::string> names) {
    std::string scope = (loopTag + "." + what).str();
    bool opened = false;
    for (auto [v, name] : llvm::zip_equal(vals, names)) {
      if (!isa<IntegerType, AddrType, PtrType, StructType>(v.getType()) &&
          !isSeaFloat(v.getType()))
        continue;
      if (!opened)
        PrintScopeOp::create(b, loc, b.getStringAttr(scope));
      opened = true;
      if (!mayPrintStrong(v)) {
        PrintOp::create(b, loc, ValueRange{},
                        b.getStringAttr(name + " = <unprinted: box.all claim>"),
                        StringAttr(), TypeAttr(), StringAttr(), ArrayAttr());
        continue;
      }
      PrintOp::create(b, loc, ValueRange{v}, b.getStringAttr(name),
                      StringAttr(), TypeAttr(), StringAttr(), ArrayAttr());
    }
    if (opened)
      PrintEndOp::create(b, loc, b.getStringAttr(scope));
  }
  /// The builder at the first point of `t`'s block where every value of
  /// `vals` is defined: after the last of them defined in the block, else
  /// at its start (so a loop rule's assert before `t` fails after them).
  void setPrintPoint(Operation *t, ValueRange vals) {
    Block *blk = t->getBlock();
    Operation *last = nullptr;
    for (Value v : vals)
      if (Operation *d = v.getDefiningOp(); d && d->getBlock() == blk)
        if (!last || last->isBeforeInBlock(d))
          last = d;
    if (last)
      b.setInsertionPointAfter(last);
    else
      b.setInsertionPointToStart(blk);
  }

  ProgramOp program;
  OpBuilder b;
  uint64_t nextSite = 0;
  ArrayAttr star;
  /// the print scope prefix of the loop being summarized
  std::string loopTag;
  /// the program's memory classes before any loop was summarized (the
  /// fresh values' roles; a summary keeps every class's role)
  std::shared_ptr<MemoryRoles> roles;
};

/// The print tag of a loop value: the NameLoc name at the top of `v`'s
/// location, else of `alias`'s (as the manifest's `name`), else `k`.
static std::string printName(Value v, Value alias, unsigned k) {
  if (auto n = dyn_cast<NameLoc>(v.getLoc()))
    return n.getName().str();
  if (alias)
    if (auto n = dyn_cast<NameLoc>(alias.getLoc()))
      return n.getName().str();
  return std::to_string(k);
}

void Summarizer::summarize(
    LoopOp loop, unsigned index, json::Object *rec,
    const llvm::DenseMap<Operation *, std::string> *ruleRoles,
    const LoopEffectPlan *effect) {
  Location loc = loop.getLoc();
  Block *pre = loop->getBlock();
  Block *head = &loop.getHead();
  const unsigned nIter = loop.getIterInit().size();
  SmallVector<Value> s0(loop.getIterInit());
  SmallVector<Value> x(loop.getIns());
  SmallVector<Block *> exits(loop.getExits().begin(), loop.getExits().end());
  Region &inv = loop.getInv();
  loopTag = "loop.";
  if (std::string n = loopNameOf(loop); !n.empty())
    loopTag += n;
  else
    loopTag += "#" + std::to_string(index);
  SmallVector<std::string> stateNames, inNames;
  for (auto [k, a] : llvm::enumerate(loop.getStateArgs()))
    stateNames.push_back(printName(a, {}, k));
  for (auto [k, a] : llvm::enumerate(loop.getInArgs()))
    inNames.push_back(printName(a, x[k], k));

  // P: Init, the fresh state, assume Inv
  b.setInsertionPoint(loop);
  // effect: lo0 = lo(s0, x), and the box.set's operands
  Value lo0, m0, base;
  if (effect && !effect->multiEnd) {
    lo0 = buildEffectLo0(b, *effect, loop);
    m0 = s0[effect->memory];
    base = x[effect->base];
  }
  printValues(loc, "init", s0, stateNames);
  printValues(loc, "in", x, inNames);
  SmallVector<Value> args(s0);
  llvm::append_range(args, x);
  auto init =
      AssertOp::create(b, named("sea.summary.init", loc), apply(inv, args));
  json::Array asserts, state, ins, exitsJson;
  asserts.push_back(assertJson("init", init));
  SmallVector<Value> s;
  for (auto [k, sk] : llvm::enumerate(loop.getStateArgs())) {
    uint64_t site = 0;
    s.push_back(fresh(loc, sk, "sea.summary.state", &site));
    json::Object o = valueJson(loop.getStateArgs()[k]);
    o["fresh_site"] = site;
    state.push_back(std::move(o));
  }
  for (auto [in, operand] : llvm::zip_equal(loop.getInArgs(), loop.getIns()))
    ins.push_back(valueJson(in, operand));
  args.assign(s.begin(), s.end());
  llvm::append_range(args, x);
  AssumeOp::create(b, loc, apply(inv, args));
  printValues(loc, "state", s, stateNames);

  // the body: inputs -> operands, sites at [*]
  for (auto [arg, v] : llvm::zip_equal(loop.getInArgs(), x))
    arg.replaceAllUsesWith(v);
  head->eraseArguments(nIter, head->getNumArguments() - nIter);
  std::vector<uint64_t> iterationSites;
  loop.getBody().walk([&](NondetSiteOpInterface site) {
    if (std::optional<uint64_t> n = site.getSite()) {
      site->setAttr("ctx", star);
      iterationSites.push_back(*n);
    }
  });
  loop.getBody().walk([&](AssertOp a) {
    StringRef role = "body";
    if (ruleRoles)
      if (auto it = ruleRoles->find(a); it != ruleRoles->end())
        role = it->second;
    asserts.push_back(assertJson(role, a));
  });
  // per exit, the fresh site of each value; null at the value an
  // effect's box.set gives (no fresh site), so positions stay aligned
  std::vector<json::Array> exitSites(exits.size());
  std::vector<std::optional<unsigned>> effectValue(exits.size());
  SmallVector<Operation *> terms;
  for (Block &blk : loop.getBody())
    if (isa<LoopNextOp, LoopExitOp>(blk.getTerminator()))
      terms.push_back(blk.getTerminator());

  // the terminators, while the summary regions still exist
  for (Operation *t : terms) {
    if (auto next = dyn_cast<LoopNextOp>(t)) {
      setPrintPoint(t, next.getValues());
      printValues(t->getLoc(), "next", next.getValues(), stateNames);
    } else {
      auto exit = cast<LoopExitOp>(t);
      SmallVector<std::string> names;
      for (auto [k, a] : llvm::enumerate(exits[exit.getExit()]->getArguments()))
        names.push_back(printName(a, {}, k));
      setPrintPoint(t, exit.getValues());
      printValues(t->getLoc(), "exit." + Twine(exit.getExit()),
                  exit.getValues(), names);
    }
    b.setInsertionPoint(t);
    if (auto next = dyn_cast<LoopNextOp>(t)) {
      args.assign(next.getValues().begin(), next.getValues().end());
      llvm::append_range(args, x);
      auto step = AssertOp::create(b, named("sea.summary.step", t->getLoc()),
                                   apply(inv, args));
      asserts.push_back(assertJson("step", step));
      auto u = UnreachableOp::create(b, t->getLoc());
      u->setDiscardableAttrs(t->getDiscardableAttrDictionary());
      t->erase();
      continue;
    }
    auto exit = cast<LoopExitOp>(t);
    unsigned j = exit.getExit();
    SmallVector<Value> v(exit.getValues());
    // the exit value the effect's box.set replaces (not havocked)
    std::optional<unsigned> eff;
    if (effect)
      if (auto it = effect->exitOperand.find(t);
          it != effect->exitOperand.end())
        eff = it->second;
    if (Region *post = loop.getPost(j)) {
      args.assign(x.begin(), x.end());
      llvm::append_range(args, s0);
      llvm::append_range(args, v);
      auto ex = AssertOp::create(b, named("sea.summary.exit", t->getLoc()),
                                 apply(*post, args));
      json::Object o = assertJson("exit", ex);
      o["exit"] = j;
      asserts.push_back(std::move(o));
      // one exit may be left from several blocks: each gets its own
      // fresh values
      for (auto [k, vi] : llvm::enumerate(v)) {
        if (eff && k == *eff) {
          exitSites[j].push_back(nullptr);
          continue;
        }
        uint64_t site = 0;
        vi = fresh(t->getLoc(), exits[j]->getArgument(k), "sea.summary.exit",
                   &site);
        exitSites[j].push_back(site);
      }
      args.assign(x.begin(), x.end());
      llvm::append_range(args, s0);
      llvm::append_range(args, v);
      AssumeOp::create(b, t->getLoc(), apply(*post, args));
    }
    if (eff) {
      Value count;
      // a masked effect: the gaps of [lo0, count) hold gap in the initial
      // memory, checked before the box.set (which consumes m0 in place)
      if (!effect->maskName.empty()) {
        count = buildEffectCount(b, t->getLoc(), *effect, j, x, v);
        Operation *ga =
            buildEffectGap(b, t->getLoc(), *effect, m0, base, lo0, count, x);
        json::Object o = assertJson("gap", ga);
        o["exit"] = j;
        asserts.push_back(std::move(o));
      }
      v[*eff] = buildEffectSet(b, t->getLoc(), *effect, j, m0, base, lo0, x, v,
                               count);
      effectValue[j] = *eff;
    }
    auto br = BrOp::create(b, t->getLoc(), v, exits[j]);
    br->setDiscardableAttrs(t->getDiscardableAttrDictionary());
    t->erase();
  }

  Region *outer = pre->getParent();
  outer->getBlocks().splice(std::next(pre->getIterator()),
                            loop.getBody().getBlocks());
  b.setInsertionPoint(loop);
  auto br = BrOp::create(b, loc, s, head);
  br->setDiscardableAttrs(loop->getDiscardableAttrDictionary());
  if (rec) {
    for (auto [j, sites] : llvm::enumerate(exitSites)) {
      json::Object o;
      o["index"] = j;
      o["post"] = loop.getPost(j) != nullptr;
      o["fresh_sites"] = std::move(sites);
      json::Array values;
      for (BlockArgument a : exits[j]->getArguments())
        values.push_back(valueJson(a));
      o["values"] = std::move(values);
      if (effectValue[j])
        o["effect_value"] = *effectValue[j];
      exitsJson.push_back(std::move(o));
    }
    llvm::sort(iterationSites);
    (*rec)["status"] = "summarized";
    (*rec)["state"] = std::move(state);
    (*rec)["ins"] = std::move(ins);
    (*rec)["exits"] = std::move(exitsJson);
    (*rec)["iteration_sites"] = json::Array(iterationSites);
    (*rec)["asserts"] = std::move(asserts);
  }
  loop->erase();
}

/// The markers of a summarized program: kSummarizedAttr, or a site at a
/// context with `*`; the first one found.
std::optional<Location> markerOf(ProgramOp program) {
  if (program->hasAttr(kSummarizedAttr))
    return program.getLoc();
  std::optional<Location> at;
  program.walk([&](NondetSiteOpInterface s) {
    if (!llvm::is_contained(ctxEntries(s.getCtxAttr()), kSummaryCtxEntry))
      return WalkResult::advance();
    at = s->getLoc();
    return WalkResult::interrupt();
  });
  return at;
}

/// Drops the markers: kSummarizedAttr and the entry `*` of every site's
/// context. Fails (postcondition) if (site, context) is no longer unique.
LogicalResult stripMarkers(ProgramOp program) {
  program->removeAttr(kSummarizedAttr);
  Builder b(program.getContext());
  llvm::StringMap<Operation *> seen;
  bool clash = false;
  program.walk([&](NondetSiteOpInterface s) {
    std::optional<uint64_t> site = s.getSite();
    if (!site)
      return;
    SmallVector<int64_t, 4> ctx = ctxEntries(s.getCtxAttr());
    if (llvm::is_contained(ctx, kSummaryCtxEntry)) {
      llvm::erase(ctx, kSummaryCtxEntry);
      if (ctx.empty())
        s->removeAttr("ctx");
      else
        s->setAttr("ctx", b.getI64ArrayAttr(ctx));
    }
    clash |= !seen.try_emplace(siteKey(*site, ctx), s).second;
  });
  if (clash)
    return postconditionFailed("sea-summarize-loops",
                               "two sites share a (site, context) after the "
                               "markers were stripped",
                               program.getOperation());
  return success();
}

/// Warns (summarize.manifest-ambiguous) for each manifest assert whose
/// location does not name one assert of the program.
void checkAssertKeys(ProgramOp program, const json::Array &loops) {
  llvm::StringMap<unsigned> count;
  program.walk([&](AssertOp a) { ++count[formatLoc(a.getLoc())]; });
  for (const json::Value &l : loops) {
    const json::Array *as = l.getAsObject()->getArray("asserts");
    if (!as)
      continue;
    for (const json::Value &a : *as) {
      const json::Object *o = a.getAsObject();
      // the key formatLoc gives: the manifest's fields in the text form
      std::string key;
      if (auto at = o->getString("at"))
        key = at->str();
      if (const json::Array *calls = o->getArray("at_inlined"))
        for (auto [i, c] : llvm::enumerate(*calls))
          key += (i ? "," : " inlined-at=") + c.getAsString()->str();
      if (auto n = o->getString("at_name"))
        key += (key.empty() ? "- name=" : " name=") + n->str();
      if (key.empty() || count.lookup(key) > 1)
        diag::warn("summarize.manifest-ambiguous",
                   "the manifest names an assert by a location that is not "
                   "unique in program @" +
                       program.getSymName().str() + ": '" + key +
                       "' (a client cannot tell the asserts apart)",
                   program.getLoc());
    }
  }
}

} // namespace

namespace {

/// What generation did, per loop op (after its rewrite).
struct Generated {
  /// loops without a summary that generation refused: their kind
  llvm::DenseMap<Operation *, std::string> refused;
  /// loops given a generated summary: the manifest's `functions`
  llvm::DenseMap<Operation *, json::Array> functions;
};

json::Object argJson(StringRef from, unsigned index, Type t) {
  return json::Object{
      {"from", from.str()}, {"index", index}, {"type", typeText(t)}};
}

/// A region `^bb0(<types>): %ok = sea.call @<name>(<integer and float args>);
/// sea.yield %ok` in `r`, and the declaration of @<name> at the end of
/// `module`; `from` names each type's source for the manifest. Fails on a
/// name that the module has already.
FailureOr<json::Object>
generateRegion(Region &r, ModuleOp module, Location loc, std::string name,
               ArrayRef<std::pair<StringRef, TypeRange>> groups,
               DictionaryAttr tag, uint64_t &omitted) {
  if (SymbolTable::lookupSymbolIn(module, name)) {
    diag::error("summarize.generate-name-clash",
                "sea-summarize-loops{generate}: the module has a symbol @" +
                    name +
                    " already (two loops with one head id, a sea.func of "
                    "that name, or another program's with the same "
                    "side-prefix)",
                loc);
    return failure();
  }
  OpBuilder b(module.getContext());
  Block *blk = new Block;
  r.push_back(blk);
  json::Array args, left;
  SmallVector<Value> operands;
  for (auto [from, types] : groups)
    for (auto [i, t] : llvm::enumerate(types)) {
      Value a = blk->addArgument(t, loc);
      if (isDeclArgType(t)) {
        operands.push_back(a);
        args.push_back(argJson(from, i, t));
      } else {
        left.push_back(argJson(from, i, t));
        ++omitted;
      }
    }
  Type i1 = b.getI1Type();
  b.setInsertionPointToEnd(blk);
  auto call = CallOp::create(b, loc, TypeRange{i1}, name, operands, ArrayAttr(),
                             ArrayAttr());
  YieldOp::create(b, loc, call.getResult(0));
  b.setInsertionPointToEnd(module.getBody());
  auto fn = FuncOp::create(
      b, loc, name, b.getFunctionType(ValueRange(operands).getTypes(), {i1}),
      b.getStringAttr("private"), ArrayAttr(), ArrayAttr());
  fn->setAttr(kSummaryGeneratedAttr, tag);
  return json::Object{
      {"name", name}, {"args", std::move(args)}, {"omitted", std::move(left)}};
}

/// Generation (SummarizeOptions::generate): every loop without a summary
/// that the first slice accepts gets an `inv` (and posts), calls of new
/// declarations; refused ones get nothing (a warning each).
LogicalResult generateSummaries(ProgramOp program, GenerateSummaries mode,
                                StringRef prefix, Generated &gen,
                                SummarizeCounts &n) {
  SmallVector<LoopOp> plain;
  program.walk<WalkOrder::PreOrder>([&](LoopOp l) {
    if (!l.hasSummary())
      plain.push_back(l);
  });
  if (plain.empty())
    return success();
  auto module = program->getParentOfType<ModuleOp>();
  if (!module) {
    diag::error("summarize.generate-no-module",
                "sea-summarize-loops{generate}: the program is in no module "
                "(the generated declarations go there)",
                program.getLoc());
    return failure();
  }
  Wto wto(program.getBody());
  LoopProgramFacts facts = programFacts(program);
  Builder ab(program.getContext());
  for (LoopOp l : plain) {
    auto why =
        refusal(l, program, wto, facts, mode == GenerateSummaries::InvPost);
    std::string head;
    if (!why) {
      head = loopNameOf(l);
      if (head.empty())
        why = std::make_pair(
            std::string("summarize.generate-no-head"),
            std::string("the loop's head has no sea.block_ids and no "
                        "sea.loop_name, so its functions have no name "
                        "(sea-stamp-block-ids stamps position ids)"));
    }
    if (why) {
      diag::warn(why->first,
                 "sea.loop gets no generated summary, the loop stays: " +
                     why->second,
                 l.getLoc());
      gen.refused[l] = why->first;
      ++n.generateRefused;
      continue;
    }
    Location loc = l.getLoc();
    OpBuilder b(l);
    unsigned nExits = l.getExits().size();
    auto nl = LoopOp::create(b, loc, l.getIterInit(), l.getIns(), l.getExits(),
                             nExits);
    nl->setDiscardableAttrs(l->getDiscardableAttrDictionary());
    nl.getBody().takeBody(l.getBody());
    std::string base = prefix.str() + ".loop." + head;
    auto tag = [&](StringRef role, std::optional<unsigned> j) {
      SmallVector<NamedAttribute> a{
          ab.getNamedAttr("program", program.getSymNameAttr()),
          ab.getNamedAttr("head", ab.getStringAttr(head)),
          ab.getNamedAttr("role", ab.getStringAttr(role))};
      if (j)
        a.push_back(ab.getNamedAttr("exit", ab.getI64IntegerAttr(*j)));
      return ab.getDictionaryAttr(a);
    };
    json::Array fns;
    TypeRange state = l.getIterInit().getTypes(), ins = l.getIns().getTypes();
    FailureOr<json::Object> inv =
        generateRegion(nl.getInv(), module, loc, base + ".inv",
                       {{"state", state}, {"ins", ins}},
                       tag("inv", std::nullopt), n.omittedArgs);
    if (failed(inv))
      return failure();
    (*inv)["role"] = "inv";
    fns.push_back(std::move(*inv));
    if (mode == GenerateSummaries::InvPost)
      for (unsigned j = 0; j < nExits; ++j) {
        FailureOr<json::Object> post = generateRegion(
            nl.getPosts()[j], module, loc, base + ".post." + std::to_string(j),
            {{"ins", ins},
             {"s0", state},
             {"exit", l.getExits()[j]->getArgumentTypes()}},
            tag("post", j), n.omittedArgs);
        if (failed(post))
          return failure();
        (*post)["role"] = "post";
        (*post)["exit"] = j;
        fns.push_back(std::move(*post));
      }
    l->erase();
    gen.functions[nl] = std::move(fns);
    ++n.generated;
  }
  return success();
}

} // namespace

namespace {

/// The first loop of `program`, other than `loop`, on a path from the
/// entry that does not leave through `loop`'s exits, that the pair
/// program's prefix cannot summarize (no summary, or a refused one); null
/// if there is none (docs/design/LoopWriteRules.md, section 4.3, Q15).
Operation *pairPrefixLoop(LoopOp loop, ProgramOp program, const Wto &wto,
                          const LoopProgramFacts &facts, const Generated &gen) {
  Region &r = program.getBody();
  llvm::SmallPtrSet<Block *, 32> reach{&r.front()};
  SmallVector<Block *> work{&r.front()};
  while (!work.empty()) {
    Block *blk = work.pop_back_val();
    if (blk->getTerminator() == loop.getOperation())
      continue;
    for (Block *succ : blk->getSuccessors())
      if (reach.insert(succ).second)
        work.push_back(succ);
  }
  for (Block &blk : r) {
    if (!reach.contains(&blk))
      continue;
    for (LoopOp other : blk.getOps<LoopOp>())
      // the prefix is summarized by the plain path (summarizeLoops on the
      // pair program), which takes a shadow state
      if (other != loop && (!other.hasSummary() || gen.refused.count(other) ||
                            refusal(other, program, wto, facts)))
        return other;
  }
  return nullptr;
}

/// The asserts of a pair program but `keep` become assumes at their
/// locations (`assumed`), those of a sea.box.all go (`dropped`: an
/// assumed box.all is refused by sea-vc, box-all.use-assume; dropping an
/// assumption is sound). Each location is listed once (A and B copy the
/// body's asserts).
void assumeAsserts(ProgramOp q, ArrayRef<Operation *> keep,
                   json::Array &assumed, json::Array &dropped) {
  llvm::SmallPtrSet<Operation *, 8> kept(keep.begin(), keep.end());
  SmallVector<AssertOp> asserts;
  q.walk([&](AssertOp a) {
    if (!kept.contains(a))
      asserts.push_back(a);
  });
  OpBuilder b(q.getContext());
  llvm::StringSet<> seenAssumed, seenDropped;
  for (AssertOp a : asserts) {
    json::Object o;
    addManifestLocFields(o, a.getLoc());
    std::string key = formatLoc(a.getLoc());
    Operation *box = a.getCond().getDefiningOp();
    if (box && isa<BoxAllOp>(box)) {
      if (seenDropped.insert(key).second)
        dropped.push_back(std::move(o));
      a->erase();
      if (box->use_empty())
        box->erase();
      continue;
    }
    if (seenAssumed.insert(key).second)
      assumed.push_back(std::move(o));
    b.setInsertionPoint(a);
    AssumeOp::create(b, a.getLoc(), a.getCond());
    a->erase();
  }
}

} // namespace

FailureOr<SummarizeCounts> summarizeLoops(ProgramOp program,
                                          const SummarizeOptions &opts) {
  SummarizeCounts n;
  if (opts.stripMarkers)
    if (std::optional<Location> at = markerOf(program)) {
      diag::error("summarize.strip-marked-input",
                  "sea-summarize-loops{strip-markers}: program @" +
                      program.getSymName().str() +
                      " is already summarized (sea.summarized, or a site "
                      "at a context with `*`): its markers would go without "
                      "a manifest entry",
                  *at);
      return failure();
    }
  // the prefix of the generated declarations' names: the program's name
  // unless side-prefix gives one
  std::string prefix =
      opts.sidePrefix.empty() ? program.getSymName().str() : opts.sidePrefix;
  if ((opts.generate != GenerateSummaries::None || !opts.rules.empty() ||
       !opts.pairs.empty() || !opts.effects.empty()) &&
      failed(checkLoopNames(program)))
    return failure();
  Generated gen;
  if (opts.generate != GenerateSummaries::None &&
      failed(generateSummaries(program, opts.generate, prefix, gen, n)))
    return failure();
  // the loop write rules (docs/design/LoopWriteRules.md, section 6):
  // refusals (errors), then the instrumentation P', before summarization
  llvm::DenseMap<Operation *, LoopRuleOutcome> ruled;
  // the manifest's writes of the loops of applied rules over two loops,
  // for a loop no per-loop rule records them for
  llvm::DenseMap<Operation *, json::Object> twoLoopWrites;
  // the pairs of loops (L1, L2, head ids) the rule pair applies to
  struct AppliedPair {
    LoopOp first, second;
    std::string h1, h2;
    LoopPairPlan plan;
  };
  SmallVector<AppliedPair> pairPlans;
  if (!opts.rules.empty() || !opts.pairs.empty() || !opts.effects.empty()) {
    SmallVector<std::pair<LoopOp, std::string>> named;
    llvm::StringMap<LoopOp> byHead;
    // the names a rule option uses (either side of <h1>+<h2> too)
    llvm::StringSet<> optionNames;
    for (const auto &kv : opts.rules)
      optionNames.insert(kv.getKey());
    for (const auto &hp : opts.pairs)
      optionNames.insert(hp.first), optionNames.insert(hp.second);
    for (const auto &hp : opts.effects)
      optionNames.insert(hp.first), optionNames.insert(hp.second);
    bool ambiguous = false;
    program.walk<WalkOrder::PreOrder>([&](LoopOp l) {
      std::string head = loopNameOf(l);
      if (head.empty())
        return;
      if (byHead.count(head) && optionNames.contains(head)) {
        diag::error("summarize.rule-head",
                    "sea-summarize-loops: two loops of program @" +
                        program.getSymName() + " are named '" + head +
                        "' (head id or sea.loop_name); a rule option cannot "
                        "tell them apart",
                    l.getLoc());
        ambiguous = true;
        return;
      }
      byHead[head] = l;
      if (opts.rules.count(head))
        named.push_back({l, head});
    });
    if (ambiguous)
      return failure();
    // the pairs of loops of this program: both heads name a loop of it
    SmallVector<std::pair<std::string, std::string>> pairsHere;
    llvm::StringMap<unsigned> inPairs;
    for (const auto &hp : opts.pairs)
      if (byHead.count(hp.first) && byHead.count(hp.second)) {
        pairsHere.push_back(hp);
        ++inPairs[hp.first];
        ++inPairs[hp.second];
      }
    // the effects over two loops of this program
    SmallVector<std::pair<std::string, std::string>> effectsHere;
    llvm::StringMap<unsigned> inEffects;
    for (const auto &hp : opts.effects)
      if (byHead.count(hp.first) && byHead.count(hp.second)) {
        effectsHere.push_back(hp);
        ++inEffects[hp.first];
        ++inEffects[hp.second];
      }
    auto module = program->getParentOfType<ModuleOp>();
    if ((!named.empty() || !pairsHere.empty() || !effectsHere.empty()) &&
        !module) {
      diag::error("summarize.rules-no-module",
                  "sea-summarize-loops{footprint, distinct, effect, pair}: "
                  "the program is in no module (the declarations go there)",
                  program.getLoc());
      return failure();
    }
    Wto wto(program.getBody());
    LoopProgramFacts facts = programFacts(program);
    // the claimed memory of a loop, by head id
    auto claimOf = [&](StringRef h) -> std::optional<unsigned> {
      auto it = opts.claims.find(h);
      if (it == opts.claims.end())
        return std::nullopt;
      return it->second;
    };
    // the pairs of loops first: checkLoopPair reads the loops before the
    // per-loop rules instrument them (their write-once claims would be a
    // second written memory); the rule entries go to the loops after them
    SmallVector<std::tuple<LoopOp, LoopOp, json::Object>> pairRules;
    for (const auto &hp : pairsHere) {
      const std::string &h1 = hp.first, &h2 = hp.second;
      LoopOp l1 = byHead.lookup(h1), l2 = byHead.lookup(h2);
      if (opts.rulesMatched)
        opts.rulesMatched->insert(h1 + "+" + h2);
      std::string heads = h1 + "+" + h2;
      LoopPairOutcome po;
      auto refusePair = [&](StringRef kind, const Twine &msg, LoopOp at) {
        diag::error(kind,
                    "sea-summarize-loops{pair}: loops " + heads +
                        " of program @" + program.getSymName() +
                        " refused: " + msg,
                    at.getLoc());
        po.rule = json::Object{{"rule", "pair"},
                               {"heads", json::Array{h1, h2}},
                               {"status", "refused"},
                               {"refusal", kind.str()}};
      };
      bool refused = false;
      for (auto [l, h] : {std::make_pair(l1, h1), std::make_pair(l2, h2)}) {
        if (refused)
          break;
        refused = true;
        if (auto it = gen.refused.find(l); it != gen.refused.end())
          refusePair(it->second, "generate= refused the summary of " + h, l);
        else if (!l.hasSummary())
          refusePair("summarize.rule-head",
                     "loop " + h + " has no summary and generate= is not given",
                     l);
        else if (auto why = refusal(l, program, wto, facts))
          refusePair(why->first, "loop " + h + ": " + why->second, l);
        else
          refused = false;
      }
      if (!refused && opts.instrumentOnly &&
          (inPairs[h1] > 1 || inPairs[h2] > 1)) {
        refusePair("summarize.pair-cfg",
                   "a loop of it is in another pair of loops (instrument-only "
                   "threads one write-once claim from one loop to the "
                   "other)",
                   l1);
        refused = true;
      }
      if (!refused &&
          failed(checkLoopPair(module, program, l1, h1, l2, h2,
                               pairPrefixLoop(l1, program, wto, facts, gen),
                               opts.instrumentOnly, *facts.roles, claimOf(h1),
                               claimOf(h2), po)))
        refused = true;
      if (refused) {
        ++n.ruleErrors;
      } else {
        twoLoopWrites.try_emplace(l1, std::move(po.writes1));
        twoLoopWrites.try_emplace(l2, std::move(po.writes2));
        pairPlans.push_back({l1, l2, h1, h2, std::move(*po.plan)});
      }
      pairRules.push_back({l1, l2, std::move(po.rule)});
    }
    // the effects over two loops, checked before the per-loop rules change
    // the loops, as the pairs
    SmallVector<std::tuple<LoopOp, LoopOp, json::Object>> effectRules;
    std::vector<LoopEffectsPlan> effectPlans;
    for (const auto &hp : effectsHere) {
      const std::string &h1 = hp.first, &h2 = hp.second;
      LoopOp l1 = byHead.lookup(h1), l2 = byHead.lookup(h2);
      if (opts.rulesMatched)
        opts.rulesMatched->insert(h1 + "+" + h2);
      std::string heads = h1 + "+" + h2;
      LoopEffectsOutcome eo;
      auto refuseEffect = [&](StringRef kind, const Twine &msg, LoopOp at) {
        diag::error(kind,
                    "sea-summarize-loops{effect}: loops " + heads +
                        " of program @" + program.getSymName() +
                        " refused: " + msg,
                    at.getLoc());
        eo.rule = json::Object{{"rule", "effect"},
                               {"heads", json::Array{h1, h2}},
                               {"status", "refused"},
                               {"refusal", kind.str()}};
      };
      bool refused = false;
      for (auto [l, h] : {std::make_pair(l1, h1), std::make_pair(l2, h2)}) {
        if (refused)
          break;
        refused = true;
        auto rq = opts.rules.find(h);
        if (auto it = gen.refused.find(l); it != gen.refused.end())
          refuseEffect(it->second, "generate= refused the summary of " + h, l);
        else if (!l.hasSummary())
          refuseEffect(
              "summarize.rule-head",
              "loop " + h + " has no summary and generate= is not given", l);
        else if (auto why = refusal(l, program, wto, facts))
          refuseEffect(why->first, "loop " + h + ": " + why->second, l);
        else if (inEffects[h] > 1 ||
                 (rq != opts.rules.end() && rq->second.effect))
          refuseEffect("summarize.rule-head",
                       "loop " + h +
                           " is in another effect (each loop's exit memory "
                           "is given by one effect)",
                       l);
        else
          refused = false;
      }
      if (!refused &&
          failed(checkLoopEffects(module, program, prefix, l1, h1, l2, h2,
                                  *facts.roles, claimOf(h1), claimOf(h2), eo)))
        refused = true;
      if (refused) {
        ++n.ruleErrors;
      } else {
        twoLoopWrites.try_emplace(l1, std::move(eo.writes1));
        twoLoopWrites.try_emplace(l2, std::move(eo.writes2));
        effectPlans.push_back(std::move(*eo.plan));
      }
      effectRules.push_back({l1, l2, std::move(eo.rule)});
    }
    for (auto &entry : named) {
      LoopOp l = entry.first;
      const std::string &head = entry.second;
      if (opts.rulesMatched)
        opts.rulesMatched->insert(head);
      LoopRuleRequest req = opts.rules.find(head)->second;
      req.memory = claimOf(head);
      // a loop in a pair of loops gets that pair's write-once claim, which
      // covers its own iterations too
      req.writeOnce = req.pair && opts.instrumentOnly && !inPairs.count(head);
      LoopRuleOutcome &out = ruled[l];
      // a loop the rules cannot be applied to: one error per rule
      auto refuse = [&](StringRef kind, const Twine &msg) {
        for (StringRef r : {"footprint", "distinct", "effect", "pair"}) {
          if ((r == "footprint" && !req.footprint && !req.effect) ||
              (r == "distinct" && !req.distinct) ||
              (r == "effect" && !req.effect) || (r == "pair" && !req.pair))
            continue;
          diag::error(kind,
                      "sea-summarize-loops{" + r + "}: loop " + head +
                          " of program @" + program.getSymName() +
                          " refused: " + msg,
                      l.getLoc());
          out.rules.push_back(json::Object{{"rule", r.str()},
                                           {"status", "refused"},
                                           {"refusal", kind.str()}});
          ++n.ruleErrors;
        }
      };
      if (auto it = gen.refused.find(l); it != gen.refused.end()) {
        refuse(it->second, "generate= refused its summary");
        continue;
      }
      if (!l.hasSummary()) {
        refuse("summarize.rule-head",
               "the loop has no summary and generate= is not given");
        continue;
      }
      if (auto why = refusal(l, program, wto, facts)) {
        refuse(why->first, why->second);
        continue;
      }
      if (req.pair)
        req.pairPrefixLoop = pairPrefixLoop(l, program, wto, facts, gen);
      if (failed(applyLoopRules(module, program, prefix, l, head, req,
                                *facts.roles, out))) {
        // applyLoopRules reported each rule; a postcondition failure
        // reports nothing in out.rules
        if (out.rules.empty())
          return failure();
        for (const json::Value &r : out.rules)
          n.ruleErrors += r.getAsObject()->getString("refusal").has_value();
        continue;
      }
      ++n.ruled;
    }
    for (auto &[l1, l2, rule] : pairRules) {
      for (LoopOp l : {l1, l2}) {
        if (!ruled.count(l) && !rule.getString("refusal"))
          ++n.ruled;
        ruled[l].rules.push_back(json::Object(rule));
      }
    }
    // the effects over two loops: their rule entries
    for (auto &[l1, l2, rule] : effectRules) {
      for (LoopOp l : {l1, l2}) {
        if (!ruled.count(l) && !rule.getString("refusal"))
          ++n.ruled;
        ruled[l].rules.push_back(json::Object(rule));
      }
    }
    // instrument-only: the write-once claim over each pair of loops
    if (opts.instrumentOnly)
      for (AppliedPair &ap : pairPlans)
        if (failed(addPairWriteOnce(ap.first, ap.plan, ruled[ap.first],
                                    ruled[ap.second])))
          return failure();
    // the effects over two loops: their obligations, and the box.set plan
    // of the second loop
    for (LoopEffectsPlan &ep : effectPlans)
      if (failed(applyLoopEffects(module, program, prefix, ep,
                                  !opts.instrumentOnly, ruled[ep.first],
                                  ruled[ep.second])))
        return failure();
  }
  // the manifest entry of a ruled loop: rules, writes, functions
  auto addRuleFields = [&](json::Object &o, Operation *l) {
    auto it = ruled.find(l);
    if (it == ruled.end())
      return;
    LoopRuleOutcome &out = it->second;
    o["rules"] = std::move(out.rules);
    if (out.hasWrites)
      o["writes"] = std::move(out.writes);
    else if (auto w = twoLoopWrites.find(l);
             w != twoLoopWrites.end() && !w->second.empty())
      o["writes"] = std::move(w->second);
    if (!out.functions.empty()) {
      json::Array fns;
      if (json::Array *given = o.getArray("functions"))
        fns = std::move(*given);
      for (json::Value &f : out.functions)
        fns.push_back(std::move(f));
      o["functions"] = std::move(fns);
    }
  };
  // a refusal or instrument-only: the manifest lists the ruled loops,
  // nothing is summarized
  if (n.ruleErrors || opts.instrumentOnly) {
    if (opts.manifestLoops) {
      unsigned i = 0;
      program.walk<WalkOrder::PreOrder>([&](LoopOp l) {
        auto it = ruled.find(l);
        if (it == ruled.end())
          return;
        json::Object o = loopJson(l, i++);
        bool refused = false;
        for (const json::Value &r : it->second.rules)
          if (auto k = r.getAsObject()->getString("refusal")) {
            if (!refused)
              o["refusal"] = k->str();
            refused = true;
          }
        o["status"] = refused ? "refused" : "instrumented";
        if (!refused) {
          json::Array as;
          l.getBody().walk([&](AssertOp a) {
            if (auto r = it->second.assertRoles.find(a);
                r != it->second.assertRoles.end())
              as.push_back(assertJson(r->second, a));
          });
          for (auto &[a, role] : it->second.outerAsserts)
            as.push_back(assertJson(role, a));
          o["asserts"] = std::move(as);
        }
        addRuleFields(o, l);
        opts.manifestLoops->push_back(std::move(o));
      });
    }
    return n;
  }
  // the pair programs, cloned from P' before it is summarized
  // (docs/design/LoopWriteRules.md, sections 4.3 and 6)
  auto pairProgram = [&](LoopOp l, const LoopPairPlan &plan,
                         json::Array loopsJson) -> LogicalResult {
    auto module = program->getParentOfType<ModuleOp>();
    PairProgramInfo info;
    FailureOr<ProgramOp> q = buildPairProgram(module, program, l, plan, info);
    if (failed(q))
      return failure();
    // the prefix: every other loop summarized as in the iteration
    // program (Q15), then every assert but the disjointness asserts an
    // assumption: they are the iteration program's (rests_on)
    SummarizeOptions sub;
    sub.stripMarkers = opts.stripMarkers;
    json::Array prefix;
    if (opts.manifestLoops)
      sub.manifestLoops = &prefix;
    FailureOr<SummarizeCounts> pn = summarizeLoops(*q, sub);
    if (failed(pn))
      return failure();
    if (pn->refused || findLoopOp(*q))
      return postconditionFailed("sea-summarize-loops",
                                 "a loop is left in the pair program",
                                 q->getOperation());
    json::Array assumed, dropped;
    assumeAsserts(*q, info.disjoint, assumed, dropped);
    // what the pair program's answer rests on, for sea-vc's
    // assume.pair-iteration line (the manifest's rests_on, on the program)
    Builder pb(q->getContext());
    (*q)->setAttr(kPairIterationAttr,
                  pb.getDictionaryAttr(
                      {pb.getNamedAttr("program", program.getSymNameAttr()),
                       pb.getNamedAttr("asserts", pb.getI64IntegerAttr(int64_t(
                                                      assumed.size())))}));
    ++n.pairPrograms;
    if (!opts.manifestPrograms)
      return success();
    json::Array as;
    for (Operation *a : info.disjoint)
      as.push_back(assertJson("pair", a));
    // the pair program assumes every assert of the iteration program it
    // copies (on a shadow written memory the sea.loop.nowrap asserts
    // among them). Each of the two programs that accesses a data memory
    // rests on its --check-inb (loopRulesCheckInb): on a data written
    // memory the no-wrap premise of the marks is the iteration program's
    // range check, and under --seam a program's data accesses assume
    // A-INB; a program with none (shadow accesses only) has no such
    // premise
    json::Array restsOn{json::Object{{"program", program.getSymName().str()},
                                     {"asserts", "all"},
                                     {"assumed", std::move(assumed)},
                                     {"dropped", std::move(dropped)}}};
    for (json::Value &v : loopRulesCheckInb(program))
      restsOn.push_back(std::move(v));
    for (json::Value &v : loopRulesCheckInb(*q))
      restsOn.push_back(std::move(v));
    // two loops: `body` are L1's sites (aligned with `a`), `body_b` L2's
    // (aligned with `b`)
    json::Object sites{{"body", json::Array(info.bodySites)},
                       {"a", json::Array(info.aSites)},
                       {"b", json::Array(info.bSites)}};
    if (plan.second)
      sites["body_b"] = json::Array(info.secondBodySites);
    json::Object e{
        {"kind", "pair"},
        {"loops", std::move(loopsJson)},
        {"iteration_sites", std::move(sites)},
        {"fresh_sites", json::Object{{"a", json::Array(info.aFresh)},
                                     {"b", json::Array(info.bFresh)}}},
        {"asserts", std::move(as)},
        {"prefix_loops", std::move(prefix)},
        {"rests_on", std::move(restsOn)}};
    checkAssertKeys(*q, json::Array{json::Object(e)});
    opts.manifestPrograms->push_back({plan.programName, std::move(e)});
    return success();
  };
  {
    auto loopRef = [&](StringRef head) {
      return json::Object{{"program", program.getSymName().str()},
                          {"head", head.str()}};
    };
    SmallVector<std::pair<LoopOp, std::string>> pairs;
    program.walk<WalkOrder::PreOrder>([&](LoopOp l) {
      if (auto it = ruled.find(l); it != ruled.end() && it->second.pair)
        pairs.push_back({l, loopNameOf(l)});
    });
    for (auto &[l, head] : pairs)
      if (failed(pairProgram(l, *ruled[l].pair, json::Array{loopRef(head)})))
        return failure();
    for (AppliedPair &ap : pairPlans)
      if (failed(pairProgram(ap.first, ap.plan,
                             json::Array{loopRef(ap.h1), loopRef(ap.h2)})))
        return failure();
  }
  SmallVector<LoopOp> loops;
  program.walk<WalkOrder::PreOrder>([&](LoopOp l) {
    if (l.hasSummary() || gen.refused.count(l))
      loops.push_back(l);
  });
  if (loops.empty())
    return n;
  // the manifest entries, by loop (pre-order index)
  std::vector<json::Object> recs;
  if (opts.manifestLoops)
    for (auto [i, l] : llvm::enumerate(loops)) {
      json::Object o = loopJson(l, i);
      if (auto it = gen.functions.find(l); it != gen.functions.end()) {
        o["summary"] = "generated";
        o["functions"] = std::move(it->second);
      } else if (l.hasSummary()) {
        o["summary"] = "given";
      }
      addRuleFields(o, l);
      recs.push_back(std::move(o));
    }
  // decide every loop first: summarizing one loop adds no cycle and moves
  // no other loop, so the decisions stay right while the program changes
  Wto wto(program.getBody());
  LoopProgramFacts facts = programFacts(program);
  SmallVector<std::pair<LoopOp, unsigned>> todo;
  for (auto [i, l] : llvm::enumerate(loops)) {
    if (auto it = gen.refused.find(l); it != gen.refused.end()) {
      // warned by generateSummaries; no summary, so not counted refused
      if (opts.manifestLoops) {
        recs[i]["status"] = "refused";
        recs[i]["refusal"] = it->second;
      }
      continue;
    }
    if (auto why = refusal(l, program, wto, facts)) {
      diag::warn(why->first,
                 "sea.loop summary not used, the loop stays: " + why->second,
                 l.getLoc());
      ++n.refused;
      if (opts.manifestLoops) {
        recs[i]["status"] = "refused";
        recs[i]["refusal"] = why->first;
      }
      continue;
    }
    todo.push_back({l, i});
  }
  // a refused loop may hold a summarized one only if that one is nested,
  // which is refused too: every loop in todo is top-level, so none is
  // erased by another's rewrite
  Summarizer s(program, facts.roles);
  for (auto [l, i] : todo) {
    auto it = ruled.find(l);
    const LoopRuleOutcome *out = it == ruled.end() ? nullptr : &it->second;
    s.summarize(l, i, opts.manifestLoops ? &recs[i] : nullptr,
                out ? &out->assertRoles : nullptr,
                out && out->effect ? &*out->effect : nullptr);
    // the rule asserts outside the body (effect over several loops)
    if (out && opts.manifestLoops && !out->outerAsserts.empty()) {
      json::Array *as = recs[i].getArray("asserts");
      for (auto &[a, role] : out->outerAsserts)
        as->push_back(assertJson(role, a));
    }
    ++n.summarized;
  }
  if (n.summarized && !opts.stripMarkers) {
    auto prev = program->getAttrOfType<IntegerAttr>(kSummarizedAttr);
    program->setAttr(
        kSummarizedAttr,
        IntegerAttr::get(IntegerType::get(program.getContext(), 64),
                         (prev ? prev.getInt() : 0) + n.summarized));
  }
  uint64_t left = 0;
  program.walk([&](LoopOp l) { left += l.hasSummary(); });
  if (left != n.refused)
    return (void)postconditionFailed("sea-summarize-loops",
                                     "a summarized sea.loop is left",
                                     program.getOperation()),
           failure();
  if (opts.stripMarkers && failed(stripMarkers(program)))
    return failure();
  if (opts.manifestLoops) {
    json::Array arr;
    for (json::Object &r : recs)
      arr.push_back(std::move(r));
    checkAssertKeys(program, arr);
    for (json::Value &v : arr)
      opts.manifestLoops->push_back(std::move(v));
  }
  return n;
}

json::Value summaryManifest(json::Object programs, bool stripped) {
  return json::Object{{"format", "sea-summary-manifest"},
                      {"version", kSummaryManifestVersion},
                      {"stripped", stripped},
                      {"programs", std::move(programs)}};
}

/// setBytecodeOutputQuery's query
static std::function<bool()> &bytecodeOutputQuery() {
  static std::function<bool()> q;
  return q;
}

void setBytecodeOutputQuery(std::function<bool()> query) {
  bytecodeOutputQuery() = std::move(query);
}

bool bytecodeOutputRequested() {
  return bytecodeOutputQuery() && bytecodeOutputQuery()();
}

/// `loc` with the unknown location at the bottom of its chain of names
/// replaced by `<innermost name>:0:0` (obligationLoc); else `loc`.
static Location withNamePosition(Location loc) {
  auto n = dyn_cast<NameLoc>(loc);
  if (!n)
    return loc;
  Location child = n.getChildLoc();
  if (isa<UnknownLoc>(child))
    child = FileLineColLoc::get(n.getName(), 0, 0);
  else
    child = withNamePosition(child);
  return child == n.getChildLoc() ? loc : NameLoc::get(n.getName(), child);
}

Location obligationLoc(StringRef name, Location src) {
  return NameLoc::get(StringAttr::get(src.getContext(), name),
                      withNamePosition(src));
}

void addManifestLocFields(json::Object &o, Location loc) {
  SourcePositions p = positionsOf(loc);
  if (!p.empty())
    o["at"] = fileLocText(p.front());
  if (p.size() > 1) {
    json::Array calls;
    for (FileLineColLoc c : ArrayRef(p).drop_front())
      calls.push_back(fileLocText(c));
    o["at_inlined"] = std::move(calls);
  }
  if (std::optional<std::string> name = locNameOf(loc))
    o["at_name"] = *name;
}

namespace {
class SummarizeLoopsPass
    : public PassWrapper<SummarizeLoopsPass, OperationPass<ModuleOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(SummarizeLoopsPass)

  SummarizeLoopsPass() = default;
  SummarizeLoopsPass(const SummarizeLoopsPass &other) : PassWrapper(other) {}

  StringRef getArgument() const final { return "sea-summarize-loops"; }
  StringRef getDescription() const final {
    return "sea.loop with a summary (inv, post) -> the summary and its "
           "obligations (docs/design/PureLoops.md)";
  }
  Option<bool> strip{
      *this, "strip-markers",
      llvm::cl::desc("drop the markers of a summarized program (the "
                     "attribute sea.summarized, the context entry `*` of "
                     "every site): a plain obligation program; needs "
                     "manifest (docs/design/PureLoops.md, \"Summaries in two "
                     "stages\")"),
      llvm::cl::init(false)};
  Option<std::string> generate{
      *this, "generate",
      llvm::cl::desc("inv: give every sea.loop without a summary an inv "
                     "that calls a new declaration @<program>.loop.<head>"
                     ".inv; inv-post: also a post per exit, "
                     "@<program>.loop.<head>.post.<j>; the definitions come "
                     "from a side file (--link); <head>: the loop's name, "
                     "the sea.loop_name of its head's terminator, else its "
                     "head id; no default (none)"),
      llvm::cl::init("")};
  Option<std::string> manifest{
      *this, "manifest",
      llvm::cl::desc("write the summary manifest to this file ('-': "
                     "stdout, shared with the printed module: give sea-opt "
                     "-o): per loop, the fresh and iteration sites and the "
                     "role of each assert, named by location; needs the "
                     "module printed with --mlir-print-debuginfo or as "
                     "bytecode"),
      llvm::cl::init("")};

  ListOption<std::string> footprint{
      *this, "footprint",
      llvm::cl::desc("loop write rule footprint on the loops with these "
                     "names (sea.loop_name, else the head id; so in every "
                     "rule): declarations @<program>.loop.<head>.fp.lo / "
                     ".fp.len (defined by a side file, --link) and an "
                     "assert sea.loop.within after each write; needs "
                     "strip-markers=true manifest=, or instrument-only "
                     "(docs/design/LoopWriteRules.md, section 4.1); in "
                     "every rule, <head>@<k> names the memory the rules are "
                     "about, state component k (the loop's other memories "
                     "are loop state; section 3, \"The claimed memory\")")};
  ListOption<std::string> distinct{
      *this, "distinct",
      llvm::cl::desc("loop write rule distinct on the loops with these head "
                     "ids: a ghost shadow memory per iteration and an assert "
                     "sea.loop.distinct before each write (no byte written "
                     "twice in one iteration); needs strip-markers=true "
                     "manifest=, or instrument-only "
                     "(docs/design/LoopWriteRules.md, section 4.3)")};
  ListOption<std::string> effect{
      *this, "effect",
      llvm::cl::desc("loop write rule effect on the loops with these head "
                     "ids: footprint, declarations "
                     "@<program>.loop.<head>.effect.value / .effect.count.<j>, "
                     "asserts sea.loop.value / sea.loop.tile at each "
                     "loop.next and sea.loop.count at each loop.exit, and the "
                     "written memory after the loop a sea.box.set; <h1>+<h2> "
                     "names two loops whose tiles interleave: declarations "
                     ".tile.lo / .tile.len / .rank / .trips.0 per loop, "
                     "asserts sea.loop.rank.init / .rank.step / .adjacent / "
                     ".trips, and the memory after the second loop one "
                     "sea.box.set; needs "
                     "strip-markers=true manifest=, or instrument-only "
                     "(docs/design/LoopWriteRules.md, section 4.2)")};
  ListOption<std::string> effectMask{
      *this, "effect-mask",
      llvm::cl::desc("loop write rule effect with a mask on the loops with "
                     "these head ids (one loop each; <head>@<k> as for "
                     "effect): effect, and declarations "
                     "@<program>.loop.<head>.effect.mask (offset, inputs -> "
                     "i1: the offsets the loop writes) / .effect.gap (offset, "
                     "inputs -> i8: what the others hold before the loop); "
                     "asserts sea.loop.mask after each write, sea.loop.value "
                     "on masked offsets, and sea.loop.gap after the loop; the "
                     "memory after the loop a sea.box.set of value on masked "
                     "offsets and gap on the others "
                     "(docs/design/LoopWriteRules.md, section 4.2, \"Masked "
                     "tiles\")")};
  ListOption<std::string> pair{
      *this, "pair",
      llvm::cl::desc("loop write rule pair on the loops with these head "
                     "ids: a declaration @<program>.loop.<head>.rank, an "
                     "assert sea.loop.rank at each loop.next, and the pair "
                     "program @<program>.pair.<head> (two iterations write "
                     "disjoint bytes, asserts sea.pair.disjoint); <h1>+<h2> "
                     "names two loops, L1 before L2: the pair program "
                     "@<program>.pair.<h1>.<h2> (an iteration of L1 and one "
                     "of L2 write disjoint bytes), no rank; with "
                     "instrument-only the write-once claim sea.loop.once "
                     "(over both loops for <h1>+<h2>); needs "
                     "strip-markers=true manifest=, or instrument-only "
                     "(docs/design/LoopWriteRules.md, section 4.3)")};
  ListOption<std::string> sidePrefix{
      *this, "side-prefix",
      llvm::cl::desc("<program>=<prefix>,...: the declarations that "
                     "generate and the rules add for the loops of "
                     "<program> are named @<prefix>.loop.<name>.<role> "
                     "instead of @<program>.loop.<name>.<role>, so one side "
                     "file serves programs of other names (a mutant); a "
                     "program the module does not have is error "
                     "summarize.side-prefix (docs/design/PureLoops.md, "
                     "\"Loop names\")")};
  Option<bool> instrumentOnly{
      *this, "instrument-only",
      llvm::cl::desc("apply footprint / distinct / effect / pair and summarize "
                     "nothing: the "
                     "instrumented program, for bounded runs (sea-vc "
                     "--unroll); needs manifest="),
      llvm::cl::init(false)};

  void runOnOperation() override {
    // the manifest names asserts by the locations the pass sees; a module
    // printed as text without them gets positions of the printed file
    if (!manifest.empty() && !OpPrintingFlags().shouldPrintDebugInfo() &&
        !bytecodeOutputRequested()) {
      diag::error("summarize.manifest-no-debuginfo",
                  "sea-summarize-loops{manifest}: the manifest names asserts "
                  "by their locations, which the printed module keeps only "
                  "with --mlir-print-debuginfo (or --emit-bytecode)");
      return signalPassFailure();
    }
    if (strip && manifest.empty()) {
      diag::error("summarize.strip-no-manifest",
                  "sea-summarize-loops{strip-markers}: needs manifest=<file> "
                  "(the manifest keeps what the markers said: which inputs "
                  "are the summarized iteration's, which asserts are "
                  "obligations)");
      return signalPassFailure();
    }
    GenerateSummaries mode = GenerateSummaries::None;
    if (generate == "inv")
      mode = GenerateSummaries::Inv;
    else if (generate == "inv-post")
      mode = GenerateSummaries::InvPost;
    else if (!generate.empty()) {
      diag::error("summarize.generate-option",
                  "sea-summarize-loops{generate}: '" + generate.getValue() +
                      "' is not inv or inv-post");
      return signalPassFailure();
    }
    // a loop named as <head>@<k>: the rules are about its memory state
    // component k, every other memory component is loop state
    // (docs/design/LoopWriteRules.md, section 3, "The claimed memory"); one
    // claimed memory per loop, given in any item that names it
    llvm::StringMap<unsigned> claims;
    auto headOf = [&](StringRef rule, StringRef item,
                      std::string &head) -> LogicalResult {
      if (!item.contains('@')) {
        head = item.str();
        return success();
      }
      auto [h, k] = item.split('@');
      unsigned idx = 0;
      if (h.empty() || k.getAsInteger(10, idx)) {
        diag::error("summarize.rule-memory",
                    "sea-summarize-loops{" + rule + "}: '" + item +
                        "' is not <head>@<index> with the state component "
                        "index of the claimed memory");
        return failure();
      }
      head = h.str();
      auto [it, fresh] = claims.try_emplace(h, idx);
      if (!fresh && it->second != idx) {
        diag::error("summarize.rule-memory",
                    "sea-summarize-loops{" + rule + "}: loop " + h +
                        " is claimed with memories @" + Twine(it->second) +
                        " and @" + Twine(idx) +
                        " (one claimed memory per loop)");
        return failure();
      }
      return success();
    };
    llvm::StringMap<LoopRuleRequest> rules;
    std::string head;
    for (const std::string &h : footprint) {
      if (failed(headOf("footprint", h, head)))
        return signalPassFailure();
      rules[head].footprint = true;
    }
    for (const std::string &h : distinct) {
      if (failed(headOf("distinct", h, head)))
        return signalPassFailure();
      rules[head].distinct = true;
    }
    // the heads of an item <h1>+<h2> (each may carry its claim)
    auto headsOf = [&](StringRef rule, SmallVectorImpl<StringRef> &parts,
                       SmallVectorImpl<std::string> &heads) -> LogicalResult {
      for (StringRef x : parts) {
        if (failed(headOf(rule, x, head)))
          return failure();
        heads.push_back(head);
      }
      return success();
    };
    // effect=<h1>+<h2>: an effect over two loops (Theorem E-k)
    std::vector<std::pair<std::string, std::string>> effects;
    for (const std::string &h : effect) {
      StringRef hs(h);
      if (!hs.contains('+')) {
        if (failed(headOf("effect", h, head)))
          return signalPassFailure();
        rules[head].effect = true;
        continue;
      }
      SmallVector<StringRef> parts;
      hs.split(parts, '+');
      if (parts.size() > 2 &&
          llvm::none_of(parts, [](StringRef x) { return x.empty(); })) {
        diag::error("summarize.effect-loops-count",
                    "sea-summarize-loops{effect}: '" + h +
                        "' names more than two loops (Theorem E-k is proved "
                        "for two loops; docs/design/LoopWriteRules.md, "
                        "section 4.2)");
        return signalPassFailure();
      }
      SmallVector<std::string> heads;
      if (parts.size() == 2 && failed(headsOf("effect", parts, heads)))
        return signalPassFailure();
      if (parts.size() != 2 || heads[0].empty() || heads[1].empty() ||
          heads[0] == heads[1]) {
        diag::error("summarize.rule-head",
                    "sea-summarize-loops{effect}: '" + h +
                        "' is not <h1>+<h2> with two different head ids");
        return signalPassFailure();
      }
      effects.push_back({heads[0], heads[1]});
    }
    // effect-mask=<h>: the masked effect of one loop (sea-bed's
    // masked_tile_effect); no form over two loops is proved
    for (const std::string &h : effectMask) {
      if (StringRef(h).contains('+')) {
        diag::error("summarize.effect-mask-loops",
                    "sea-summarize-loops{effect-mask}: '" + h +
                        "' names several loops; the masked effect is proved "
                        "for one loop (docs/design/LoopWriteRules.md, section "
                        "4.2, \"Masked tiles\")");
        return signalPassFailure();
      }
      if (failed(headOf("effect-mask", h, head)))
        return signalPassFailure();
      rules[head].effect = true;
      rules[head].masked = true;
    }
    // pair=<h1>+<h2>: a pair of loops (Theorem P2)
    std::vector<std::pair<std::string, std::string>> pairs;
    for (const std::string &h : pair) {
      StringRef hs(h);
      if (!hs.contains('+')) {
        if (failed(headOf("pair", h, head)))
          return signalPassFailure();
        rules[head].pair = true;
        continue;
      }
      SmallVector<StringRef> parts;
      hs.split(parts, '+');
      SmallVector<std::string> heads;
      if (parts.size() == 2 && failed(headsOf("pair", parts, heads)))
        return signalPassFailure();
      if (parts.size() != 2 || heads[0].empty() || heads[1].empty() ||
          heads[0] == heads[1]) {
        diag::error("summarize.rule-head",
                    "sea-summarize-loops{pair}: '" + h +
                        "' is not <h1>+<h2> with two different head ids "
                        "(the rule pair takes one loop or two)");
        return signalPassFailure();
      }
      pairs.push_back({heads[0], heads[1]});
    }
    if ((!rules.empty() || !pairs.empty() || !effects.empty() ||
         instrumentOnly) &&
        (manifest.empty() || !(strip || instrumentOnly))) {
      diag::error("summarize.rules-two-stage",
                  "sea-summarize-loops{footprint, distinct, effect, pair, "
                  "instrument-only}: "
                  "the loop write rules need the two-stage form, "
                  "strip-markers=true manifest=<file> (instrument-only: "
                  "manifest=<file>), so that the manifest names their "
                  "asserts (docs/design/LoopWriteRules.md, section 4)");
      return signalPassFailure();
    }
    // side-prefix=<program>=<prefix>: every program named once, and a
    // program of the module
    llvm::StringMap<std::string> prefixes;
    for (const std::string &item : sidePrefix) {
      auto [prog, pre] = StringRef(item).split('=');
      if (prog.empty() || pre.empty() || pre.contains('=')) {
        diag::error("summarize.side-prefix",
                    "sea-summarize-loops{side-prefix}: '" + item +
                        "' is not <program>=<prefix>");
        return signalPassFailure();
      }
      if (!prefixes.try_emplace(prog, pre.str()).second) {
        diag::error("summarize.side-prefix",
                    "sea-summarize-loops{side-prefix}: program " + prog +
                        " is given two prefixes");
        return signalPassFailure();
      }
      auto named = getOperation().lookupSymbol<ProgramOp>(prog);
      if (!named) {
        diag::error("summarize.side-prefix",
                    "sea-summarize-loops{side-prefix}: the module has no "
                    "program @" +
                        prog);
        return signalPassFailure();
      }
    }
    llvm::StringSet<> matched;
    uint64_t ruleErrors = 0;
    json::Object programs;
    std::vector<std::pair<std::string, json::Object>> added;
    // the programs first: generation adds declarations to the module
    SmallVector<ProgramOp> progs(getOperation().getOps<ProgramOp>());
    for (ProgramOp p : progs) {
      json::Array loops;
      SummarizeOptions opts;
      opts.stripMarkers = strip;
      opts.generate = mode;
      opts.sidePrefix = prefixes.lookup(p.getSymName());
      opts.rules = rules;
      opts.claims = claims;
      opts.pairs = pairs;
      opts.effects = effects;
      opts.instrumentOnly = instrumentOnly;
      opts.rulesMatched = &matched;
      if (!manifest.empty()) {
        opts.manifestLoops = &loops;
        opts.manifestPrograms = &added;
      }
      FailureOr<SummarizeCounts> n = summarizeLoops(p, opts);
      if (failed(n))
        return signalPassFailure();
      ruleErrors += n->ruleErrors;
      if (n->summarized || n->refused || n->generated || n->generateRefused ||
          n->ruled)
        SEA_LOG(logSummarize, log::Flow)
            .kv("summarized", n->summarized)
            .kv("refused", n->refused)
            .kv("generated", n->generated)
            .kv("generate-refused", n->generateRefused)
            .kv("omitted-args", n->omittedArgs)
            .kv("ruled", n->ruled)
            .kv("pair-programs", n->pairPrograms);
      if (!loops.empty()) {
        json::Object e{{"loops", std::move(loops)}};
        if (!opts.sidePrefix.empty())
          e["side_prefix"] = opts.sidePrefix;
        programs[p.getSymName()] = std::move(e);
      }
    }
    for (auto &[name, e] : added)
      programs[name] = std::move(e);
    // a sea.loop_name off a sea.loop's head names nothing: the heads of
    // the loops summarized here (their bodies are blocks of the program
    // now) and their copies in the pair programs; dropped, so a later run
    // or reader sees no stale name (docs/design/PureLoops.md, "Loop names")
    for (ProgramOp p : getOperation().getOps<ProgramOp>()) {
      llvm::SmallPtrSet<Operation *, 8> heads;
      p.walk([&](LoopOp l) {
        Block &h = l.getHead();
        if (!h.empty() && h.back().hasTrait<OpTrait::IsTerminator>())
          heads.insert(h.getTerminator());
      });
      p.walk([&](Operation *op) {
        if (!heads.contains(op))
          op->removeAttr(kLoopNameAttr);
      });
    }
    for (const auto &kv : rules)
      if (!matched.contains(kv.getKey())) {
        // several loops joined by `+` (docs/design/LoopWriteRules.md,
        // section 6) are implemented for pair only
        diag::error(
            "summarize.rule-head",
            "sea-summarize-loops{footprint, distinct, effect, pair}: head "
            "id '" +
                kv.getKey() +
                "' names no sea.loop of the module (loop names: "
                "sea-stamp-block-ids" +
                (kv.getKey().contains('+')
                     ? "; of the rules only pair and effect take several "
                       "loops, <h1>+<h2>"
                     : "") +
                ")");
        ++ruleErrors;
      }
    for (const auto &[h1, h2] : effects)
      if (!matched.contains(h1 + "+" + h2)) {
        diag::error("summarize.rule-head",
                    "sea-summarize-loops{effect}: head ids '" + h1 + "+" + h2 +
                        "' name no two sea.loop of one program (loop names: "
                        "sea-stamp-block-ids)");
        ++ruleErrors;
      }
    for (const auto &[h1, h2] : pairs)
      if (!matched.contains(h1 + "+" + h2)) {
        diag::error("summarize.rule-head",
                    "sea-summarize-loops{pair}: head ids '" + h1 + "+" + h2 +
                        "' name no two sea.loop of one program (loop names: "
                        "sea-stamp-block-ids)");
        ++ruleErrors;
      }
    if (manifest.empty())
      return;
    json::Value file =
        summaryManifest(std::move(programs), strip && !instrumentOnly);
    if (failed(writeFileAtomic(
            manifest,
            [&](raw_ostream &os) {
              os << llvm::formatv("{0:2}", file) << "\n";
              return success();
            },
            "summarize.manifest-out", "sea-summarize-loops{manifest}")))
      return signalPassFailure();
    // the manifest lists the refused loops; the requested obligations
    // were not made
    if (ruleErrors)
      return signalPassFailure();
  }
};
} // namespace

std::unique_ptr<Pass> createSummarizeLoopsPass() {
  return std::make_unique<SummarizeLoopsPass>();
}

} // namespace sea
