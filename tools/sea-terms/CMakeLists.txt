# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# The term-format driver (docs/design/ArenaFormat.md, "Tools"); installed
# (tools/CMakeLists.txt; docs/Release.md, "Certified workflow").
add_llvm_executable(sea-terms sea-terms.cpp Workload.cpp ArraysStage.cpp)
llvm_update_compile_flags(sea-terms)
target_link_libraries(sea-terms PRIVATE SeaSupport SeaExpr)
