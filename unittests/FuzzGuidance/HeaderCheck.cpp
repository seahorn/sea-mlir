// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

// Compile check of the fuzz guidance design sketch (CMakeLists.txt here).

#include "sea/Interp/FuzzGuidance.h"
#include "sea/Interp/FuzzTrace.h"

#include <type_traits>

namespace {
static_assert(std::is_abstract_v<sea::FuzzExecutor>,
              "an executor implements run() and prepare()");
static_assert(!std::is_copy_constructible_v<sea::FuzzInputs>,
              "a trial's inputs are owned by the strategy");
static_assert(sea::FuzzMap::kVersion == 1, "map format version");
} // namespace
