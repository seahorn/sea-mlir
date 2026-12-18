# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Plain-main test driver of the argument counts at the solver boundary
# (sea/Expr/ExprArity.hh, no gtest); run by test/Tools/nary-marshal.test.
add_llvm_executable(sea-nary-marshal-test NaryMarshalTest.cpp)
llvm_update_compile_flags(sea-nary-marshal-test)
target_link_libraries(sea-nary-marshal-test PRIVATE SeaExpr)
