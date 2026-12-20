// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- UnrollLoops.cpp - the loops file: loop structure and bounds --------===//
//
// include/sea/Transforms/UnrollLoops.h; the format is
// docs/reference/loops-file.md.
//
// Contract of sea-dump-loops{out= bound= at=} (format=json, the default;
// format=wto edges= prints the WTO as text: DumpLoopsWto.cpp).
//   Accepts: any module of sea.programs (read-only; a CFG with loops,
//     irreducible, or without loops).
//   Produces: the loops file at `out` ("-": stdout), written whole
//     (writeFileAtomic); the module is unchanged.
//   Errors: a format other than json / wto, edges with format=json, or
//     out / bound / at with format=wto (unroll.dump-loops-options); a
//     sea.loop that cannot be inlined (the pass fails, nothing is written or
//     printed; sea-inline-loops reports why); an `at` head that
//     heads no loop of a program (unroll.unknown-head, naming the heads), as
//     sea-unroll; with several programs it must head a loop in each.
//
//===----------------------------------------------------------------------===//

#include "sea/Transforms/UnrollLoops.h"

#include "sea/Analysis/Wto.h"
#include "sea/Support/Diag.h"
#include "sea/Support/WriteFile.h"
#include "sea/Transforms/InlineLoops.h"

#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/Location.h"
#include "mlir/Pass/Pass.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/Support/FormatVariadic.h"
#include "llvm/Support/MemoryBuffer.h"

using namespace mlir;
namespace json = llvm::json;

namespace sea {

namespace {

/// The names sea-unroll gives the blocks (Unroller::blockName and its
/// position ids).
class BlockNames {
public:
  explicit BlockNames(Region &region) {
    bool any =
        llvm::any_of(region, [](Block &b) { return bool(blockIdsOf(&b)); });
    for (auto [i, b] : llvm::enumerate(region)) {
      std::string n;
      if (any) {
        if (ArrayAttr ids = blockIdsOf(&b); ids && !ids.empty())
          if (auto s = dyn_cast<StringAttr>(ids[0]))
            n = s.str();
        if (n.empty()) {
          llvm::raw_string_ostream os(n);
          b.printAsOperand(os);
        }
      } else {
        n = std::to_string(i);
      }
      names[&b] = n;
    }
  }
  const std::string &operator[](Block *b) const { return names.at(b); }

private:
  std::map<Block *, std::string> names;
};

json::Value locText(Block *b) {
  if (b->empty())
    return nullptr;
  Location loc = b->front().getLoc();
  FileLineColLoc fl = loc->findInstanceOf<FileLineColLoc>();
  if (!fl)
    return nullptr;
  return (fl.getFilename().getValue() + ":" + Twine(fl.getLine()) + ":" +
          Twine(fl.getColumn()))
      .str();
}

} // namespace

FailureOr<json::Object> loopsOf(ProgramOp program,
                                std::optional<unsigned> bound,
                                const UnrollHeadBounds &at) {
  // the loops of the CFG form: sea.loop ops inlined as the unrolling sees
  // them (docs/design/PureLoops.md), on a copy (the input stays as read)
  if (findLoopOp(program)) {
    OwningOpRef<ProgramOp> inlined = cast<ProgramOp>(program->clone());
    if (failed(inlineLoops(*inlined))) // reported
      return failure();
    return loopsOf(*inlined, bound, at);
  }
  Region &region = program.getBody();
  Wto wto(region);
  BlockNames names(region);
  unsigned n = wto.numComponents();
  // children of each component, in WTO order
  std::vector<std::vector<unsigned>> children(n);
  std::vector<unsigned> top;
  std::function<void(ArrayRef<WtoElement>, std::optional<unsigned>)> collect =
      [&](ArrayRef<WtoElement> es, std::optional<unsigned> parent) {
        for (const WtoElement &e : es) {
          if (!e.isComponent())
            continue;
          unsigned c = e.getComponent();
          (parent ? children[*parent] : top).push_back(c);
          collect(wto.component(c).body, c);
        }
      };
  collect(wto.elements(), std::nullopt);
  std::function<json::Value(unsigned)> loop = [&](unsigned c) -> json::Value {
    const WtoComponent &comp = wto.component(c);
    Block *h = comp.head;
    std::string head = names[h];
    // the exit targets: blocks outside the loop that an edge from inside
    // reaches, in WTO order of the source, then successor order
    llvm::SetVector<Block *> exits;
    for (Block *b : wto.order())
      if (wto.componentContains(c, b))
        for (Block *s : b->getSuccessors())
          if (!wto.componentContains(c, s))
            exits.insert(s);
    json::Array exitNames;
    for (Block *e : exits)
      exitNames.push_back(names[e]);
    json::Array kids;
    for (unsigned k : children[c])
      kids.push_back(loop(k));
    json::Value b = nullptr;
    if (auto it = at.find(head); it != at.end())
      b = int64_t(it->second);
    else if (bound)
      b = int64_t(*bound);
    return json::Object{{"head", head},
                        {"loc", locText(h)},
                        {"depth", int64_t(comp.depth)},
                        {"bound", std::move(b)},
                        {"exits", std::move(exitNames)},
                        {"children", std::move(kids)}};
  };
  json::Array loops;
  for (unsigned c : top)
    loops.push_back(loop(c));
  json::Object o;
  o["bound"] = bound ? json::Value(int64_t(*bound)) : json::Value(nullptr);
  o["loops"] = std::move(loops);
  return o;
}

void addReachedCuts(json::Object &programObj, const ReachedCuts &r) {
  std::function<void(json::Array &)> walk = [&](json::Array &loops) {
    for (json::Value &v : loops) {
      json::Object *l = v.getAsObject();
      if (!l)
        continue;
      std::optional<StringRef> head = l->getString("head");
      json::Array reached, ufModel;
      for (size_t k = 0; k < r.cuts.size(); ++k) {
        const UnrollCut &c = r.cuts[k];
        if (!head || c.head != *head)
          continue;
        auto ctx = [&] {
          json::Array a;
          for (int64_t i : c.ctx)
            a.push_back(i);
          return a;
        };
        if (k < r.ufModel.size() && r.ufModel[k])
          ufModel.push_back(ctx());
        reached.push_back(ctx());
      }
      (*l)["reached"] = std::move(reached);
      if (!ufModel.empty())
        (*l)["reached_uf_model"] = std::move(ufModel);
      if (json::Array *kids = l->getArray("children"))
        walk(*kids);
    }
  };
  if (json::Array *loops = programObj.getArray("loops"))
    walk(*loops);
  programObj["cut_check"] =
      json::Object{{"status", r.status}, {"complete", r.complete}};
}

json::Value loopsFile(json::Object programs) {
  return json::Object{{"version", kLoopsFileVersion},
                      {"programs", std::move(programs)}};
}

LogicalResult readUnrollBounds(StringRef path,
                               std::map<std::string, UnrollHeadBounds> &out) {
  auto fail = [&](const Twine &why) {
    diag::error("unroll.bounds-file",
                ("--unroll-bounds '" + path + "': " + why).str());
    return failure();
  };
  auto buf = llvm::MemoryBuffer::getFileOrSTDIN(path);
  if (!buf)
    return fail("cannot read: " + buf.getError().message());
  llvm::Expected<json::Value> v = json::parse((*buf)->getBuffer());
  if (!v)
    return fail("not JSON: " + toString(v.takeError()));
  json::Object *file = v->getAsObject();
  if (!file)
    return fail("not a JSON object");
  if (json::Value *ver = file->get("version")) {
    std::optional<int64_t> n = ver->getAsInteger();
    if (!n || *n != kLoopsFileVersion)
      return fail("version " + llvm::formatv("{0}", *ver).str() +
                  ", this build reads version " + Twine(kLoopsFileVersion));
  }
  json::Object *programs = file->getObject("programs");
  if (!programs)
    return fail("no \"programs\" object");
  for (auto &entry : *programs) {
    std::string name = entry.first.str();
    json::Object *p = entry.second.getAsObject();
    if (!p)
      return fail("program '" + name + "' is not an object");
    UnrollHeadBounds &bounds = out[name];
    llvm::StringSet<> seen;
    std::function<LogicalResult(const json::Array &)> walk =
        [&](const json::Array &loops) -> LogicalResult {
      for (const json::Value &lv : loops) {
        const json::Object *l = lv.getAsObject();
        std::optional<StringRef> head = l ? l->getString("head") : std::nullopt;
        if (!head)
          return fail("a loop of program '" + name +
                      "' without a string \"head\"");
        if (!seen.insert(*head).second)
          return fail("program '" + name + "' names the head '" + *head +
                      "' twice");
        if (const json::Value *b = l->get("bound"); b && !b->getAsNull()) {
          std::optional<int64_t> k = b->getAsInteger();
          if (!k || *k < 1 || *k > int64_t(~0u))
            return fail("the bound of head '" + *head + "' in program '" +
                        name + "' is not a positive integer");
          bounds[head->str()] = unsigned(*k);
        }
        if (const json::Value *kids = l->get("children")) {
          const json::Array *a = kids->getAsArray();
          if (!a)
            return fail("\"children\" of head '" + *head + "' is not an array");
          if (failed(walk(*a)))
            return failure();
        }
      }
      return success();
    };
    const json::Array *loops = p->getArray("loops");
    if (!loops)
      return fail("program '" + name + "' has no \"loops\" array");
    if (failed(walk(*loops)))
      return failure();
  }
  return success();
}

namespace {

class DumpLoopsPass
    : public PassWrapper<DumpLoopsPass, OperationPass<ModuleOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(DumpLoopsPass)

  DumpLoopsPass() = default;
  DumpLoopsPass(const DumpLoopsPass &other) : PassWrapper(other) {}

  StringRef getArgument() const final { return "sea-dump-loops"; }
  StringRef getDescription() const final {
    return "Write the loops file: each program's loops (WTO components) "
           "as JSON, with their bounds (docs/reference/loops-file.md); "
           "format=wto: the WTO as text on stderr";
  }

  Option<std::string> format{
      *this, "format",
      llvm::cl::desc("json: the loops file (default); wto: each program's "
                     "weak topological order as text on stderr"),
      llvm::cl::init("json")};
  Option<bool> edges{*this, "edges",
                     llvm::cl::desc("format=wto: also print each edge's "
                                    "feedback / exits / entries"),
                     llvm::cl::init(false)};
  Option<std::string> out{*this, "out",
                          llvm::cl::desc("the file to write ('-': stdout)"),
                          llvm::cl::init("-")};
  Option<unsigned> bound{
      *this, "bound",
      llvm::cl::desc("the bound of the loops `at` does not name (0: none, "
                     "null in the file)"),
      llvm::cl::init(0)};
  ListOption<std::string> atOpt{
      *this, "at",
      llvm::cl::desc("per-loop bounds, `<head id>=<k>` each, as sea-unroll")};

  LogicalResult runWto() {
    if (out != "-" || bound || !atOpt.empty()) {
      diag::error("unroll.dump-loops-options",
                  "sea-dump-loops{format=wto}: out, bound and at belong to "
                  "format=json");
      return failure();
    }
    for (ProgramOp p : getOperation().getOps<ProgramOp>()) {
      // the loops of the CFG form, as the JSON form sees them
      if (findLoopOp(p)) {
        OwningOpRef<ProgramOp> inlined = cast<ProgramOp>(p->clone());
        if (failed(inlineLoops(*inlined)) || failed(printWto(*inlined, edges)))
          return failure();
      } else if (failed(printWto(p, edges))) {
        return failure();
      }
    }
    return success();
  }

  void runOnOperation() override {
    if (format == "wto") {
      if (failed(runWto()))
        return signalPassFailure();
      markAllAnalysesPreserved();
      return;
    }
    if (format != "json") {
      diag::error("unroll.dump-loops-options", "sea-dump-loops{format}: '" +
                                                   format.getValue() +
                                                   "' is not json or wto");
      return signalPassFailure();
    }
    if (edges) {
      diag::error("unroll.dump-loops-options",
                  "sea-dump-loops{edges}: only with format=wto");
      return signalPassFailure();
    }
    UnrollHeadBounds at;
    for (const std::string &t : atOpt)
      if (failed(parseUnrollAt(t, "sea-dump-loops{at}", at)))
        return signalPassFailure();
    json::Object programs;
    for (ProgramOp p : getOperation().getOps<ProgramOp>()) {
      if (p.getBody().empty())
        continue;
      FailureOr<json::Object> loops =
          loopsOf(p, bound ? std::optional<unsigned>(bound) : std::nullopt, at);
      if (failed(loops))
        return signalPassFailure();
      json::Object o = std::move(*loops);
      // every `at` head heads a loop of the program (as sea-unroll checks)
      llvm::StringSet<> heads;
      std::function<void(const json::Array &)> walk =
          [&](const json::Array &loops) {
            for (const json::Value &l : loops)
              if (const json::Object *lo = l.getAsObject()) {
                if (auto h = lo->getString("head"))
                  heads.insert(*h);
                if (const json::Array *k = lo->getArray("children"))
                  walk(*k);
              }
          };
      walk(*o.getArray("loops"));
      for (const auto &[id, k] : at)
        if (!heads.contains(id)) {
          std::vector<std::string> ids;
          for (const auto &h : heads)
            ids.push_back(h.getKey().str());
          llvm::sort(ids);
          std::string known;
          for (const std::string &h : ids)
            known += (known.empty() ? "" : ", ") + h;
          diag::error("unroll.unknown-head",
                      "sea-dump-loops: no loop of the program has the head "
                      "id '" +
                          id + "'; the loop heads are: " +
                          (known.empty() ? std::string("none") : known),
                      p.getLoc());
          return signalPassFailure();
        }
      programs[p.getSymName()] = std::move(o);
    }
    json::Value file = loopsFile(std::move(programs));
    if (failed(writeFileAtomic(
            out,
            [&](raw_ostream &os) {
              os << llvm::formatv("{0:2}", file) << "\n";
              return success();
            },
            "unroll.loops-out", "sea-dump-loops{out}")))
      return signalPassFailure();
    markAllAnalysesPreserved();
  }
};

} // namespace

std::unique_ptr<Pass> createDumpLoopsPass() {
  return std::make_unique<DumpLoopsPass>();
}

} // namespace sea
