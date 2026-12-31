// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- Z3Error.h - z3 errors are reported, never ignored -*- C++ -*-===//
//
// sea-mlir builds without exceptions (like LLVM), so z3++.h cannot throw on a
// z3 error and z3::context turns z3's own handler off: without more, an error
// would go unnoticed. Every z3 context gets a handler (installZ3ErrorHandler)
// that reports diag kind smt.z3-internal and ends the process with a non-zero
// status. It runs only when z3 reports an error. A z3 memory-out is not
// internal: it takes the memory-limit outcome of the application (a hook),
// also when z3 throws it past its API into std::terminate.
//
// Outside input (a tactic, a --z3-param) is checked where it enters, so the
// user sees the specific kind; a call that checks an error code itself holds a
// Z3ExpectErrors guard, under which the handler leaves the error to the caller.
//
//===----------------------------------------------------------------------===//

#ifndef SEA_EXPR_SMT_Z3ERROR_H
#define SEA_EXPR_SMT_Z3ERROR_H

#include "z3.h"

#include "llvm/ADT/ArrayRef.h"

#include <cstdint>
#include <optional>
#include <string>

namespace sea {

/// The application's hooks: \p flushOutput writes its pending output before
/// the process ends on an error; \p memout ends the process with the
/// memory-limit outcome (it does not return). With \p memout set, a z3
/// memory-out exception that reaches std::terminate (thrown where z3's API
/// cannot catch it, e.g. from a destructor) calls it too; any other
/// exception goes on to the previous terminate handler.
void setZ3ErrorHooks(void (*flushOutput)(), void (*memout)());

/// Reports \p code of \p ctx: the memory-limit outcome for Z3_MEMOUT_FAIL,
/// else smt.z3-internal and exit(1). Does not return.
[[noreturn]] void z3ReportError(Z3_context ctx, Z3_error_code code);

/// Before z3::context is made from \p cfg: z3++ does not check that z3 made
/// the context, and under a tight memory_max_size it cannot (null). Takes
/// the memory-limit outcome then.
void z3EnsureContext(Z3_config cfg);

/// A z3 term that the conversion to Expr has no form for (an operator of
/// an SMT-LIB input, or of a z3 answer, outside Expr's): reports diag kind
/// smt.unsupported naming \p construct and ends the process with status 1.
/// Does not return.
[[noreturn]] void z3ReportUnsupported(const std::string &construct);

/// Makes z3 report an error of \p ctx as smt.z3-internal and exit(1)
void installZ3ErrorHandler(Z3_context ctx);

/// While alive (on this thread), the handler does nothing: the code reads
/// Z3_get_error_code itself
class Z3ExpectErrors {
public:
  Z3ExpectErrors();
  ~Z3ExpectErrors();
  Z3ExpectErrors(const Z3ExpectErrors &) = delete;
  Z3ExpectErrors &operator=(const Z3ExpectErrors &) = delete;
};

/// Z3_global_param_set that reports a rejected name or value: z3 only prints
/// a warning and goes on. The value is read back. False, with the reason in
/// \p err, when rejected.
bool z3SetGlobalParam(const std::string &name, const std::string &value,
                      std::string &err);

/// Whether z3 accepts \p tactic (a name or a tactic expression): it parses
/// and runs it on a trivial query in a context of its own (once per tactic).
/// False, with z3's reason in \p err, when it does not.
bool z3CheckTactic(const std::string &tactic, std::string &err);

/// What a probe of an operator says. Unknown: neither, e.g. a user's global
/// z3 parameter (rlimit, memory_max_size, proof) stopped the probe
enum class Z3OpSupport { Yes, No, Unknown };

/// Whether z3's SMT-LIB parser knows the bit-vector operators \p ops (each
/// of two arguments and a result of one width) and its bit-blast tactic
/// takes them: the tactic applied to a small goal, in a context of its own,
/// no search. No only when z3 names one of them as unknown or not supported;
/// then it and z3's reason, one line, are in \p err.
Z3OpSupport z3ProbeBitBlastOps(llvm::ArrayRef<const char *> ops,
                               std::string &err);

/// False, with the reason in \p err, when z3 refuses one of bvudiv_i,
/// bvurem_i, bvsdiv_i, bvsrem_i and bvsmod_i (SolverConfig::z3NeedsDivRemOps).
/// A probe without an answer is no refusal (the solve shows what z3 does) and
/// is made again at the next call; an answer is kept for the process.
/// \p plant: test hook, probe bvudiv, which the bit-blaster refuses
bool z3CheckDivRemOps(std::string &err, bool plant = false);

/// The global parameter tactic.qfbv.aig.max_memory (MB; z3's default
/// unless set): z3's QF_BV tactic runs its steps after bit-blasting
/// (simplify, solve-eqs, aig) only while the process has allocated less
/// than this. None when z3 does not know the parameter.
std::optional<uint64_t> z3AigMaxMemory();

/// After a check that z3 answered with its solver's tactic (not its
/// incremental solver) and its SAT engine, as its QF_BV tactic does:
/// \p peakMb, z3's peak allocation in this process (statistic `max
/// memory`), at or above z3AigMaxMemory() is warning smt.aig-limit-exceeded
/// (the steps after bit-blasting may have been skipped). The peak bounds
/// the allocation the guard reads, so a skip on a non-incremental check
/// always warns; a warning can be a false alarm (the peak came later, or
/// from earlier queries). Missed: an incremental check that z3 hands back
/// to its tactic when the incremental solver gives up (z3's
/// combined_solver.cpp, use_solver1_when_undef); the guard runs there too.
void z3NoteTacticSatCheck(uint64_t peakMb);

/// Test hook (sea-vc --z3-plant-error): an invalid z3 API call on \p ctx
void plantZ3Error(Z3_context ctx);

} // namespace sea

#endif // SEA_EXPR_SMT_Z3ERROR_H
