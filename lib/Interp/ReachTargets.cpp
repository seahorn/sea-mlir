// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- ReachTargets.cpp - the reach targets of a program --------*- C++ -*-===//

#include "sea/Interp/ReachTargets.h"

#include "sea/Interp/Interpreter.h"

#include "mlir/IR/Matchers.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/Support/Path.h"

using namespace mlir;

namespace sea {

namespace {
/// `f.c:3:5@g.c:9:2`: the position, then the call sites; empty without a
/// file position.
std::string positionId(Location loc) {
  SourcePositions p = positionsOf(loc);
  std::string id;
  for (auto [i, f] : llvm::enumerate(p)) {
    id += i ? "@" : "";
    // a position in the .mlir file itself (an op the exporter left without
    // a source position): its file by basename, so that copies of one
    // program in other directories give the same ids
    StringRef file = f.getFilename().getValue();
    if (file.ends_with(".mlir"))
      id += (llvm::sys::path::filename(file) + ":" + Twine(f.getLine()) + ":" +
             Twine(f.getColumn()))
                .str();
    else
      id += fileLocText(f);
  }
  return id;
}
} // namespace

std::string ReachKinds::text() const {
  std::string t;
  auto add = [&](bool on, const char *name) {
    if (on)
      t += (t.empty() ? "" : ",") + std::string(name);
  };
  add(checks, "checks");
  add(blocks, "blocks");
  add(failures, "failures");
  add(covers, "covers");
  return t.empty() ? "off" : t;
}

bool parseReachKinds(StringRef text, ReachKinds &kinds, std::string &error) {
  SmallVector<StringRef> items;
  text.split(items, ',');
  for (StringRef item : items) {
    item = item.trim();
    if (item == "checks")
      kinds.checks = true;
    else if (item == "blocks")
      kinds.blocks = true;
    else if (item == "failures")
      kinds.failures = true;
    else if (item == "covers")
      kinds.covers = true;
    else if (item == "all")
      kinds = ReachKinds::all();
    else {
      error = item.empty() ? "an empty kind in '" + text.str() + "'"
                           : "unknown kind '" + item.str() +
                                 "' (the kinds are checks, blocks, failures, "
                                 "covers, all)";
      return false;
    }
  }
  return true;
}

bool isCoverMarker(Operation *op) {
  auto p = dyn_cast<PrintOp>(op);
  return p && isReachSiteMarker(op) && p.getTag() == kCoverMarker;
}

bool isReachedTarget(Operation &op,
                     function_ref<std::optional<APInt>(Value)> value) {
  auto c = dyn_cast<CoverOp>(op);
  if (!c)
    return true;
  std::optional<APInt> v = value(c.getCond());
  return v && !v->isZero();
}

std::vector<ReachTarget> collectReachTargets(ProgramOp program,
                                             const ReachKinds &kinds) {
  std::vector<ReachTarget> targets;
  auto add = [&](Operation *op, StringRef name, Location loc, std::string id) {
    targets.push_back({std::move(id), name.str(), op, loc});
  };
  // the kind of a check site, if `kinds` selects it
  auto selected = [&](Operation &op) {
    if (isa<CoverOp>(op) || isCoverMarker(&op))
      return kinds.covers;
    if (auto p = dyn_cast<PrintOp>(op);
        p && isReachSiteMarker(&op) && p.getTag() == kAssertFailMarker)
      return kinds.failures;
    return kinds.checks && (isa<AssumeOp, AssertOp, UnreachableOp>(op) ||
                            isReachSiteMarker(&op));
  };
  for (Block &b : program.getBody()) {
    if (kinds.blocks) {
      // a cover is not the top of its block: a run reaches the block
      // whatever the cover's condition (sea-vc splits covers off before it
      // lists blocks, so its blocks never start with one)
      Operation *named = nullptr, *top = nullptr;
      for (Operation &op : b) {
        if (isa<CoverOp>(op))
          continue;
        if (!top)
          top = &op;
        if (!positionsOf(op.getLoc()).empty()) {
          named = &op;
          break;
        }
      }
      add(top, "block", named ? named->getLoc() : top->getLoc(),
          named ? positionId(named->getLoc()) : "");
    }
    int64_t prevCheck = -1;
    for (Operation &op : b)
      if (selected(op)) {
        const bool cover = isa<CoverOp>(op) || isCoverMarker(&op);
        add(&op, cover ? StringRef(kCoverMarker) : op.getName().getStringRef(),
            op.getLoc(), positionId(op.getLoc()));
        ReachTarget &t = targets.back();
        if (auto a = op.getAttrOfType<IntegerAttr>(kReachSiteAttr))
          t.site = a.getInt();
        if (isa<AssumeOp, AssertOp>(op))
          t.trueCheck = matchPattern(op.getOperand(0), m_One());
        else if (op.hasAttr(kReachCondTrueAttr))
          t.trueCheck = true; // the marker of a check of true
        if (auto p = dyn_cast<PrintOp>(op); p && !cover)
          t.of = p.getTag().str();
        // the check target before it in this block: T's next target (not
        // a cover, which is reached only with its condition 1)
        if (cover)
          continue;
        if (prevCheck >= 0)
          targets[prevCheck].nextSite = t.site;
        prevCheck = int64_t(targets.size()) - 1;
      }
  }
  // R_T's own target: the id it stands for, taken by no other
  llvm::StringSet<> taken;
  std::vector<bool> fixed(targets.size(), false);
  for (auto [i, t] : llvm::enumerate(targets))
    if (auto id = t.op->getAttrOfType<StringAttr>(kReachTargetAttr)) {
      t.id = id.str();
      taken.insert(t.id);
      fixed[i] = true;
    }
  // the failure of an assert (kAssertFailMarker): the id of the check of
  // its site plus `.fail`, numbered with no other target
  std::vector<bool> fail(targets.size(), false);
  for (auto [i, t] : llvm::enumerate(targets))
    if (auto p = dyn_cast<PrintOp>(t.op); p && !fixed[i] &&
                                          t.opName != "block" &&
                                          p.getTag() == kAssertFailMarker)
      fail[i] = fixed[i] = true;
  // unlocated: by order; a repeated id: #<n> from the second on
  unsigned unlocated = 0;
  llvm::StringMap<unsigned> seen;
  for (auto [i, t] : llvm::enumerate(targets)) {
    if (fixed[i])
      continue;
    std::string base = t.id;
    do {
      if (base.empty()) {
        t.id = "unlocated#" + std::to_string(unlocated++);
        continue;
      }
      unsigned n = ++seen[base];
      t.id = n > 1 ? base + "#" + std::to_string(n) : base;
    } while (taken.contains(t.id));
  }
  llvm::DenseMap<int64_t, std::string> siteId;
  for (auto [i, t] : llvm::enumerate(targets))
    if (!fail[i] && t.site >= 0)
      siteId.try_emplace(t.site, t.id);
  for (auto [i, t] : llvm::enumerate(targets))
    if (fail[i]) {
      auto it = siteId.find(t.site);
      std::string base = it != siteId.end() ? it->second : t.id;
      t.id = (base.empty() ? "unlocated" : base) + ".fail";
    }
  return targets;
}

std::vector<Operation *> reachTargetOps(llvm::ArrayRef<ReachTarget> targets) {
  std::vector<Operation *> ops;
  for (const ReachTarget &t : targets)
    ops.push_back(t.op);
  return ops;
}

} // namespace sea
