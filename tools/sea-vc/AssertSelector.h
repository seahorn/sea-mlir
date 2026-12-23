// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- AssertSelector.h - sea-vc's selectors of asserts ---------*- C++ -*-===//
//
// The value of --split-asserts-only and --reach-only: its fields and its
// parser. What a selector matches is in CheckInbJob.h.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_ASSERTSELECTOR_H
#define SEA_VC_TOOL_ASSERTSELECTOR_H

#include "sea/Dialect/Sea/SeaOps.h"

#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringRef.h"

#include <cstdint>
#include <optional>
#include <string>

namespace sea::checkinb {

/// --split-asserts-only: which one assert to check, in the words of its
/// `split-asserts.part` line. Fields separated by blanks, each
/// `<key>=<value>` with key `name`, `at`, `inlined-at`, `conjunct` (the
/// line's fields, compared as text), `ctx` (the unroll context, `[3,0]`,
/// compared as a context) or `part` (the number after
/// `split-asserts.part:`); a lone word without `=` is a name. An assert
/// matches when every given field equals its own (an absent field of the
/// assert, as `name` of an unnamed one or `ctx` of one not in an unrolled
/// copy, matches nothing).
///
/// sea-vc --reach-only: the same syntax selects reach targets, in the words
/// of their `reach:` line: `name`, `at`, `inlined-at` (of `at=`), `site`
/// (the reach site) and `id` (SelectorKeys::Reach).
struct AssertSelector {
  /// the option's value, as given
  std::string text;
  std::optional<std::string> at, inlinedAt, name, conjunct, id;
  /// ctx=, in ctxText's form (parsed and printed again)
  std::optional<std::string> ctx;
  std::optional<unsigned> part;
  std::optional<int64_t> site;
};

/// The keys a selector may have: --split-asserts-only's (name, at,
/// inlined-at, conjunct, ctx, part) or --reach-only's (name, at, inlined-at,
/// site, id).
enum class SelectorKeys { SplitAsserts, Reach };

/// Parses \p s into \p sel; false with \p error on an empty selector, an
/// unknown key, an empty value, a key given twice, a part / site that is
/// no number or a ctx that is no non-empty context.
inline bool
parseAssertSelector(llvm::StringRef s, AssertSelector &sel, std::string &error,
                    SelectorKeys keys = SelectorKeys::SplitAsserts) {
  const bool reach = keys == SelectorKeys::Reach;
  sel = AssertSelector();
  sel.text = s.str();
  llvm::SmallVector<llvm::StringRef> words;
  s.split(words, ' ', -1, /*KeepEmpty=*/false);
  if (words.empty()) {
    error = "an empty selector";
    return false;
  }
  for (llvm::StringRef w : words) {
    w = w.trim();
    if (w.empty())
      continue;
    auto [key, value] = w.split('=');
    if (!w.contains('=')) {
      value = key;
      key = "name";
    }
    if (value.empty()) {
      error = "'" + w.str() + "' has no value";
      return false;
    }
    std::optional<std::string> *field = key == "name"         ? &sel.name
                                        : key == "at"         ? &sel.at
                                        : key == "inlined-at" ? &sel.inlinedAt
                                        : key == "conjunct" && !reach
                                            ? &sel.conjunct
                                        : key == "id" && reach ? &sel.id
                                                               : nullptr;
    if (key == "site" && reach) {
      int64_t n;
      if (value.getAsInteger(10, n) || n < 0) {
        error = "site=" + value.str() + " is no reach site";
        return false;
      }
      if (sel.site) {
        error = "site= given twice";
        return false;
      }
      sel.site = n;
      continue;
    }
    if (key == "ctx" && !reach) {
      llvm::SmallVector<int64_t, 4> es;
      if (mlir::failed(parseCtxText(value, es)) || es.empty()) {
        error = "ctx=" + value.str() +
                " is no unroll context (`[i,j,...]`, as on the "
                "`split-asserts.part` line; an assert outside every "
                "unrolled copy has no ctx=)";
        return false;
      }
      if (sel.ctx) {
        error = "ctx= given twice";
        return false;
      }
      sel.ctx = ctxText(es);
      continue;
    }
    if (key == "part" && !reach) {
      unsigned n;
      if (value.getAsInteger(10, n)) {
        error = "part=" + value.str() + " is no part number";
        return false;
      }
      if (sel.part) {
        error = "part= given twice";
        return false;
      }
      sel.part = n;
      continue;
    }
    if (!field) {
      error = "unknown field '" + key.str() + "' (the fields are " +
              (reach ? "name=, at=, inlined-at=, site=, id="
                     : "name=, at=, inlined-at=, conjunct=, ctx=, part=") +
              "; a lone word is a name)";
      return false;
    }
    if (*field) {
      error = key.str() + "= given twice";
      return false;
    }
    *field = value.str();
  }
  return true;
}

} // namespace sea::checkinb

#endif // SEA_VC_TOOL_ASSERTSELECTOR_H
