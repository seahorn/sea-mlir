# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Plain-main test of sea-vc's Ackermann and narrowing options: the rules
# between them (tools/sea-vc/AckRules.h) and the plan of a
# run (AckPlan.h), header only; run by
# test/Tools/ack-options.test through lit.
add_llvm_executable(sea-ack-options-test AckOptionsTest.cpp)
llvm_update_compile_flags(sea-ack-options-test)
target_include_directories(sea-ack-options-test PRIVATE ${PROJECT_SOURCE_DIR}/tools/sea-vc)
target_link_libraries(sea-ack-options-test PRIVATE SeaVC SeaTransforms SeaInterp SeaExpr SeaSupport MLIRSea)
