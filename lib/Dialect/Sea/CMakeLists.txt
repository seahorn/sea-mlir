# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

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
