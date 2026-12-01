# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Plain-main test of the weak topological order (include/sea/Analysis/Wto.h)
# on random CFGs, against dominance and CFGLoopInfo; run by
# test/Transforms/wto-random.test through lit.
add_llvm_executable(sea-wto-test WtoTest.cpp)
llvm_update_compile_flags(sea-wto-test)
target_link_libraries(sea-wto-test PRIVATE SeaAnalysis MLIRSea MLIRParser)
