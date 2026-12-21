# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Plain-main test of the fuzz trace (include/sea/Interp/FuzzTrace.h): its
# bucket and flip-distance functions against the fuzzer's before the
# trace, and the interpreter's trace against its hooks on random runs; run
# by test/Interp/fuzz/fuzz-trace.mlir.
add_llvm_executable(sea-fuzz-trace-test FuzzTraceTest.cpp)
llvm_update_compile_flags(sea-fuzz-trace-test)
target_link_libraries(sea-fuzz-trace-test PRIVATE SeaInterp MLIRSea MLIRParser)
