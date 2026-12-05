# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Plain-main test driver of the solve-eqs engine
# (include/sea/Expr/Arena/SolveEqs.hh); run by test/Expr/arena-solve-eqs.test.
add_llvm_executable(sea-arena-solveeqs-test SolveEqsTest.cpp)
llvm_update_compile_flags(sea-arena-solveeqs-test)
target_link_libraries(sea-arena-solveeqs-test PRIVATE SeaExpr)
