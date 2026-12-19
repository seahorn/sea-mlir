# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Plain-main test driver of the Ackermann lowering of uninterpreted functions
# (include/sea/Expr/UfAckermann.hh; no gtest); run by
# test/Expr/uf-ackermann.test.
add_llvm_executable(sea-uf-ackermann-test UfAckermannTest.cpp)
llvm_update_compile_flags(sea-uf-ackermann-test)
target_link_libraries(sea-uf-ackermann-test PRIVATE SeaVC)
