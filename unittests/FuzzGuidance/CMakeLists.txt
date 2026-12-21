# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Compiles the design-sketch header of the fuzz guidance library
# (sketch/sea/Interp/FuzzExecutor.h: the executor interface and fuzzWith;
# docs/design/FuzzGuidance.md) so it keeps building until it is
# implemented. It stays out of include/, which the developer package
# installs, until step 4 of the design's refactor plan implements it (the
# program map, the inputs, the trace and the guidance are in
# include/sea/Interp/ since steps 1 to 3). Nothing runs; check-sea depends
# on it.
add_library(sea-fuzz-guidance-header-check OBJECT HeaderCheck.cpp)
llvm_update_compile_flags(sea-fuzz-guidance-header-check)
target_include_directories(sea-fuzz-guidance-header-check BEFORE PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/sketch)
target_link_libraries(sea-fuzz-guidance-header-check PRIVATE SeaInterp)
