# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Plain-main differential test of sea-promote-allocas
# (docs/design/PromoteAllocas.md): the interpreter on random CFG programs
# vs on their promoted form; run by test/Transforms/promote-allocas-random.test.
add_llvm_executable(sea-promote-allocas-test PromoteAllocasTest.cpp)
llvm_update_compile_flags(sea-promote-allocas-test)
target_link_libraries(sea-promote-allocas-test PRIVATE SeaTransforms SeaAnalysis SeaInterp MLIRSea MLIRSeaImp MLIRParser)
