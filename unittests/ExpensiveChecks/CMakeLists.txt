# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Plain-main test driver of the expensive checks (irFingerprint, ErasedOps;
# include/sea/Support/ExpensiveChecks.h); run by
# test/Support/expensive-checks.test through lit.
add_llvm_executable(sea-expensive-checks-test ExpensiveChecksTest.cpp)
llvm_update_compile_flags(sea-expensive-checks-test)
target_link_libraries(sea-expensive-checks-test PRIVATE MLIRSea MLIRParser)
