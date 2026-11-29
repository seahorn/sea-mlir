// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- SmallStack.h - run a test case on a small fixed stack --------------===//
//
// A walk over Expr whose recursion depth grows with the term (an ite chain, a
// store chain, a sum) overflows the stack on deep VC terms. Deep test cases run
// on a thread with a small fixed stack, so such a walk fails the test on every
// platform and build, not only under a sanitizer or a smaller `ulimit -s`.
//
//===----------------------------------------------------------------------===//

#pragma once

#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/Support/thread.h"

#include <optional>

namespace sea::test {

/// The stack of runOnSmallStack: 512 KiB, the default of a secondary thread
/// on macOS; a fixed size, independent of the depth of the terms.
constexpr unsigned kSmallStack = 512 * 1024;

/// Runs \p fn on a thread with a kSmallStack stack and waits for it.
inline void runOnSmallStack(llvm::function_ref<void()> fn) {
  llvm::thread t(std::optional<unsigned>(kSmallStack), [fn] { fn(); });
  t.join();
}

} // namespace sea::test
