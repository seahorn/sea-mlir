// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

// Compile check of the public headers of the fuzz guidance library
// (CMakeLists.txt here).

#include "sea/Interp/FuzzExecutor.h"

#include <memory>
#include <type_traits>

namespace {
static_assert(std::is_abstract_v<sea::FuzzExecutor>,
              "an executor implements run() and prepare()");
static_assert(!std::is_copy_constructible_v<sea::FuzzInputs>,
              "a trial's inputs are owned by the strategy");
static_assert(!std::is_default_constructible_v<sea::FuzzInputs> &&
                  !std::is_constructible_v<
                      sea::FuzzInputs, std::unique_ptr<sea::FuzzInputs::Impl>>,
              "only the library creates a trial's inputs");

// No public mark makes a trial a reference run (docs/design/
// FuzzGuidance.md, "Replays"): fuzzWith replays every executor's trials.
template <typename T, typename = void>
struct HasReference : std::false_type {};
template <typename T>
struct HasReference<T, std::void_t<decltype(&T::reference)>> : std::true_type {
};
static_assert(!HasReference<sea::FuzzTrialEnd>::value,
              "FuzzTrialEnd carries no reference-run mark");
static_assert(!HasReference<sea::FuzzExecutor>::value,
              "an executor declares no reference runs");
static_assert(!HasReference<sea::FuzzSemantics>::value &&
                  !HasReference<sea::FuzzOptions>::value,
              "no option turns the replays off");
} // namespace
