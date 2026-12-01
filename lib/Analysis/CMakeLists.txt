# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

# CFG analyses over MLIR regions, with no dependence on the sea dialect: the
# unroller (Transforms) and the interpreter (Interp) both use them.
add_mlir_library(SeaAnalysis
  Wto.cpp

  ADDITIONAL_HEADER_DIRS
  ${PROJECT_SOURCE_DIR}/include/sea/Analysis

  LINK_LIBS PUBLIC
  MLIRIR
  MLIRAnalysis
  )
