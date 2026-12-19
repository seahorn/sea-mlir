# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# LLVM libc's header-only math functions (FpMath.cpp; docs/design/FpMath.md,
# M8): a system directory, so their code is not held to our warnings
include_directories(SYSTEM ${PROJECT_SOURCE_DIR}/third_party/llvm-libc)

add_mlir_dialect_library(MLIRSea
  BlockOrder.cpp
  FloatingPoint.cpp
  FpMath.cpp
  FpOps.cpp
  FpSemantics.cpp
  SeaDialect.cpp
  SeaOps.cpp
  SeaIntRanges.cpp
  Semantics.cpp
  ShadowMemory.cpp
  Uf.cpp

  ADDITIONAL_HEADER_DIRS
  ${PROJECT_SOURCE_DIR}/include/sea/Dialect/Sea

  DEPENDS
  MLIRSeaOpsIncGen
  MLIRSeaEnumsIncGen
  MLIRSeaInterfacesIncGen

  LINK_LIBS PUBLIC
  MLIRIR
  MLIRCallInterfaces
  MLIRFunctionInterfaces
  MLIRControlFlowInterfaces
  MLIRInferIntRangeCommon
  MLIRInferIntRangeInterface
  MLIRInferTypeOpInterface
  MLIRSideEffectInterfaces
  SeaSupport
  )
