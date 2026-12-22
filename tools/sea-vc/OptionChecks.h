// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- OptionChecks.h - conditions between sea-vc's options -----*- C++ -*-===//
//
// The forms of condition the check() methods of the options structs
// (AckOptions.h, NarrowOptions.h) are written with.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_OPTIONCHECKS_H
#define SEA_VC_TOOL_OPTIONCHECKS_H

#include "llvm/ADT/StringRef.h"
#include "llvm/ADT/Twine.h"
#include "llvm/Support/CommandLine.h"

#include <optional>
#include <string>

namespace sea::vcrun {

/// The condition "\p option needs \p other": the error when it is violated,
/// which names both by their flags. \p why: the note in parentheses, if any.
inline std::optional<std::string> needs(const llvm::cl::opt<bool> &option,
                                        const llvm::cl::opt<bool> &other,
                                        llvm::StringRef why = "") {
  if (!option || other)
    return std::nullopt;
  std::string error = ("--" + option.ArgStr + " needs --" + other.ArgStr).str();
  if (!why.empty())
    error += (" (" + why + ")").str();
  return error;
}

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_OPTIONCHECKS_H
