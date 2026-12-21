# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Compile check of the public headers of the fuzz guidance library
# (include/sea/Interp/FuzzExecutor.h and the headers it includes;
# docs/design/FuzzGuidance.md): the properties of the interface that no
# run shows (static_asserts). Nothing runs; check-sea depends on it.
add_library(sea-fuzz-guidance-header-check OBJECT HeaderCheck.cpp)
llvm_update_compile_flags(sea-fuzz-guidance-header-check)
target_link_libraries(sea-fuzz-guidance-header-check PRIVATE SeaInterp)
