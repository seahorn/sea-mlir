# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Plain-main driver of fuzzWith (include/sea/Interp/FuzzExecutor.h) with
# test executors: an honest one that runs the interpreter behind the public
# interface, wrong ones that fuzz.executor-mismatch stops, refusing ones,
# and the null executor of the strategy ceiling on the library's internal
# entry point without replays (fuzz_detail::fuzzUnreplayed, declared only
# in the private lib/Interp/FuzzRunner.h); run by
# test/Interp/fuzz/fuzz-executor*.mlir.
add_llvm_executable(sea-fuzz-executor-test FuzzExecutorTest.cpp)
llvm_update_compile_flags(sea-fuzz-executor-test)
target_include_directories(sea-fuzz-executor-test PRIVATE
  ${PROJECT_SOURCE_DIR}/lib/Interp)
target_link_libraries(sea-fuzz-executor-test PRIVATE SeaInterp MLIRSea
  MLIRParser)
