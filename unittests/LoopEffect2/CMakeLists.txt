# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Plain-main oracle of the loop write rule effect over two loops
# (docs/design/LoopWriteRules.md, section 4.2, Theorem E-k): the box.set
# after the second loop is its exit memory on sampled runs whose
# obligations hold; run by test/Transforms/loop-effect2-random.test.
add_llvm_executable(sea-loop-effect2-test LoopEffect2Test.cpp)
llvm_update_compile_flags(sea-loop-effect2-test)
target_link_libraries(sea-loop-effect2-test PRIVATE SeaTransforms SeaAnalysis SeaInterp MLIRSea MLIRParser)
