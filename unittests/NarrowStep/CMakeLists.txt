# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Plain-main test of --narrow-offsets as a step of a sea-vc run
# (tools/sea-vc/NarrowOptions.h, NarrowStep.h, header only); run by
# test/Tools/narrow-step.test through lit.
add_llvm_executable(sea-narrow-step-test NarrowStepTest.cpp)
llvm_update_compile_flags(sea-narrow-step-test)
target_include_directories(sea-narrow-step-test PRIVATE ${PROJECT_SOURCE_DIR}/tools/sea-vc)
target_link_libraries(sea-narrow-step-test PRIVATE SeaExpr SeaSupport)
