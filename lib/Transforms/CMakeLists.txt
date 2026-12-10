# SPDX-FileCopyrightText: 2026 The sea-mlir Authors
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

add_mlir_library(SeaTransforms
  Canonicalize.cpp
  ExpandIntrinsics.cpp
  ExpandBoxSet.cpp
  ExpandMemFill.cpp
  ExpandMemSet.cpp
  ExpandSmallMemMove.cpp
  Passes.cpp
  PassLog.cpp
  PlaceStatic.cpp
  ScalarizeStructs.cpp
  SplitCriticalEdges.cpp
  SplitAsserts.cpp
  SplitAtChecks.cpp
  ReachTarget.cpp
  MergeAsserts.cpp
  RecoverAsserts.cpp
  SinkAssumes.cpp
  LowerPtrIndex.cpp
  CheckAlign.cpp
  CheckInb.cpp
  CheckPtrIndex.cpp
  WidenMemory.cpp
  ApplyTracking.cpp
  LowerShadow.cpp
  LowerTracking.cpp
  VerifyShadow.cpp
  LowerFatPointers.cpp
  DropFreshMemHavoc.cpp
  GuardNullMemHavoc.cpp
  SplitWideAccess.cpp
  WrapFlags.cpp
  PrintRefs.cpp
  RangeFold.cpp
  AssumeFold.cpp
  NormalizeBool.cpp
  PruneEdges.cpp
  PtrIntIdiom.cpp
  LowerBoxAll.cpp
  LowerSeaImp.cpp
  EraseMemSsa.cpp
  TestInsertPrints.cpp
  DumpLoopsWto.cpp
  InlineCalls.cpp
  Link.cpp
  InlineLoops.cpp
  SummarizeLoops.cpp
  LiftLoops.cpp
  Lcssa.cpp
  Unroll.cpp
  UnrollLoops.cpp

  ADDITIONAL_HEADER_DIRS
  ${PROJECT_SOURCE_DIR}/include/sea/Transforms

  LINK_LIBS PUBLIC
  MLIRSea
  MLIRSeaImp
  SeaAnalysis
  MLIRIR
  MLIRPass
  MLIRTransforms
  SeaInterp
  SeaSupport
  )
