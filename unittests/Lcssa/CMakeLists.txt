# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Plain-main test of sea-lcssa (include/sea/Transforms/Lcssa.h) on random
# CFGs with values: loop-closed form, verified, same runs, deterministic;
# run by test/Transforms/lcssa-random.test through lit.
add_llvm_executable(sea-lcssa-test LcssaTest.cpp)
llvm_update_compile_flags(sea-lcssa-test)
target_link_libraries(sea-lcssa-test PRIVATE SeaTransforms SeaAnalysis SeaInterp MLIRSea MLIRParser)
