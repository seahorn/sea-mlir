# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Plain-main differential test of ReachesBlock / BlockOrder / BlockOrderScope
# (include/sea/Dialect/Sea/BlockOrder.h) on random CFGs, loops included,
# and under random CFG rewrites; run by test/Dialect/Sea/block-order-random.test.
add_llvm_executable(sea-block-order-test BlockOrderTest.cpp)
llvm_update_compile_flags(sea-block-order-test)
target_link_libraries(sea-block-order-test PRIVATE MLIRSea MLIRParser)
