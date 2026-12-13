# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Plain-main oracle of the loop write rule pair of one loop
# (docs/design/LoopWriteRules.md, section 4.3): the pair program fails its
# disjointness assert exactly on the pairs of iterations of a sampled run
# that write a common byte; run by test/Transforms/loop-pair-random.test.
add_llvm_executable(sea-loop-pair-test LoopPairTest.cpp)
llvm_update_compile_flags(sea-loop-pair-test)
target_link_libraries(sea-loop-pair-test PRIVATE SeaTransforms SeaAnalysis SeaInterp MLIRSea MLIRParser)
