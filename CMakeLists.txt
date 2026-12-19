# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

cmake_minimum_required(VERSION 3.20.0)
# the release number (docs/Release.md); `git describe` is added at build time
project(sea-mlir VERSION 0.12.0 LANGUAGES CXX C)
set(SEA_GIT_DESCRIBE "" CACHE STRING
  "override `git describe` in --version (builds outside a git checkout)")

set(CMAKE_BUILD_WITH_INSTALL_NAME_DIR ON)
set(CMAKE_CXX_STANDARD 17 CACHE STRING "C++ standard to conform to")
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# As LLVM (llvm/CMakeLists.txt): ISO C++, no GNU extensions, so this code is
# compiled in the same dialect as the LLVM / MLIR headers it includes.
set(CMAKE_CXX_EXTENSIONS OFF)

set(LLVM_LIT_ARGS "-sv -j8" CACHE STRING "Default options for lit")
get_property(LLVM_LIT_ARGS_CACHED CACHE LLVM_LIT_ARGS PROPERTY VALUE)
find_package(MLIR REQUIRED CONFIG)
message(STATUS "Using MLIRConfig.cmake in: ${MLIR_DIR}")
message(STATUS "Using LLVMConfig.cmake in: ${LLVM_DIR}")

# LLVMConfig.cmake (find_package above) sets a normal LLVM_LIT_ARGS "-sv" that
# shadows the cache entry, so -DLLVM_LIT_ARGS was lost on every re-configure.
# Restore the cache value. Default "-sv -j8" (not one lit worker per core of a
# shared machine); override with -DLLVM_LIT_ARGS=...
set(LLVM_LIT_ARGS "${LLVM_LIT_ARGS_CACHED}")
set(LLVM_RUNTIME_OUTPUT_INTDIR ${CMAKE_BINARY_DIR}/bin)
set(LLVM_LIBRARY_OUTPUT_INTDIR ${CMAKE_BINARY_DIR}/lib)
set(MLIR_BINARY_DIR ${CMAKE_BINARY_DIR})

list(APPEND CMAKE_MODULE_PATH "${MLIR_CMAKE_DIR}")
list(APPEND CMAKE_MODULE_PATH "${LLVM_CMAKE_DIR}")

separate_arguments(LLVM_DEFINITIONS_LIST NATIVE_COMMAND ${LLVM_DEFINITIONS})
add_definitions(${LLVM_DEFINITIONS_LIST})

# An install is the tools, profiles, sea-reduce-test and the docs: no C++
# libraries or headers (no API is released; add_mlir_library would install
# the static libraries otherwise). SEA_INSTALL_DEV (below) adds them with
# install rules of its own, outside MLIR's export set.
set(LLVM_INSTALL_TOOLCHAIN_ONLY ON)
# Installed tools keep the RUNPATH of the solver libraries they linked
# (Z3_ROOT, YICES2_ROOT, BITWUZLA_ROOT outside the system directories), as
# the build tree does: an install runs in place without LD_LIBRARY_PATH.
# -DCMAKE_INSTALL_RPATH_USE_LINK_PATH=OFF for a relocatable install whose
# solvers come from the system or LD_LIBRARY_PATH (docs/Release.md).
if(NOT DEFINED CMAKE_INSTALL_RPATH_USE_LINK_PATH)
  set(CMAKE_INSTALL_RPATH_USE_LINK_PATH ON)
endif()

# Sanitizers (docs/agents/gates.md, "Sanitizers"): -DLLVM_USE_SANITIZER=
# "Address;Undefined" (or Address, Undefined, Leaks, ...), handled by
# HandleLLVMOptions below. Only sea-mlir's code is instrumented; LLVM, MLIR
# and the solvers are the uninstrumented installs. The two settings below are
# LLVM's defaults, which an out-of-tree build does not inherit: UBSan stops at
# the first report (no RTTI in LLVM: no vptr check), and Debug compiles at -O1.
set(LLVM_UBSAN_FLAGS
  "-fsanitize=undefined -fno-sanitize=vptr,function -fno-sanitize-recover=all"
  CACHE STRING "Compile flags of UBSan, if LLVM_USE_SANITIZER has Undefined")
option(LLVM_OPTIMIZE_SANITIZED_BUILDS "Pass -O1 on debug sanitizer builds" ON)

include(TableGen)
include(AddLLVM)
include(AddMLIR)
include(HandleLLVMOptions)

set(SEA_SOURCE_DIR ${PROJECT_SOURCE_DIR})
set(SEA_BINARY_DIR ${PROJECT_BINARY_DIR})
# No source or build path in __FILE__ (assert, llvm_unreachable) of the
# tools: with assertions on (an LLVM built with them, as in the Docker
# release) the paths of an out-of-tree build would be compiled in
# (test/Tools/no-source-paths.test). Only the macros are remapped; debug
# info keeps full paths for debuggers. CMake hands the compiler source
# paths relative to the build directory (../../x/sea-mlir/lib/F.cpp), so
# that spelling is remapped as well.
include(CheckCXXCompilerFlag)
file(RELATIVE_PATH _sea_rel_src ${SEA_BINARY_DIR} ${SEA_SOURCE_DIR})
set(_sea_prefixes ${SEA_SOURCE_DIR} ${SEA_BINARY_DIR})
if(_sea_rel_src)
  list(APPEND _sea_prefixes ${_sea_rel_src})
endif()
foreach(_sea_dir ${_sea_prefixes})
  set(_sea_flag "-fmacro-prefix-map=${_sea_dir}/=")
  check_cxx_compiler_flag("${_sea_flag}" SEA_HAVE_MACRO_PREFIX_MAP)
  if(SEA_HAVE_MACRO_PREFIX_MAP)
    add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:${_sea_flag}>")
  endif()
  unset(SEA_HAVE_MACRO_PREFIX_MAP CACHE)
endforeach()
include_directories(${LLVM_INCLUDE_DIRS})
include_directories(${MLIR_INCLUDE_DIRS})
include_directories(${SEA_SOURCE_DIR}/include)
include_directories(${SEA_BINARY_DIR}/include)
link_directories(${LLVM_BUILD_LIBRARY_DIR})

# Solvers and Expr dependencies. Z3_ROOT / YICES2_ROOT point at installs.
find_package(Boost 1.71 REQUIRED)
find_path(GMP_INCLUDE_DIR gmpxx.h REQUIRED)
find_library(GMP_LIBRARY gmp REQUIRED)
find_library(GMPXX_LIBRARY gmpxx REQUIRED)
find_path(Z3_INCLUDE_DIR z3.h HINTS ${Z3_ROOT}/include NO_DEFAULT_PATH)
find_path(Z3_INCLUDE_DIR z3.h REQUIRED)
find_library(Z3_LIBRARY z3 HINTS ${Z3_ROOT}/lib NO_DEFAULT_PATH)
find_library(Z3_LIBRARY z3 REQUIRED)
message(STATUS "Z3: ${Z3_LIBRARY}")

# Yices 2 (optional): SEA_ENABLE_YICES = AUTO (default: used when found),
# ON (required) or OFF. Found => the backend is compiled (WITH_YICES2).
# Yices is BSD-3-Clause from 2.8.0 (the pin; earlier releases are GPLv3),
# and release binaries link it (docs/Release.md, "Runtime requirements").
# Without it, --solver=yices and
# the --yices-* options are errors and the tests that need it are
# unsupported (lit feature `yices`).
set(SEA_ENABLE_YICES AUTO CACHE STRING
  "Yices 2 backend: AUTO (if found), ON (required) or OFF")
set_property(CACHE SEA_ENABLE_YICES PROPERTY STRINGS AUTO ON OFF)
set(SEA_WITH_YICES OFF)
if(SEA_ENABLE_YICES)  # ON, AUTO (a non-false string)
  find_path(YICES2_INCLUDE_DIR yices.h HINTS ${YICES2_ROOT}/include)
  find_library(YICES2_LIBRARY yices HINTS ${YICES2_ROOT}/lib)
  if(YICES2_INCLUDE_DIR AND YICES2_LIBRARY)
    set(SEA_WITH_YICES ON)
    message(STATUS "Yices2: ${YICES2_LIBRARY} (BSD-3-Clause from 2.8.0; "
                   "earlier releases are GPLv3)")
  elseif(SEA_ENABLE_YICES STREQUAL "AUTO")
    message(STATUS "Yices2: not found (YICES2_ROOT=${YICES2_ROOT}); "
                   "--solver=yices disabled")
  else()
    message(FATAL_ERROR "SEA_ENABLE_YICES=${SEA_ENABLE_YICES} but Yices 2 "
                        "is not found: set YICES2_ROOT=<install>")
  endif()
else()
  message(STATUS "Yices2: SEA_ENABLE_YICES=OFF; --solver=yices disabled")
endif()

# Bitwuzla (optional): BITWUZLA_ROOT is an install prefix (include/bitwuzla,
# lib[/<multiarch>]/libbitwuzla.so); only that prefix is searched (a system
# Bitwuzla is not picked up), and the search is redone at every configure.
# Found => the backend is compiled (WITH_BITWUZLA) and the library directory
# goes into the RPATH of the tools. The C++ API needs a TermManager (>= 0.5).
set(SEA_WITH_BITWUZLA OFF)
unset(BITWUZLA_INCLUDE_DIR CACHE)
unset(BITWUZLA_LIBRARY CACHE)
if(BITWUZLA_ROOT)
  find_path(BITWUZLA_INCLUDE_DIR bitwuzla/cpp/bitwuzla.h
    HINTS ${BITWUZLA_ROOT}/include NO_DEFAULT_PATH)
  find_library(BITWUZLA_LIBRARY bitwuzla
    HINTS ${BITWUZLA_ROOT}/lib ${BITWUZLA_ROOT}/lib64
          ${BITWUZLA_ROOT}/lib/${CMAKE_LIBRARY_ARCHITECTURE}
          ${BITWUZLA_ROOT}/lib/x86_64-linux-gnu
    NO_DEFAULT_PATH)
  if(BITWUZLA_INCLUDE_DIR AND BITWUZLA_LIBRARY)
    file(READ ${BITWUZLA_INCLUDE_DIR}/bitwuzla/cpp/bitwuzla.h SEA_BZLA_HEADER)
    string(FIND "${SEA_BZLA_HEADER}" "class TermManager\n" SEA_BZLA_TM)
    if(SEA_BZLA_TM EQUAL -1)
      message(WARNING "Bitwuzla in ${BITWUZLA_ROOT} is too old (no TermManager): "
                      "--solver=bitwuzla disabled")
    else()
      set(SEA_WITH_BITWUZLA ON)
      message(STATUS "Bitwuzla: ${BITWUZLA_LIBRARY}")
    endif()
  else()
    message(WARNING "Bitwuzla not found in BITWUZLA_ROOT=${BITWUZLA_ROOT}: "
                    "--solver=bitwuzla disabled")
  endif()
else()
  message(STATUS "Bitwuzla: BITWUZLA_ROOT not set; --solver=bitwuzla disabled")
endif()

# Expensive checks (include/sea/Support/ExpensiveChecks.h): checks of IR
# handle lifetimes that cost a walk of the IR, such as the fingerprint of the
# program sea-vc encodes. On by default in Debug builds only. NDEBUG cannot
# gate them: a Release build against an LLVM built with assertions keeps
# assertions on.
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
  set(_sea_expensive_default ON)
else()
  set(_sea_expensive_default OFF)
endif()
option(SEA_EXPENSIVE_CHECKS "Checks of IR handle lifetimes (a walk of the IR)"
  ${_sea_expensive_default})
if(SEA_EXPENSIVE_CHECKS)
  add_compile_definitions(SEA_EXPENSIVE_CHECKS=1)
  message(STATUS "Expensive checks: on")
endif()

add_subdirectory(include)
add_subdirectory(lib)
# The developer package (docs/guide/extending.md): headers, static libraries
# and a CMake package (lib/cmake/sea-mlir, also in the build tree) for
# projects that build their own driver over the sea dialects and passes.
# Off by default: a release install has no C++ API. No API stability.
option(SEA_INSTALL_DEV
  "Install headers, static libraries and the SeaMLIR CMake package" OFF)
if(SEA_INSTALL_DEV)
  include(cmake/SeaDevPackage.cmake)
endif()
add_subdirectory(tools)
add_subdirectory(unittests)
add_subdirectory(test)

# sea-vc --config profiles (docs/Profiles.md): example config files
install(DIRECTORY profiles/ DESTINATION share/sea-mlir/profiles)
# The utils/ scripts of user workflows, installed as bin/sea-<name>
# (docs/Release.md, "What is installed"; Python 3 standard library only):
# sea-reduce's interestingness tests (docs/Reducer.md; finds the tools next
# to itself), the straddle lemma generator (docs/guide/lemmas.md), the
# parallel fuzzer and the --fuzz-serve driver (docs/reference/fuzzing.md)
# and the SeaM rule trail reader (sea-vc --seam-trail); the certified
# workflow of the arena rewriter (docs/Release.md, "Certified workflow"):
# the QF_BV driver sea-qfbv and the QF_ABV driver sea-qfabv, the Python certificate checker and its wrapper
# over the Lean checker (each finds its sibling tools next to itself first),
# and the checker's arrays module, in share/sea-mlir/python where
# sea-arena-check looks for it (a module, not a program: not in bin/). The
# other utils/ scripts are development tools of the source tree. Component
# sea-scripts: test/Tools/install-scripts.test installs it alone;
# utils/release-check.sh checks the full install.
foreach(_script reduce-test gen-straddle-lemmas fuzz-par fuzz-driver seam-trail
    arena-check arena-certify)
  install(PROGRAMS utils/${_script}.py DESTINATION bin
    RENAME sea-${_script} COMPONENT sea-scripts)
endforeach()
install(PROGRAMS utils/sea-qfbv DESTINATION bin COMPONENT sea-scripts)
# the QF_ABV driver over sea-qfbv (loads it from its own directory)
install(PROGRAMS utils/sea-qfabv DESTINATION bin COMPONENT sea-scripts)
install(FILES utils/arena_arrays.py DESTINATION share/sea-mlir/python
  COMPONENT sea-scripts)
# documentation
install(FILES README.md CHANGELOG.md LICENSE DESTINATION share/doc/sea-mlir
  OPTIONAL)
install(DIRECTORY docs/ DESTINATION share/doc/sea-mlir/docs)
