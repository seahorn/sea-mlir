# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Plain-main differential test of procedures (docs/design/Procedures.md):
# the interpreter on sea-inline-procs + sea-lower-seaimp of random modules
# vs on the generator's own inlining of them; run by
# test/Transforms/inline-procs-random.test.
add_llvm_executable(sea-inline-procs-test InlineProcsTest.cpp)
llvm_update_compile_flags(sea-inline-procs-test)
target_link_libraries(sea-inline-procs-test PRIVATE SeaTransforms SeaInterp MLIRSea MLIRSeaImp MLIRParser)
