# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Plain-main driver: pointer terms and their erasure at the solver boundary
# in one term file; run by test/Expr/ptr-defs-check.test.
add_llvm_executable(sea-ptr-erase-test PtrEraseTest.cpp)
llvm_update_compile_flags(sea-ptr-erase-test)
target_link_libraries(sea-ptr-erase-test PRIVATE SeaExpr)
