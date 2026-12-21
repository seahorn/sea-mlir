# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Compiles the design-sketch headers of the fuzz guidance library
# (sketch/sea/Interp/FuzzTrace.h, FuzzGuidance.h;
# docs/design/FuzzGuidance.md) so they keep building until they are
# implemented. Each part stays out of include/, which the developer package
# installs, until the step of the design's refactor plan that implements it
# (the program map is include/sea/Interp/FuzzMap.h since step 1, the
# inputs include/sea/Interp/FuzzInputs.h since step 2). Nothing runs;
# check-sea depends on it.
add_library(sea-fuzz-guidance-header-check OBJECT HeaderCheck.cpp)
llvm_update_compile_flags(sea-fuzz-guidance-header-check)
target_include_directories(sea-fuzz-guidance-header-check BEFORE PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/sketch)
target_link_libraries(sea-fuzz-guidance-header-check PRIVATE SeaInterp)
