# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Plain-main test of the rules between sea-vc's options
# (tools/sea-vc/OptionRules.h), header only; run by
# test/Tools/option-rules.test through lit.
add_llvm_executable(sea-option-rules-test OptionRulesTest.cpp)
llvm_update_compile_flags(sea-option-rules-test)
target_include_directories(sea-option-rules-test PRIVATE ${PROJECT_SOURCE_DIR}/tools/sea-vc)
target_link_libraries(sea-option-rules-test PRIVATE SeaVC SeaTransforms SeaInterp SeaExpr SeaSupport MLIRSea)
