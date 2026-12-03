# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Plain-main test of sea::extendSiteContexts (include/sea/Transforms/Unroll.h):
# the context of a copy reaches the sites of nested regions by extension;
# run by test/Transforms/unroll-nested-ctx.test through lit.
add_llvm_executable(sea-unroll-ctx-test UnrollCtxTest.cpp)
llvm_update_compile_flags(sea-unroll-ctx-test)
target_link_libraries(sea-unroll-ctx-test PRIVATE SeaTransforms MLIRSea MLIRParser)
