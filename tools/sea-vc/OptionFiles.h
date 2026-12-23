// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- OptionFiles.h - the options that name files --------------*- C++ -*-===//
//
// Two cl modifiers, given where an option is declared (as sea::helpMain is):
//
//   readsFile   the value names a file the run reads
//   writesFile  the value names a file or directory the run writes, or the
//               option only says what goes into such a file
//
// The replay record (ConfigRecord.h) hashes the first and leaves the second
// out of the replay.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_OPTIONFILES_H
#define SEA_VC_TOOL_OPTIONFILES_H

#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/Support/CommandLine.h"

namespace sea::vcrun {

template <bool Writes>
struct OptionFile {
  void apply(llvm::cl::Option &o) const { marked().insert(&o); }
  /// \p o was declared with the modifier.
  bool on(const llvm::cl::Option &o) const { return marked().contains(&o); }

private:
  static llvm::SmallPtrSet<const llvm::cl::Option *, 32> &marked() {
    static llvm::SmallPtrSet<const llvm::cl::Option *, 32> set;
    return set;
  }
};

inline constexpr OptionFile<false> readsFile{};
inline constexpr OptionFile<true> writesFile{};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_OPTIONFILES_H
