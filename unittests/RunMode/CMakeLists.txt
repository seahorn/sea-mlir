# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Plain-main test of sea-vc's run modes and their retries
# (tools/sea-vc/RunMode.h, header only); run by test/Tools/run-mode.test
# through lit.
add_llvm_executable(sea-run-mode-test RunModeTest.cpp)
llvm_update_compile_flags(sea-run-mode-test)
target_include_directories(sea-run-mode-test PRIVATE ${PROJECT_SOURCE_DIR}/tools/sea-vc)
target_link_libraries(sea-run-mode-test PRIVATE SeaSupport)
