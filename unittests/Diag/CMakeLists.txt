# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# Plain-main test driver of the diagnostics' two formats (sea/Support/Diag.h:
# text on stderr, diag records under jsonl) and of reading a record back (a
# job's parts); run by test/Tools/diag-jsonl.test through lit.
add_llvm_executable(sea-diag-test DiagTest.cpp)
llvm_update_compile_flags(sea-diag-test)
target_link_libraries(sea-diag-test PRIVATE SeaSupport)
