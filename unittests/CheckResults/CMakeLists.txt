# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Plain-main test of which results of the self-checks of sea-vc's runs count
# (tools/sea-vc/CheckResults.h, header only); run by
# test/Tools/check-results.test through lit.
add_llvm_executable(sea-check-results-test CheckResultsTest.cpp)
llvm_update_compile_flags(sea-check-results-test)
target_include_directories(sea-check-results-test PRIVATE ${PROJECT_SOURCE_DIR}/tools/sea-vc)
target_link_libraries(sea-check-results-test PRIVATE SeaSupport)
