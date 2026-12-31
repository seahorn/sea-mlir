// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- SolveOptions.h - sea-vc's solve options ------------------*- C++ -*-===//
//
// The solver of the verdict, its parameters and its time limit (the memory
// limit: MemLimitOptions.h). The cl::opt objects of the help page `solve`:
// they register themselves, so --help and --help-page list them.
//
//===----------------------------------------------------------------------===//
#ifndef SEA_VC_TOOL_SOLVEOPTIONS_H
#define SEA_VC_TOOL_SOLVEOPTIONS_H

#include "OptionFiles.h"
#include "sea/Expr/Smt/SolverFactory.h"
#include "sea/Support/HelpPages.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/CommandLine.h"

#include <string>
#include <vector>

namespace sea::vcrun {

/// The parameter that \p kv, a `name=value`, sets, as z3 reads its name:
/// case-insensitively, `-` as `_`, without a leading `:`.
inline std::string z3ParamName(llvm::StringRef kv) {
  llvm::StringRef name = kv.split('=').first.trim();
  name.consume_front(":");
  std::string key = name.lower();
  llvm::replace(key, '-', '_');
  return key;
}

struct SolveOptions {
  /// the help category (and page) of the options below
  llvm::cl::OptionCategory &category;

  llvm::cl::opt<solver::Backend> backend{
      "solver",
      llvm::cl::desc("Backend of the verdict; default z3"),
      llvm::cl::init(solver::Backend::Z3),
      llvm::cl::values(clEnumValN(solver::Backend::Z3, "z3", "z3 (default)"),
                       clEnumValN(solver::Backend::Yices, "yices", "Yices 2"),
                       clEnumValN(solver::Backend::Bitwuzla, "bitwuzla",
                                  "Bitwuzla (if built with BITWUZLA_ROOT)"),
                       clEnumValN(solver::Backend::Arena, "arena",
                                  "arena rewrite, then z3 (experiment; "
                                  "docs/design/QfbvDriver.md)")),
      sea::helpMain,
      llvm::cl::cat(category)};

  llvm::cl::opt<unsigned> timeout{
      "timeout",
      llvm::cl::desc("Solver check wall-clock limit, s (not VC "
                     "generation; expiry: unknown); 0 (default): none"),
      llvm::cl::init(0),
      llvm::cl::value_desc("seconds"),
      sea::helpMain,
      llvm::cl::cat(category)};

  llvm::cl::opt<std::string> z3Tactic{
      "z3-tactic",
      llvm::cl::desc(
          "z3 tactic of the verdict; default z3's own (--solver=arena: "
          "postblast)"),
      llvm::cl::init("default"), llvm::cl::cat(category)};

  llvm::cl::opt<std::string> z3Logic{
      "z3-logic",
      llvm::cl::desc(
          "z3 solver for this SMT-LIB logic (e.g. QF_BV); default: z3's probe"),
      llvm::cl::value_desc("logic"), llvm::cl::init(""),
      llvm::cl::cat(category)};

  llvm::cl::list<std::string> z3Params{
      "z3-param",
      llvm::cl::desc("Global z3 parameter key=value (repeatable or "
                     "comma-separated); default none"),
      llvm::cl::CommaSeparated,
      llvm::cl::value_desc("key=value"),
      sea::helpMain,
      llvm::cl::cat(category)};

  llvm::cl::opt<unsigned> z3AigMaxMemory{
      "z3-aig-max-memory",
      llvm::cl::desc("z3 tactic.qfbv.aig.max_memory, MB; default z3's 300"),
      llvm::cl::value_desc("MB"), llvm::cl::cat(category)};

  llvm::cl::opt<bool> z3PlantError{
      "z3-plant-error",
      llvm::cl::desc(
          "Test only: an invalid z3 API call when a z3 solver is made"),
      llvm::cl::init(false), llvm::cl::Hidden, llvm::cl::cat(category)};

  llvm::cl::opt<bool> z3PlantDivRem{
      "z3-plant-divrem",
      llvm::cl::desc("Test only: with --solver=arena, act as if z3 refused its "
                     "internal division operators"),
      llvm::cl::init(false), llvm::cl::Hidden, llvm::cl::cat(category)};

  llvm::cl::list<std::string> yicesParams{
      "yices-param",
      llvm::cl::desc(
          "With --solver=yices: search parameter key=value; default Yices'"),
      llvm::cl::CommaSeparated,
      llvm::cl::value_desc("key=value"),
      llvm::cl::cat(category),
      sea::helpPageOnly};

  llvm::cl::list<std::string> yicesConfig{
      "yices-config",
      llvm::cl::desc("With --solver=yices: context config key=value; "
                     "default general context"),
      llvm::cl::CommaSeparated,
      llvm::cl::value_desc("key=value"),
      llvm::cl::cat(category),
      sea::helpPageOnly};

  llvm::cl::opt<std::string> yicesLogic{
      "yices-logic",
      llvm::cl::desc(
          "With --solver=yices: context for this logic; default none"),
      llvm::cl::init(""), llvm::cl::cat(category), sea::helpPageOnly};

  /// --solver=arena: the solver of the verdict and of the reach, --ack-relax
  /// and --split part checks; z3 for the auxiliary checks
  llvm::cl::opt<std::string> arenaEffort{
      "arena-effort",
      llvm::cl::desc(
          "With --solver=arena: rewrite effort, full (default) or fast"),
      llvm::cl::init("full"), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<bool> arenaDropDefs{
      "arena-drop-defs",
      llvm::cl::desc(
          "With --solver=arena: drop unused definitions last; default off"),
      llvm::cl::init(false), llvm::cl::cat(category), sea::helpPageOnly};

  llvm::cl::opt<std::string> arenaLog{
      "arena-log",
      llvm::cl::desc("With --solver=arena: write each rewrite's "
                     "certificate log (<prefix>.*)"),
      llvm::cl::value_desc("prefix"),
      llvm::cl::init(""),
      llvm::cl::cat(category),
      sea::helpPageOnly,
      writesFile};

  llvm::cl::list<std::string> unbuilt{
      "x-solver-unbuilt", llvm::cl::Hidden, llvm::cl::CommaSeparated,
      llvm::cl::desc(
          "Test only: the lemma engine check takes these solvers as not "
          "built (lemma.engine-unavailable)"),
      llvm::cl::cat(category)};

  /// The options given, at a value that asks for something, that only a z3
  /// solve reads; \p verdictOnly: not those an auxiliary z3 check reads too
  /// (z3's global parameters). --z3-logic: an error with another solver.
  std::vector<std::string> z3Given(bool verdictOnly) const {
    std::vector<std::string> names;
    if (z3Tactic.getNumOccurrences() && !z3Tactic.empty() &&
        z3Tactic != "default")
      names.push_back("--z3-tactic");
    if (!verdictOnly && llvm::any_of(z3Params, notEmpty))
      names.push_back("--z3-param");
    if (!verdictOnly && z3AigMaxMemory.getNumOccurrences())
      names.push_back("--z3-aig-max-memory");
    return names;
  }
  /// Whether \p name (with its dashes) sets global z3 parameters, which the
  /// checks that run z3 beside another solver read too.
  static bool z3Global(llvm::StringRef name) {
    return name == "--z3-param" || name == "--z3-aig-max-memory";
  }
  /// The same of Yices. No auxiliary check of another solver's run is Yices's.
  std::vector<std::string> yicesGiven() const {
    std::vector<std::string> names;
    if (llvm::any_of(yicesParams, notEmpty))
      names.push_back("--yices-param");
    if (llvm::any_of(yicesConfig, notEmpty))
      names.push_back("--yices-config");
    if (!yicesLogic.empty())
      names.push_back("--yices-logic");
    return names;
  }

  /// z3 or the arena backend (z3 behind the rewrite): the z3 limits and
  /// settings apply
  bool z3Family() const {
    return backend == solver::Backend::Z3 || backend == solver::Backend::Arena;
  }
  /// The backend of the auxiliary checks (--seam-check, --narrow-check, ...):
  /// the verdict's, but z3 for --solver=arena
  solver::Backend auxBackend() const {
    return backend == solver::Backend::Arena ? solver::Backend::Z3 : backend;
  }

private:
  static bool notEmpty(const std::string &s) { return !s.empty(); }
};

} // namespace sea::vcrun

#endif // SEA_VC_TOOL_SOLVEOPTIONS_H
