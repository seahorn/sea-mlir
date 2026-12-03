# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Plain-main differential test of sea-lift-loops (docs/design/PureLoops.md):
# the interpreter on random CFG programs vs on their lifted form and its
# inlining; run by test/Transforms/lift-loops-random.test.
add_llvm_executable(sea-lift-loops-test LiftLoopsTest.cpp)
llvm_update_compile_flags(sea-lift-loops-test)
target_link_libraries(sea-lift-loops-test PRIVATE SeaTransforms SeaAnalysis SeaInterp MLIRSea MLIRSeaImp MLIRParser)
