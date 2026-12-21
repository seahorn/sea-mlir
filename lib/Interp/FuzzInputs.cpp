// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- FuzzInputs.cpp - the input values of one fuzz trial ----------------===//
//
// FuzzInputs (include/sea/Interp/FuzzInputs.h), its strategy side and the
// interpreter's NondetSource wrapper (FuzzInputsImpl.h;
// docs/design/FuzzGuidance.md, section 5). Contract: a key has one value
// per trial, the first answer; a key without one gets the seed's text,
// else a value of the strategy's callback, at its first read; nothing
// here draws random numbers.
//
//===----------------------------------------------------------------------===//

#include "FuzzInputsImpl.h"

#include "sea/Dialect/Sea/FpOps.h"
#include "sea/Dialect/Sea/SeaOps.h"

#include "llvm/ADT/StringExtras.h"

using namespace mlir;
using llvm::APInt;
using llvm::StringRef;

namespace sea {

using fuzz_detail::Entry;
using fuzz_detail::Key;

std::string Key::text() const {
  if (!fn.empty())
    return "fn." + fn + "@" + cell;
  std::string s = cell.empty() ? "site " : "cell " + cell + " of memory site ";
  s += std::to_string(site);
  if (!ctx.empty() && ctx != "[]")
    s += " ctx " + ctx;
  return s;
}

//===----------------------------------------------------------------------===//
// FuzzInputs
//===----------------------------------------------------------------------===//

FuzzInputs::FuzzInputs(std::unique_ptr<Impl> impl) : impl(std::move(impl)) {}
FuzzInputs::~FuzzInputs() = default;

FailureOr<APInt> FuzzInputs::value(uint64_t site, SiteCtx ctx, unsigned width,
                                   std::string &error) {
  return impl->lookup(Impl::valueKey(site, ctx), width, error);
}

FailureOr<APInt> FuzzInputs::cell(uint64_t site, SiteCtx ctx, StringRef object,
                                  const APInt &addr, unsigned cellWidth,
                                  std::string &error) {
  return impl->lookup(Impl::cellKey(site, ctx, object, addr), cellWidth, error);
}

FailureOr<APInt> FuzzInputs::fnValue(StringRef fn, llvm::ArrayRef<APInt> args,
                                     unsigned width, std::string &error) {
  return impl->lookup(Impl::fnKey(fn, args), width, error);
}

//===----------------------------------------------------------------------===//
// The strategy's side
//===----------------------------------------------------------------------===//

FuzzInputs FuzzInputs::Impl::make(Fresh fresh) {
  return FuzzInputs(std::make_unique<Impl>(std::move(fresh)));
}

Key FuzzInputs::Impl::valueKey(uint64_t site, SiteCtx ctx) {
  return {site, ctxText(ctx), ""};
}

Key FuzzInputs::Impl::cellKey(uint64_t site, SiteCtx ctx, StringRef object,
                              const APInt &addr) {
  std::string k = llvm::toString(addr, 10, /*Signed=*/false);
  if (!object.empty())
    k = (object + "+" + k).str();
  return {site, ctxText(ctx), std::move(k)};
}

Key FuzzInputs::Impl::fnKey(StringRef fn, llvm::ArrayRef<APInt> args) {
  return {0, "", ufArgsKey(args), fn.str()};
}

void FuzzInputs::Impl::reset(Entry preset,
                             const std::map<Key, std::string> *seedText) {
  values = std::move(preset);
  used.clear();
  text = seedText;
  badSeed = false;
  badSeedError.clear();
  lastFresh = false;
}

/// The entry of `key` in `m`, else, in a non-empty context, the entry of
/// the key without one (a value given for every context).
template <typename M>
static typename M::const_iterator findKey(const M &m, const Key &key) {
  auto it = m.find(key);
  if (it == m.end() && !key.ctx.empty())
    it = m.find(Key{key.site, "", key.cell, key.fn});
  return it;
}

FailureOr<APInt> FuzzInputs::Impl::lookup(const Key &key, unsigned width,
                                          std::string &error) {
  lastFresh = false;
  if (auto it = findKey(values, key); it != values.end()) {
    // a value of another width (the same key read at another width; a
    // site has one width, so not expected): a fresh value then. A replay
    // that differs is caught by sea-run's check (fuzz.replay-mismatch).
    if (it->second.getBitWidth() == width) {
      used[key] = it->second;
      return it->second;
    }
  }
  APInt v;
  auto it =
      text ? findKey(*text, key) : std::map<Key, std::string>::const_iterator();
  if (text && it != text->end()) {
    FailureOr<APInt> p = parseBitVector(it->second, width);
    if (failed(p)) {
      error = "corpus value '" + it->second + "' for " + key.text() +
              " is not an i" + std::to_string(width) + " value";
      if (!badSeed) // the first: the run stopped there
        badSeedError = error;
      badSeed = true;
      return failure();
    }
    v = *p;
  } else {
    std::optional<APInt> f = fresh(key, width, values);
    if (!f) {
      error = std::string("no input for ") +
              (key.cell.empty() ? "nondet " : "") + key.text();
      return failure();
    }
    v = *f;
    lastFresh = true;
  }
  values[key] = v;
  used[key] = v;
  return v;
}

std::optional<APInt> FuzzInputs::Impl::peek(const Key &key,
                                            unsigned width) const {
  auto it = findKey(values, key);
  if (it == values.end() || it->second.getBitWidth() != width)
    return std::nullopt;
  return it->second;
}

void FuzzInputs::Impl::replace(const Key &key, const APInt &v) {
  values[key] = v;
  used[key] = v;
}

//===----------------------------------------------------------------------===//
// The interpreter's wrapper
//===----------------------------------------------------------------------===//

FailureOr<APInt> FuzzNondetSource::get(NondetOp op, SiteCtx ctx,
                                       std::string &origin,
                                       std::string &error) {
  FailureOr<APInt> v = inputs.value(
      op.getSite(), ctx, op.getType().getIntOrFloatBitWidth(), error);
  setOrigin(origin);
  return v;
}

FailureOr<APInt> FuzzNondetSource::get(StructNondetOp op, SiteCtx ctx,
                                       std::string &origin,
                                       std::string &error) {
  FailureOr<APInt> v =
      inputs.value(op.getSite(), ctx, op.getBitsWidth(), error);
  setOrigin(origin);
  return v;
}

FailureOr<APInt> FuzzNondetSource::getCell(Operation *siteOp, SiteCtx ctx,
                                           const APInt &addr, StringRef object,
                                           unsigned cellWidth,
                                           std::string &origin,
                                           std::string &error) {
  FailureOr<APInt> v =
      inputs.cell(memSiteOf(siteOp), ctx, object, addr, cellWidth, error);
  setOrigin(origin);
  return v;
}

std::optional<APInt> FuzzNondetSource::peekCell(Operation *siteOp, SiteCtx ctx,
                                                const APInt &addr,
                                                StringRef object,
                                                unsigned cellWidth,
                                                std::string &origin) {
  std::optional<APInt> v = impl().peek(
      FuzzInputs::Impl::cellKey(memSiteOf(siteOp), ctx, object, addr),
      cellWidth);
  if (v)
    origin = givenOrigin;
  return v;
}

FailureOr<std::optional<APInt>>
FuzzNondetSource::ufValue(Operation *op, llvm::ArrayRef<APInt> args,
                          std::string &origin, std::string &error) {
  if (isFpMathUf(op) && fpUlpOf(op) && args.size() == 1) {
    std::string fn = ufNameOf(op);
    FailureOr<APInt> v = inputs.fnValue(
        fn, args, op->getResult(0).getType().getIntOrFloatBitWidth(), error);
    setOrigin(origin);
    if (failed(v))
      return failure();
    FpBoundCheck c = checkFpBound(op, args[0], *v);
    APInt y = c.within ? *v
                       : fpMathDrawWithin(op, args[0],
                                          v->zextOrTrunc(64).getZExtValue());
    impl().replace(FuzzInputs::Impl::fnKey(fn, args), y);
    // a value other than the reference: the run depends on the table
    ufTaken = ufTaken || y != c.ref;
    return std::optional<APInt>(y);
  }
  if (!ufCallee(op))
    return std::optional<APInt>();
  FailureOr<APInt> v =
      inputs.fnValue(ufNameOf(op), args,
                     op->getResult(0).getType().getIntOrFloatBitWidth(), error);
  setOrigin(origin);
  if (failed(v))
    return failure();
  ufTaken = true;
  return std::optional<APInt>(*v);
}

} // namespace sea
