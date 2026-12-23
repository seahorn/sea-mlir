// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- ConfigRules.h - rules of the configuration options -------*- C++ -*-===//
//
// Where --config is, and the values --show-config and --config-out take
// (OptionRules.h). The last two go with every other option: --show-config runs
// nothing, whatever is asked for, and a job's parts and cut query do not get
// --config-out (partArguments, CheckInbJob.h; jobArguments, CutCheck.h).
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_CONFIGRULES_H
#define SEA_VC_TOOL_CONFIGRULES_H

#include "GivenOptions.h"

namespace sea::vcrun {

inline constexpr OptionRule configRules[] = {
    // expandConfigs (sea-vc.cpp) takes those of the command line, LLVM reads
    // `--config=<file>` in a config file; `--config <file>` there is left
    {"config-in-config",
     [](const GivenOptions &g) {
       return refuse(!g.config.config.empty(),
                     "--config <file> in a config file: write @<file> or "
                     "--config=<file>");
     }},
    {"show-config-value",
     [](const GivenOptions &g) {
       return refuse(!g.config.show.empty() && g.config.show != "all",
                     "--show-config: `all` or no value, not '" + g.config.show +
                         "'");
     }},
    {"config-out-file",
     [](const GivenOptions &g) {
       return refuse(given(g.config.out) && !g.config.records(),
                     "--config-out needs the name of a file (it is written "
                     "again during the run: not `-`)");
     }},
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_CONFIGRULES_H
