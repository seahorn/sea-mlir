# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Plain-main test driver of the arena (include/sea/Expr/Arena/); run by
# test/Expr/arena.test through lit (normal mode and crash modes).
add_llvm_executable(sea-arena-test ArenaTest.cpp)
llvm_update_compile_flags(sea-arena-test)
target_link_libraries(sea-arena-test PRIVATE SeaExpr)
