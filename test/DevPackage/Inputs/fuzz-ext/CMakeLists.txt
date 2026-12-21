# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# An external fuzz executor over the sea-mlir developer package
# (docs/design/FuzzGuidance.md, step 5): sea-fuzz-ext, a driver of fuzzWith with
# an executor of its own. Configure with
# -DSeaMLIR_DIR=<sea-mlir build or install>/lib/cmake/sea-mlir.
cmake_minimum_required(VERSION 3.20.0)
project(sea-fuzz-ext LANGUAGES CXX C)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# finds the MLIR sea-mlir was built against, and refuses another one
find_package(SeaMLIR REQUIRED CONFIG)
message(STATUS "SeaMLIR ${SeaMLIR_VERSION} in ${SeaMLIR_DIR}")

# the usual out-of-tree MLIR setup: same flags as sea-mlir's libraries
list(APPEND CMAKE_MODULE_PATH "${MLIR_CMAKE_DIR}" "${LLVM_CMAKE_DIR}")
include(TableGen)
include(AddLLVM)
include(AddMLIR)
include(HandleLLVMOptions)
separate_arguments(LLVM_DEFINITIONS_LIST NATIVE_COMMAND ${LLVM_DEFINITIONS})
add_definitions(${LLVM_DEFINITIONS_LIST})
include_directories(${LLVM_INCLUDE_DIRS} ${MLIR_INCLUDE_DIRS})
set(LLVM_RUNTIME_OUTPUT_INTDIR ${CMAKE_BINARY_DIR}/bin)

# fuzzWith, the interpreter that replays, input parsing: SeaInterp
add_llvm_executable(sea-fuzz-ext sea-fuzz-ext.cpp)
llvm_update_compile_flags(sea-fuzz-ext)
target_link_libraries(sea-fuzz-ext PRIVATE
  SeaMLIR::SeaInterp SeaMLIR::MLIRSea SeaMLIR::MLIRSeaImp MLIRParser)
