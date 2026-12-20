# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Plain-main test of the fuzz program map (include/sea/Interp/FuzzMap.h):
# prints the map of each program of a file and checks it against runs of
# the interpreter; run by test/Interp/fuzz/fuzz-map.mlir.
add_llvm_executable(sea-fuzz-map-test FuzzMapTest.cpp)
llvm_update_compile_flags(sea-fuzz-map-test)
target_link_libraries(sea-fuzz-map-test PRIVATE SeaInterp MLIRSea MLIRParser)
