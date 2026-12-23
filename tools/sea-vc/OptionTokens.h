// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- OptionTokens.h - sea-vc's options as tokens for jobs -*- C++ -*-===//
//
// The jobs sea-vc runs as processes of their own (--check-inb's parts,
// CheckInbJob.h; --unroll-check-cuts's cut query, CutCheck.h) get the
// command line's options. Both walk the expanded command line (config and
// response files read) the same way: each option one `--name[=value]`
// token, a value given as the next argument joined to it, the input file
// and everything after `--` skipped.
//
// configLine writes a token as a line of a config file, which --config reads
// back as the same token: the job's parts.cfg, --show-config, --config-out.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_OPTIONTOKENS_H
#define SEA_VC_TOOL_OPTIONTOKENS_H

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/CommandLine.h"

#include <optional>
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

/// \p token (`--name[=value]`) as a line of a config file, without the
/// newline: quoted if it has blanks, quotes, `#` or a backslash. None if the
/// reader (cl::tokenizeConfigFile, cl::ExpansionContext) has no form for it:
/// a newline ends a quoted token too, and `<CFGDIR>` is always replaced.
inline std::optional<std::string> configLine(llvm::StringRef token) {
  if (token.contains('\n') || token.contains("<CFGDIR>"))
    return std::nullopt;
  if (token.find_first_of(" \t\r\"'#\\") == llvm::StringRef::npos)
    return token.str();
  std::string line = "\"";
  for (char ch : token) {
    if (ch == '"' || ch == '\\')
      line += '\\';
    line += ch;
  }
  return line + '"';
}

} // namespace sea

#endif // SEA_VC_TOOL_OPTIONTOKENS_H
