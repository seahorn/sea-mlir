# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Plain-main differential test of sea.loop (docs/design/PureLoops.md): the
# interpreter on random sea.loop programs vs on sea-inline-loops of them
# (and their unrolling); run by test/Transforms/inline-loops-random.test.
add_llvm_executable(sea-inline-loops-test InlineLoopsTest.cpp)
llvm_update_compile_flags(sea-inline-loops-test)
target_link_libraries(sea-inline-loops-test PRIVATE SeaTransforms SeaAnalysis SeaInterp MLIRSea MLIRParser)
