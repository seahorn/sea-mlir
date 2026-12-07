# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Plain-main test driver of the DAG-aware policy
# (include/sea/Expr/Arena/DagScheduler.hh); run by test/Expr/arena-dag.test.
add_llvm_executable(sea-arena-dag-test DagTest.cpp)
llvm_update_compile_flags(sea-arena-dag-test)
target_link_libraries(sea-arena-dag-test PRIVATE SeaExpr)
