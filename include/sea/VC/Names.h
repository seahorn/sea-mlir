// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- Names.h - solver names for values and blocks -------------*- C++ -*-===//
//
// The names of VC symbols. A value or block is named exactly as `sea-opt
// --mlir-use-nameloc-as-prefix` prints it (`%x`, `%x_0`, `%12`, `^bb3`), so
// dumps, traces and the printed program agree. NameLoc locations are the name
// hints; MLIR's AsmState makes them unique per program. Nondet results are
// named by their site and its context (`nd.<site>`, `nd.<site>.<ctx...>` for
// an unrolled copy: `nd.7.3.0`; sea::siteKey), the stable key for replay.
// Every VC symbol made from a site (sea.nondet, sea.mem.nondet, the fresh
// array of sea.memhavoc) takes its name from nondetName: two contexts of
// one site must never share a symbol.
//
// The sigils keep the three kinds of names apart: `%` values, `^` blocks,
// `nd.` nondets.
//
//===----------------------------------------------------------------------===//

#ifndef SEA_VC_NAMES_H
#define SEA_VC_NAMES_H

#include "sea/Dialect/Sea/SeaOps.h"

#include "mlir/IR/AsmState.h"
#include "llvm/ADT/DenseMap.h"

namespace sea {

/// `nd.<siteKey>`: the VC name of the input a site op makes.
std::string nondetName(NondetSiteOpInterface op);

class ValueNames {
public:
  explicit ValueNames(ProgramOp program);

  mlir::StringAttr name(mlir::Value v);
  mlir::StringAttr name(mlir::Block *b);

private:
  mlir::MLIRContext *ctx;
  mlir::AsmState state;
  llvm::DenseMap<mlir::Value, mlir::StringAttr> values;
  llvm::DenseMap<mlir::Block *, mlir::StringAttr> blocks;
};

} // namespace sea

#endif // SEA_VC_NAMES_H
