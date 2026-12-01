// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- Wto.cpp - weak topological order of a CFG region ---------*- C++ -*-===//
//
// Bourdoncle's recursive algorithm (FMPA 1993, figure 4: visit / component)
// run on an explicit frame stack. A visit frame turns into a component frame
// when its block is the head of a loop; a frame's return value (the visit's
// `head`) goes to the frame below it, used by a visit frame and ignored by a
// component frame. Partitions are built by prepending in the paper; here by
// appending to a list that is reversed when it is closed.
//
//===----------------------------------------------------------------------===//

#include "sea/Analysis/Wto.h"

#include "mlir/Analysis/CFGLoopInfo.h"
#include "llvm/Support/raw_ostream.h"

#include <algorithm>
#include <cassert>

using namespace mlir;

namespace sea {

Block *WtoElement::getBlock() const {
  assert(!isComponent() && "not a block element");
  return blk;
}

unsigned WtoElement::getComponent() const {
  assert(isComponent() && "not a component element");
  return comp;
}

Wto::Wto(Region &region) {
  assert(!region.empty() && "WTO of an empty region");
  constexpr unsigned kInf = ~0u;
  // dfn: 0 = not visited (or reset for a component's DFS), kInf = placed
  llvm::DenseMap<Block *, unsigned> dfn;
  SmallVector<Block *> stack; // Bourdoncle's stack of visited blocks
  unsigned num = 0;
  // partitions under construction (list 0: the top level); the component
  // frames nest, so the open lists form a stack too
  SmallVector<SmallVector<WtoElement>> lists(1);

  struct Frame {
    bool isComponent;
    Block *v;
    unsigned succ;   // next successor operand
    unsigned head;   // visit: the least dfn reached; the frame's return value
    bool loop;       // visit: v is on a cycle
    unsigned target; // the list v's element goes to
    unsigned list;   // component: its own list
  };
  SmallVector<Frame> frames;
  std::optional<unsigned> ret; // returned by the frame just popped

  auto startVisit = [&](Block *v, unsigned target) {
    stack.push_back(v);
    dfn[v] = ++num;
    frames.push_back({false, v, 0, num, false, target, 0});
  };
  startVisit(&region.front(), 0);

  while (!frames.empty()) {
    Frame &f = frames.back();
    if (!f.isComponent) {
      if (ret) {
        if (*ret <= f.head) {
          f.head = *ret;
          f.loop = true;
        }
        ret.reset();
      }
      if (f.succ < f.v->getNumSuccessors()) {
        Block *w = f.v->getSuccessor(f.succ++);
        unsigned d = dfn.lookup(w);
        if (d == 0) {
          startVisit(w, f.target); // f is invalid from here
          continue;
        }
        if (d <= f.head) {
          f.head = d;
          f.loop = true;
        }
        continue;
      }
      if (f.head != dfn[f.v]) { // v is inside a cycle whose head is below
        ret = f.head;
        frames.pop_back();
        continue;
      }
      dfn[f.v] = kInf;
      Block *el = stack.pop_back_val();
      if (!f.loop) {
        assert(el == f.v);
        lists[f.target].push_back(WtoElement::block(f.v));
        ret = f.head;
        frames.pop_back();
        continue;
      }
      while (el != f.v) {
        dfn[el] = 0;
        el = stack.pop_back_val();
      }
      // component(v): the frame keeps `head` as its return value
      f.isComponent = true;
      f.succ = 0;
      f.list = lists.size();
      lists.emplace_back();
      continue;
    }
    ret.reset(); // component() ignores what visit returns
    if (f.succ < f.v->getNumSuccessors()) {
      Block *w = f.v->getSuccessor(f.succ++);
      if (dfn.lookup(w) == 0)
        startVisit(w, f.list);
      continue;
    }
    assert(f.list + 1 == lists.size() && "component lists nest");
    unsigned id = comps.size();
    WtoComponent c;
    c.head = f.v;
    c.body.assign(lists.back().rbegin(), lists.back().rend());
    lists.pop_back();
    for (WtoElement e : c.body)
      if (e.isComponent())
        comps[e.getComponent()].parent = id;
    comps.push_back(std::move(c));
    lists[f.target].push_back(WtoElement::component(id));
    ret = f.head;
    frames.pop_back();
  }
  assert(lists.size() == 1 && stack.empty());
  top.assign(lists[0].rbegin(), lists[0].rend());

  // a component is created after the components it contains: parents have
  // larger ids
  for (unsigned id = comps.size(); id-- > 0;)
    comps[id].depth = comps[id].parent ? comps[*comps[id].parent].depth + 1 : 1;

  // the flat order and each block's innermost component (no recursion)
  struct Walk {
    ArrayRef<WtoElement> els;
    unsigned i;
    std::optional<unsigned> comp;
  };
  SmallVector<Walk> walk{{top, 0, std::nullopt}};
  auto place = [&](Block *b, std::optional<unsigned> comp, bool head) {
    BlockInfo &bi = info[b];
    bi.position = flat.size();
    bi.component = comp;
    bi.head = head;
    flat.push_back(b);
  };
  while (!walk.empty()) {
    Walk &w = walk.back();
    if (w.i == w.els.size()) {
      walk.pop_back();
      continue;
    }
    WtoElement e = w.els[w.i++];
    if (!e.isComponent()) {
      place(e.getBlock(), w.comp, false);
      continue;
    }
    unsigned id = e.getComponent();
    place(comps[id].head, id, true);
    walk.push_back({comps[id].body, 0, id}); // w is invalid from here
  }

  // reducibility: every edge enters components only at their heads. An
  // edge that enters several enters the outermost at v, which heads at most
  // the innermost one: also caught.
  for (Block *u : flat) {
    for (unsigned i = 0, n = u->getNumSuccessors(); i < n; ++i) {
      Block *v = u->getSuccessor(i);
      WtoEdge e = edge(u, v);
      if (!e.entries.empty() && head(e.entries.front()) != v) {
        irreducible = std::make_pair(u, v);
        break;
      }
    }
    if (irreducible)
      break;
  }
}

const Wto::BlockInfo &Wto::infoOf(Block *b) const {
  auto it = info.find(b);
  assert(it != info.end() && "block not reachable from the entry");
  return it->second;
}

unsigned Wto::position(Block *b) const { return infoOf(b).position; }

std::optional<unsigned> Wto::componentOf(Block *b) const {
  return infoOf(b).component;
}

std::optional<unsigned> Wto::componentHeadedBy(Block *b) const {
  const BlockInfo &bi = infoOf(b);
  return bi.head ? bi.component : std::nullopt;
}

unsigned Wto::depth(Block *b) const {
  std::optional<unsigned> c = infoOf(b).component;
  return c ? comps[*c].depth : 0;
}

bool Wto::componentContains(unsigned id, Block *b) const {
  std::optional<unsigned> c = infoOf(b).component;
  while (c && comps[*c].depth > comps[id].depth)
    c = comps[*c].parent;
  return c == id;
}

bool Wto::isFeedback(Block *u, Block *v) const {
  std::optional<unsigned> c = componentHeadedBy(v);
  return c && componentContains(*c, u);
}

WtoEdge Wto::edge(Block *u, Block *v) const {
  WtoEdge e;
  std::optional<unsigned> cu = componentOf(u), cv = componentOf(v);
  auto depthOf = [&](std::optional<unsigned> c) {
    return c ? comps[*c].depth : 0u;
  };
  while (depthOf(cu) > depthOf(cv)) {
    e.exits.push_back(*cu);
    cu = comps[*cu].parent;
  }
  while (depthOf(cv) > depthOf(cu)) {
    e.entries.push_back(*cv);
    cv = comps[*cv].parent;
  }
  while (cu != cv) {
    e.exits.push_back(*cu);
    e.entries.push_back(*cv);
    cu = comps[*cu].parent;
    cv = comps[*cv].parent;
  }
  std::reverse(e.entries.begin(), e.entries.end());
  if (cu && comps[*cu].head == v)
    e.feedback = cu;
  return e;
}

std::string Wto::str(function_ref<std::string(Block *)> name) const {
  std::string s;
  llvm::raw_string_ostream os(s);
  SmallVector<std::pair<ArrayRef<WtoElement>, unsigned>> walk{{top, 0}};
  bool first = true;
  auto sep = [&] {
    if (!first)
      os << ' ';
    first = false;
  };
  while (!walk.empty()) {
    auto &[els, i] = walk.back();
    if (i == els.size()) {
      walk.pop_back();
      if (!walk.empty())
        os << ')';
      continue;
    }
    WtoElement e = els[i++];
    sep();
    if (!e.isComponent()) {
      os << name(e.getBlock());
      continue;
    }
    const WtoComponent &c = comps[e.getComponent()];
    os << '(' << name(c.head);
    walk.push_back({c.body, 0}); // els / i are invalid from here
  }
  return s;
}

std::string checkAgainstLoopInfo(const Wto &wto, Region &region,
                                 function_ref<std::string(Block *)> name) {
  assert(!wto.isIrreducible() && "CFGLoopInfo compares on reducible CFGs");
  llvm::DominatorTreeBase<Block, false> dt;
  dt.recalculate(region);
  CFGLoopInfo li(dt);
  std::string s;
  llvm::raw_string_ostream os(s);
  for (Block *b : wto.order()) {
    if (li.isLoopHeader(b) != wto.isHead(b))
      os << name(b) << ": loop header " << li.isLoopHeader(b) << " vs head "
         << wto.isHead(b) << "; ";
    if (li.getLoopDepth(b) != wto.depth(b))
      os << name(b) << ": loop depth " << li.getLoopDepth(b) << " vs depth "
         << wto.depth(b) << "; ";
    if (CFGLoop *l = li.getLoopFor(b)) {
      std::optional<unsigned> c = wto.componentOf(b);
      if (!c || wto.head(*c) != l->getHeader())
        os << name(b) << ": innermost loop header " << name(l->getHeader())
           << " vs " << (c ? name(wto.head(*c)) : std::string("none")) << "; ";
    }
  }
  return s;
}

} // namespace sea
