# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Plain-main test of the declared error bound of the sea.fp math ops
# (docs/design/FpMath.md, section 5): fpSteps, checkFpBound and the
# function names; run by test/Dialect/Sea/fp-math-bound.test through lit.
add_llvm_executable(sea-fp-math-test FpMathTest.cpp)
llvm_update_compile_flags(sea-fp-math-test)
target_link_libraries(sea-fp-math-test PRIVATE MLIRSea MLIRParser)
