// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- FuzzTrace.cpp - what one fuzz trial did ----------------------------===//
//
// See FuzzTrace.h and docs/design/FuzzGuidance.md, section 4.
//
//===----------------------------------------------------------------------===//

#include "sea/Interp/FuzzTrace.h"

using llvm::APInt;

namespace sea {

static bool isSignedPred(ICmpPredicate p) {
  return p == ICmpPredicate::slt || p == ICmpPredicate::sle ||
         p == ICmpPredicate::sgt || p == ICmpPredicate::sge;
}

unsigned fuzzCmpBucket(ICmpPredicate p, const APInt &a, const APInt &b) {
  unsigned w = a.getBitWidth();
  if (w <= 64)
    return fuzzCmpBucket64(p, a.getZExtValue(), b.getZExtValue(), w);
  bool sgn = isSignedPred(p);
  APInt x = sgn ? a.sext(w + 1) : a.zext(w + 1);
  APInt y = sgn ? b.sext(w + 1) : b.zext(w + 1);
  APInt d = x - y;
  bool neg = d.isNegative();
  APInt m = neg ? -d : d;
  if (m.isZero())
    return 3;
  if (m.isOne())
    return neg ? 2 : 4;
  if (m.ule(16))
    return neg ? 1 : 5;
  return neg ? 0 : 6;
}

static ICmpPredicate inversePred(ICmpPredicate p) {
  switch (p) {
  case ICmpPredicate::eq:
    return ICmpPredicate::ne;
  case ICmpPredicate::ne:
    return ICmpPredicate::eq;
  case ICmpPredicate::slt:
    return ICmpPredicate::sge;
  case ICmpPredicate::sle:
    return ICmpPredicate::sgt;
  case ICmpPredicate::sgt:
    return ICmpPredicate::sle;
  case ICmpPredicate::sge:
    return ICmpPredicate::slt;
  case ICmpPredicate::ult:
    return ICmpPredicate::uge;
  case ICmpPredicate::ule:
    return ICmpPredicate::ugt;
  case ICmpPredicate::ugt:
    return ICmpPredicate::ule;
  case ICmpPredicate::uge:
    return ICmpPredicate::ult;
  }
  llvm_unreachable("unknown predicate");
}

uint64_t fuzzFlipDistance(ICmpPredicate p, const APInt &a, const APInt &b,
                          bool holds) {
  unsigned w = a.getBitWidth();
  if (w <= 64)
    return fuzzFlipDistance64(p, a.getZExtValue(), b.getZExtValue(), w, holds);
  // the branch distance of q, which does not hold: how far one operand
  // must move for it to hold
  ICmpPredicate q = holds ? inversePred(p) : p;
  if (q == ICmpPredicate::ne)
    return 1;
  if (q == ICmpPredicate::eq) {
    APInt x = a - b, y = b - a; // modulo 2^w: the short way round
    return (x.ult(y) ? x : y).getLimitedValue();
  }
  bool sgn = isSignedPred(q);
  APInt x = sgn ? a.sext(w + 2) : a.zext(w + 2);
  APInt y = sgn ? b.sext(w + 2) : b.zext(w + 2);
  APInt d = x - y, one(w + 2, 1);
  APInt r;
  switch (q) {
  case ICmpPredicate::slt:
  case ICmpPredicate::ult:
    r = d + one; // a >= b: a must drop to b - 1
    break;
  case ICmpPredicate::sle:
  case ICmpPredicate::ule:
    r = d;
    break;
  case ICmpPredicate::sgt:
  case ICmpPredicate::ugt:
    r = one - d;
    break;
  default: // sge, uge
    r = -d;
    break;
  }
  // r > 0 when q does not hold
  if (r.isNegative())
    return 0;
  return r.getLimitedValue();
}

FuzzTrace::FuzzTrace(const FuzzMap &m, bool cmps) : map_(&m), cmps_(cmps) {
  size_t edges = m.edges.size(), gates = m.gates.size(),
         ncmps = cmps ? m.cmps.size() : 0;
  edgeTo_.resize(edges);
  for (size_t i = 0; i < edges; ++i)
    edgeTo_[i] = m.edges[i].to;
  edgeSeen_.assign(edges, 0);
  edgeOrder_.assign(edges, 0);
  gateSeen_.assign(gates, 0);
  gateOrder_.assign(gates, 0);
  cmpCount_.assign(ncmps * kCmpBuckets, 0);
  cmpOrder_.assign(ncmps * kCmpBuckets, 0);
  flipDistance_.assign(ncmps, 0);
  flipSeen_.assign(ncmps, 0);
  flipOrder_.assign(ncmps, 0);
}

void FuzzTrace::reset() {
  for (uint32_t e : edgesTaken())
    edgeSeen_[e] = 0;
  for (uint32_t g : assumesPassed())
    gateSeen_[g] = 0;
  for (uint32_t slot : bucketsHit())
    cmpCount_[slot] = 0;
  for (uint32_t c : flipsRecorded())
    flipSeen_[c] = 0;
  edgesTouched_ = gatesTouched_ = cmpsTouched_ = flipsTouched_ = 0;
  pathHash_ = kFuzzPathStart;
}

} // namespace sea
