# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Plain-main differential test of macro calls (docs/design/PureFunctions.md):
# the interpreter on random programs with sea.call vs on sea-inline-calls of
# them; run by test/Transforms/inline-calls-random.test.
add_llvm_executable(sea-inline-calls-test InlineCallsTest.cpp)
llvm_update_compile_flags(sea-inline-calls-test)
target_link_libraries(sea-inline-calls-test PRIVATE SeaTransforms SeaInterp MLIRSea MLIRParser)
