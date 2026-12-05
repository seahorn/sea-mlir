# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# The term-format driver (docs/design/ArenaFormat.md, "Tools"), built but not
# installed.
add_llvm_executable(sea-terms sea-terms.cpp Workload.cpp)
llvm_update_compile_flags(sea-terms)
target_link_libraries(sea-terms PRIVATE SeaSupport SeaExpr)
