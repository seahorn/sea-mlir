# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Compiles the design-sketch headers of the fuzz guidance library
# (include/sea/Interp/FuzzTrace.h, FuzzGuidance.h;
# docs/design/FuzzGuidance.md) so they keep building until they are
# implemented. Nothing runs; check-sea depends on it.
add_library(sea-fuzz-guidance-header-check OBJECT HeaderCheck.cpp)
llvm_update_compile_flags(sea-fuzz-guidance-header-check)
target_link_libraries(sea-fuzz-guidance-header-check PRIVATE SeaInterp)
