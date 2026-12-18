# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# The developer package (-DSEA_INSTALL_DEV=ON; docs/guide/extending.md):
# the headers, the static libraries and lib/cmake/sea-mlir/SeaMLIRConfig.cmake
# for a project outside sea-mlir that builds its own driver over the sea
# dialects and passes. Included from the top-level CMakeLists.txt after the
# libraries are defined. It adds install rules (component sea-dev) and
# writes a config for the build tree; it changes no target of sea-mlir, so
# the tools are the same with the option on or off.
#
# The installed targets are imported as SeaMLIR::<name>. Their link
# dependencies on MLIR / LLVM are the MLIR target names, resolved by the
# find_package(MLIR) that SeaMLIRConfig.cmake runs (or checks); those on
# the solvers, GMP and Boost are the full paths this build found.

set(SEA_DEV_LIBRARIES
  SeaSupport SeaAnalysis SeaExpr MLIRSea MLIRSeaImp SeaInterp SeaVC
  SeaTransforms SeaReduce SeaReduceInterface)
foreach(_t ${SEA_DEV_LIBRARIES})
  if(NOT TARGET ${_t})
    message(FATAL_ERROR "SEA_INSTALL_DEV: no library target ${_t} "
                        "(cmake/SeaDevPackage.cmake lists the libraries)")
  endif()
endforeach()

# What the config checks or records (docs/guide/extending.md, "ABI").
# The LLVM commit: llvm/Support/VCSRevision.h of the LLVM build, when it
# has one (LLVM_APPEND_VC_REV, the default); empty otherwise.
set(SEA_DEV_LLVM_VCS_REVISION "")
foreach(_d ${LLVM_INCLUDE_DIRS})
  if(EXISTS "${_d}/llvm/Support/VCSRevision.h")
    file(STRINGS "${_d}/llvm/Support/VCSRevision.h" _rev
      REGEX "^#define LLVM_REVISION ")
    string(REGEX REPLACE "^#define LLVM_REVISION R?\"\\(?([0-9a-f]*)\\)?\"$"
      "\\1" _rev "${_rev}")
    if(_rev MATCHES "^[0-9a-f]+$")
      set(SEA_DEV_LLVM_VCS_REVISION "${_rev}")
    endif()
    break()
  endif()
endforeach()
get_filename_component(SEA_DEV_MLIR_DIR "${MLIR_DIR}" REALPATH)
file(STRINGS "${SEA_SOURCE_DIR}/LLVM_REVISION" SEA_DEV_LLVM_PIN LIMIT_COUNT 1)
set(SEA_DEV_CMAKE_DIR lib${LLVM_LIBDIR_SUFFIX}/cmake/sea-mlir)

include(CMakePackageConfigHelpers)

# Install tree: headers (source and TableGen output), libraries, config.
install(DIRECTORY ${SEA_SOURCE_DIR}/include/sea DESTINATION include
  COMPONENT sea-dev
  FILES_MATCHING PATTERN "*.h" PATTERN "*.hh" PATTERN "*.def" PATTERN "*.td")
install(DIRECTORY ${SEA_BINARY_DIR}/include/sea DESTINATION include
  COMPONENT sea-dev
  FILES_MATCHING PATTERN "*.inc"
  PATTERN "VersionInfo.inc" EXCLUDE
  PATTERN "CMakeFiles" EXCLUDE)
install(TARGETS ${SEA_DEV_LIBRARIES} EXPORT SeaMLIRTargets
  ARCHIVE DESTINATION lib${LLVM_LIBDIR_SUFFIX} COMPONENT sea-dev
  LIBRARY DESTINATION lib${LLVM_LIBDIR_SUFFIX} COMPONENT sea-dev)
install(EXPORT SeaMLIRTargets NAMESPACE SeaMLIR::
  DESTINATION ${SEA_DEV_CMAKE_DIR} COMPONENT sea-dev)

# The include directories, relative to the config file in an install
set(SEA_DEV_INCLUDE_DIRS "\${CMAKE_CURRENT_LIST_DIR}/../../../include")
configure_file(${SEA_SOURCE_DIR}/cmake/SeaMLIRConfig.cmake.in
  ${CMAKE_CURRENT_BINARY_DIR}/sea-dev-install/SeaMLIRConfig.cmake @ONLY)
write_basic_package_version_file(
  ${SEA_BINARY_DIR}/${SEA_DEV_CMAKE_DIR}/SeaMLIRConfigVersion.cmake
  VERSION ${PROJECT_VERSION} COMPATIBILITY ExactVersion)
install(FILES
  ${CMAKE_CURRENT_BINARY_DIR}/sea-dev-install/SeaMLIRConfig.cmake
  ${SEA_BINARY_DIR}/${SEA_DEV_CMAKE_DIR}/SeaMLIRConfigVersion.cmake
  DESTINATION ${SEA_DEV_CMAKE_DIR} COMPONENT sea-dev)

# Build tree: -DSeaMLIR_DIR=<build>/lib/cmake/sea-mlir, no install needed
set(SEA_DEV_INCLUDE_DIRS "${SEA_SOURCE_DIR}/include;${SEA_BINARY_DIR}/include")
export(EXPORT SeaMLIRTargets NAMESPACE SeaMLIR::
  FILE ${SEA_BINARY_DIR}/${SEA_DEV_CMAKE_DIR}/SeaMLIRTargets.cmake)
configure_file(${SEA_SOURCE_DIR}/cmake/SeaMLIRConfig.cmake.in
  ${SEA_BINARY_DIR}/${SEA_DEV_CMAKE_DIR}/SeaMLIRConfig.cmake @ONLY)

message(STATUS "Developer package: on (${SEA_DEV_CMAKE_DIR}; "
               "LLVM commit ${SEA_DEV_LLVM_VCS_REVISION})")
