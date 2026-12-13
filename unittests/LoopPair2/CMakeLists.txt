# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Plain-main oracle of the loop write rule pair of two loops,
# pair=<h1>+<h2> (Theorem P2): the pair program
# fails exactly on the pairs (iteration of L1, iteration of L2) of a
# sampled run that write a common byte; run by
# test/Transforms/loop-pair2-random.test.
add_llvm_executable(sea-loop-pair2-test LoopPair2Test.cpp)
llvm_update_compile_flags(sea-loop-pair2-test)
target_link_libraries(sea-loop-pair2-test PRIVATE SeaTransforms SeaAnalysis SeaInterp MLIRSea MLIRParser)
