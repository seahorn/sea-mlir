# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Plain-main oracle of the loop write rule effect
# (docs/design/LoopWriteRules.md, section 4.2): the effect's box.set is the
# loop's exit memory on sampled runs whose obligations hold; run by
# test/Transforms/loop-effect-random.test.
add_llvm_executable(sea-loop-effect-test LoopEffectTest.cpp)
llvm_update_compile_flags(sea-loop-effect-test)
target_link_libraries(sea-loop-effect-test PRIVATE SeaTransforms SeaAnalysis SeaInterp MLIRSea MLIRParser)
