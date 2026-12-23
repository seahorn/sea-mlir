// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- FileHash.h - the hash of an input file -------------------*- C++ -*-===//
#ifndef SEA_VC_TOOL_FILEHASH_H
#define SEA_VC_TOOL_FILEHASH_H

#include "llvm/ADT/StringExtras.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/SHA256.h"

#include <string>

namespace sea {

/// The SHA-256 of a file, hex; empty if it cannot be read.
inline std::string sha256Of(llvm::StringRef path) {
  auto buf = llvm::MemoryBuffer::getFile(path);
  if (!buf)
    return "";
  auto h = llvm::SHA256::hash(llvm::arrayRefFromStringRef((*buf)->getBuffer()));
  return llvm::toHex(h, /*LowerCase=*/true);
}

} // namespace sea

#endif // SEA_VC_TOOL_FILEHASH_H
