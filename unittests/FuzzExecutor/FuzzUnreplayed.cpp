// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

// The fuzzer's runner (lib/Interp/Fuzz.cpp) with the test-only entry
// point fuzzUnreplayed (lib/Interp/FuzzRunner.h): the strategies on an
// executor without replays, for the ceiling measurement of
// sea-fuzz-executor-test only. This copy defines every symbol of the
// library's Fuzz.cpp object, so the linker takes this one and does not
// load the library's (two copies would be a duplicate-symbol error). The
// installed library has no symbol that runs an executor's trials without
// replays.

// SEA_FUZZ_UNREPLAYED is defined for the whole target (CMakeLists.txt).
#ifndef SEA_FUZZ_UNREPLAYED
#error "FuzzUnreplayed.cpp needs SEA_FUZZ_UNREPLAYED"
#endif
#include "Fuzz.cpp"
