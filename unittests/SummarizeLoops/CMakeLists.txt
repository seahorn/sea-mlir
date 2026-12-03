# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Plain-main oracle of sea-summarize-loops (docs/design/PureLoops.md): a
# summarized program simulates the loop on sampled runs; run by
# test/Transforms/summarize-loops-random.test.
add_llvm_executable(sea-summarize-loops-test SummarizeLoopsTest.cpp)
llvm_update_compile_flags(sea-summarize-loops-test)
target_link_libraries(sea-summarize-loops-test PRIVATE SeaTransforms SeaAnalysis SeaInterp MLIRSea MLIRParser)
