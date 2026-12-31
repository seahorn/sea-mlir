# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Plain-main test driver of the divisions given to z3's bit-blaster
# (SolverConfig::z3DivRemI, no gtest); run by test/Expr/z3-divrem.test.
add_llvm_executable(sea-z3-divrem-test Z3DivRemTest.cpp)
llvm_update_compile_flags(sea-z3-divrem-test)
target_link_libraries(sea-z3-divrem-test PRIVATE SeaExpr)
