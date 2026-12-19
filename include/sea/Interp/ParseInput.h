// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- ParseInput.h - parse a program, keeping positions of names -*- C++
//-*-===//
//
// The MLIR parser turns `loc("name")` into a NameLoc over an unknown
// location: the op's position in the .mlir file is lost. Reports of a run
// (assert-at, assert-op, print at=) show a name together with a position,
// so the tools parse through one rule (fillPositions), which gives
// every name-only location of an op or block argument its .mlir position
// as the child: loc("name") on line 7, column 3 becomes
// loc("name"("<file>":7:3)) (also at the bottom of a chain of names,
// loc("a"("b"))). A fused location without a file position (a producer's
// link as metadata, loc(fused<"llvm @f %bb #3">[])) gets the position as
// an element: loc(fused<"llvm @f %bb #3">["<file>":7:3]). Names (VC
// symbols, weak print references) do not change. sea-vc, sea-run and
// sea-link read through parseInputFile; sea-opt applies the rule to the
// module MlirOptMain parsed, before its first pass (copyInputPositions),
// so a module sea-opt writes with --mlir-print-debuginfo or as bytecode
// keeps the positions a reader of its input would see.
//
//===----------------------------------------------------------------------===//

#ifndef SEA_INTERP_PARSEINPUT_H
#define SEA_INTERP_PARSEINPUT_H

#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/OwningOpRef.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/MemoryBufferRef.h"

#include <map>
#include <string>
#include <vector>

namespace mlir {
class AsmParserState;
} // namespace mlir
namespace llvm {
class SourceMgr;
} // namespace llvm

namespace sea {

/// What a textual name of the input (`%v25`, `%x#1`, `^bb3`) named when it
/// was parsed. The parser drops these names (the VC's names come from
/// NameLocs and MLIR's numbering, sea/VC/Names.h), so an error about a
/// name the lowered program does not have looks them up here.
struct InputName {
  /// The sea.program it is in (its symbol name).
  std::string program;
  /// `<op> <type>` of a value, `block` of a block.
  std::string what;
  /// The value's location; a block's: its first op's.
  mlir::Location loc;
};

/// The names to look up while parsing (`names`) and what each named
/// (`found`, one entry per definition: a name can be defined in several
/// programs). `parsed` is false when the input had no text names to look
/// up (bytecode).
struct InputNameQuery {
  std::vector<std::string> names;
  std::multimap<std::string, InputName> found;
  bool parsed = false;
};

/// Parses `filename` ("-": stdin) as parseSourceFile<ModuleOp> does, then
/// gives each name-only or position-less fused location its .mlir
/// position (see above). Null on
/// error (reported through the context's diagnostics). With `query`, also
/// records what each of its names named (before any pass).
/// Also null when checkTopLevelOps fails. `verify` = false skips the
/// verifier (the caller verifies later: a module whose calls name macros
/// of a side file linked after parsing, sea::linkFiles).
mlir::OwningOpRef<mlir::ModuleOp>
parseInputFile(llvm::StringRef filename, mlir::MLIRContext *context,
               InputNameQuery *query = nullptr, bool verify = true);

/// Gives the ops and block arguments the parser defined (`state`, over
/// the text of `sm`) their positions, as parseInputFile does (see above).
/// The rule is withPosition (ParseInput.cpp): parseInputFile uses it
/// through this function, copyInputPositions directly.
void fillPositions(const mlir::AsmParserState &state,
                   const llvm::SourceMgr &sm);

/// sea-opt's side of the rule: `top`, the op MlirOptMain parsed from
/// `chunk` (a part of `input`, the whole input without
/// --split-input-file), gets the positions fillPositions gives. Success at
/// once when no location of `top` needs one; else parses the chunk again in
/// `top`'s context, quietly, and pairs its ops and block arguments with
/// `top`'s in pre-order (same names, locations, attributes, properties,
/// operand counts, result and argument types, shape; attributes and types
/// up to the identity of distinct attributes, which pair one to one by
/// what they reference; `top` keeps its own); failure, `top` unchanged,
/// when the chunk does not parse or does not pair up (another chunk, a
/// pass ran before, or a dense_resource blob, renamed by the second
/// parse).
mlir::LogicalResult copyInputPositions(mlir::Operation *top,
                                       llvm::MemoryBufferRef input,
                                       llvm::StringRef chunk);

/// The ops of \p module's body are `sea.program` and `sea.func` only (the
/// tools select programs and skip macros; anything else would be skipped
/// in silence): error `input.top-level-op` otherwise.
mlir::LogicalResult checkTopLevelOps(mlir::ModuleOp module);

/// Refuses a module with a sea.call of a sea.func declaration left without
/// a definition, anywhere in it (every program and macro; one rule for
/// every tool, docs/design/PureFunctions.md, section 4, "Declarations"):
/// error `kind` (call.undefined in sea-inline-calls,
/// interp.call-undefined in sea-run and the interpreter) at the call.
/// \p ufDefined: the calls of a `sea.uf` declaration pass
/// (sea-inline-calls keeps them; the interpreter asks its source at the
/// call); otherwise one is refused as a function with a model only.
mlir::LogicalResult checkUndefinedCalls(mlir::Operation *module,
                                        llvm::StringRef kind,
                                        bool ufDefined = false);

} // namespace sea

#endif // SEA_INTERP_PARSEINPUT_H
