// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- VcOptions.h - sea-vc's options for the tests of its rules *- C++ -*-===//
//
// The option groups the rules read (tools/sea-vc/GivenOptions.h), as the
// options of a test: they register themselves, so a test can parse a command
// line of sea-vc.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_UNITTESTS_COMMON_VCOPTIONS_H
#define SEA_UNITTESTS_COMMON_VCOPTIONS_H

#include "GivenOptions.h"

struct VcOptions {
  llvm::cl::OptionCategory category{"sea-vc: test"};
  sea::vcrun::ConfigOptions config{category};
  sea::vcrun::SolveOptions solve{category};
  sea::vcrun::Smt2Options smt2{category};
  sea::vcrun::MemLimitOptions memLimit{category, category};
  sea::vcrun::WatchOptions watch{category};
  sea::vcrun::SlowOptions slow{category};
  sea::vcrun::LowerOptions lower{category};
  sea::vcrun::UnrollOptions unroll{category};
  sea::vcrun::MemoryOptions memory{category};
  sea::vcrun::EncodeOptions encode{category};
  sea::vcrun::ReplayOptions replay{category};
  sea::vcrun::SeamOptions seam{category};
  sea::vcrun::SeamCheckOptions seamCheck{category};
  sea::vcrun::SeamReportOptions seamReport{category};
  sea::vcrun::AckOptions ack{category};
  sea::vcrun::NarrowOptions narrow{category};
  sea::vcrun::ChecksOptions checks{category};
  sea::vcrun::SplitOptions split{category};
  sea::vcrun::ReachOptions reach{category};
  sea::vcrun::InputOptions input{category, category};
  sea::vcrun::UfOptions uf{category};
  sea::vcrun::OutputOptions output{category};

  sea::vcrun::GivenOptions given() const {
    return {config,    solve,      smt2,   memLimit, watch,  slow,
            lower,     unroll,     memory, encode,   replay, seam,
            seamCheck, seamReport, ack,    narrow,   checks, split,
            reach,     input,      uf,     output};
  }
};

#endif // SEA_UNITTESTS_COMMON_VCOPTIONS_H
