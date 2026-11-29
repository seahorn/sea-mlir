# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# A measurement utility (docs/design/Arena.md), built but not installed.
add_llvm_executable(sea-rewrite-bench sea-rewrite-bench.cpp)
llvm_update_compile_flags(sea-rewrite-bench)
target_link_libraries(sea-rewrite-bench PRIVATE SeaSupport SeaExpr)
