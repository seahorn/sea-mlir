// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- OptionTokens.h - sea-vc's options as tokens, for its jobs -*- C++
//-*-===//
//
// The jobs sea-vc runs as processes of their own (--check-inb's parts,
// CheckInbJob.h; --unroll-check-cuts's cut query, CutCheck.h) get the
// command line's options. Both walk the expanded command line (config and
// response files read) the same way: each option one `--name[=value]`
// token, a value given as the next argument joined to it, the input file
// and everything after `--` skipped.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_OPTIONTOKENS_H
#define SEA_VC_TOOL_OPTIONTOKENS_H

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/CommandLine.h"

#include <string>

namespace sea {

/// Calls `fn(name, hasValue, value)` for each option of `args` (argv
/// without argv[0]), in order; returns false as soon as `fn` does.
inline bool forEachOption(
    llvm::ArrayRef<const char *> args,
    llvm::function_ref<bool(llvm::StringRef, bool, const std::string &)> fn) {
  auto &registered = llvm::cl::getRegisteredOptions();
  bool positional = false;
  for (size_t i = 0; i < args.size(); ++i) {
    llvm::StringRef a(args[i]);
    if (positional || !a.starts_with("-") || a == "-")
      continue; // the input file (or standard input)
    if (a == "--") {
      positional = true;
      continue;
    }
    auto [name, value] = a.ltrim('-').split('=');
    bool hasValue = a.contains('=');
    std::string v = value.str();
    auto it = registered.find(name);
    if (!hasValue && it != registered.end() &&
        it->second->getValueExpectedFlag() == llvm::cl::ValueRequired &&
        i + 1 < args.size()) {
      v = args[++i];
      hasValue = true;
    }
    if (!fn(name, hasValue, v))
      return false;
  }
  return true;
}

/// The token of an option: `--name=value`, or `--name`.
inline std::string optionToken(llvm::StringRef name, bool hasValue,
                               const std::string &value) {
  return hasValue ? "--" + name.str() + "=" + value : "--" + name.str();
}

} // namespace sea

#endif // SEA_VC_TOOL_OPTIONTOKENS_H
