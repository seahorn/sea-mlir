// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- ParseInput.cpp - parse a program, keeping positions of names -------===//
//
// See ParseInput.h.
//
//===----------------------------------------------------------------------===//

#include "sea/Interp/ParseInput.h"

#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Interp/Interpreter.h"
#include "sea/Support/Diag.h"

#include "mlir/AsmParser/AsmParser.h"
#include "mlir/AsmParser/AsmParserState.h"
#include "mlir/Bytecode/BytecodeReader.h"
#include "mlir/IR/Diagnostics.h"
#include "mlir/Parser/Parser.h"
#include "mlir/Support/FileUtilities.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/SourceMgr.h"
#include "llvm/Support/raw_ostream.h"

#include <set>

using namespace mlir;

namespace sea {

/// The position `at` of `sm`'s main buffer.
static FileLineColLoc positionOf(MLIRContext *ctx, const llvm::SourceMgr &sm,
                                 llvm::SMLoc at) {
  auto [line, col] = sm.getLineAndColumn(at);
  StringRef file =
      sm.getMemoryBuffer(sm.getMainFileID())->getBufferIdentifier();
  return FileLineColLoc::get(ctx, file, line, col);
}

/// `loc` with the position `at` of `sm`'s main buffer where it has none:
/// in place of the unknown location at the bottom of a chain of names
/// (loc("a"), loc("a"("b"))), and added to a fused location without a
/// file position (loc(fused<"llvm @f %bb #3">[]), whose metadata is not a
/// position; its elements first get theirs: fused<"m">["a"] ->
/// fused<"m">["a"(pos)]); else `loc`.
static Location withPosition(Location loc, const llvm::SourceMgr &sm,
                             llvm::SMLoc at) {
  if (!at.isValid())
    return loc;
  if (auto f = dyn_cast<FusedLoc>(loc)) {
    if (fileLocOf(loc))
      return loc;
    SmallVector<Location> locs;
    for (Location l : f.getLocations())
      locs.push_back(withPosition(l, sm, at));
    Location r = FusedLoc::get(locs, f.getMetadata(), loc.getContext());
    if (fileLocOf(r))
      return r;
    locs.push_back(positionOf(loc.getContext(), sm, at));
    return FusedLoc::get(locs, f.getMetadata(), loc.getContext());
  }
  auto n = dyn_cast<NameLoc>(loc);
  if (!n)
    return loc;
  Location child = n.getChildLoc();
  if (isa<UnknownLoc>(child))
    child = positionOf(loc.getContext(), sm, at);
  else
    child = withPosition(child, sm, at);
  return child == n.getChildLoc() ? loc : NameLoc::get(n.getName(), child);
}

/// Whether withPosition changes `loc` (for a valid position): a chain of
/// names over the unknown location, or a fused location without a file
/// position, at the top or under names.
static bool needsPosition(Location loc) {
  if (isa<FusedLoc>(loc))
    return !fileLocOf(loc);
  auto n = dyn_cast<NameLoc>(loc);
  if (!n)
    return false;
  return isa<UnknownLoc>(n.getChildLoc()) || needsPosition(n.getChildLoc());
}

void fillPositions(const AsmParserState &state, const llvm::SourceMgr &sm) {
  for (const AsmParserState::OperationDefinition &def : state.getOpDefs())
    def.op->setLoc(withPosition(def.op->getLoc(), sm, def.loc.Start));
  for (const AsmParserState::BlockDefinition &def : state.getBlockDefs())
    for (auto [arg, adef] : llvm::zip(def.block->getArguments(), def.arguments))
      arg.setLoc(withPosition(arg.getLoc(), sm, adef.loc.Start));
}

/// Appends `a` and `b` and the ops nested in them pairwise to `ops`, in
/// pre-order, their blocks' arguments to `args`; false when the two differ
/// in shape (regions, blocks, operand and result counts), op name,
/// location, attributes (the discardable dictionary and the properties),
/// result types or block argument types and locations.
static bool pairUp(Operation *a, Operation *b,
                   SmallVectorImpl<std::pair<Operation *, Operation *>> &ops,
                   SmallVectorImpl<std::pair<Value, Value>> &args) {
  if (a->getName() != b->getName() || a->getLoc() != b->getLoc() ||
      a->getNumRegions() != b->getNumRegions() ||
      a->getNumOperands() != b->getNumOperands() ||
      a->getResultTypes() != b->getResultTypes() ||
      a->getRawDictionaryAttrs() != b->getRawDictionaryAttrs() ||
      a->getPropertiesAsAttribute() != b->getPropertiesAsAttribute())
    return false;
  ops.push_back({a, b});
  for (auto [ra, rb] : llvm::zip(a->getRegions(), b->getRegions())) {
    if (ra.getBlocks().size() != rb.getBlocks().size())
      return false;
    for (auto [ba, bb] : llvm::zip(ra, rb)) {
      if (ba.getNumArguments() != bb.getNumArguments() ||
          ba.getOperations().size() != bb.getOperations().size())
        return false;
      for (auto [x, y] : llvm::zip(ba.getArguments(), bb.getArguments())) {
        if (x.getType() != y.getType() || x.getLoc() != y.getLoc())
          return false;
        args.push_back({x, y});
      }
      for (auto [x, y] : llvm::zip(ba, bb))
        if (!pairUp(&x, &y, ops, args))
          return false;
    }
  }
  return true;
}

LogicalResult copyInputPositions(Operation *top, llvm::MemoryBufferRef input,
                                 StringRef chunk) {
  MLIRContext *ctx = top->getContext();
  // nothing to fill: no second parse
  bool needed = false;
  top->walk([&](Operation *op) {
    needed = needsPosition(op->getLoc());
    for (Region &r : op->getRegions())
      for (Block &b : r)
        for (BlockArgument arg : b.getArguments())
          needed = needed || needsPosition(arg.getLoc());
    return needed ? WalkResult::interrupt() : WalkResult::advance();
  });
  if (!needed)
    return success();
  // as MlirOptMain's processBuffer: the input first (it names the file and
  // counts the lines), the chunk last (the lexer reads it)
  llvm::SourceMgr sm;
  sm.AddNewSourceBuffer(
      llvm::MemoryBuffer::getMemBuffer(input, /*RequiresNullTerminator=*/false),
      llvm::SMLoc());
  sm.AddNewSourceBuffer(
      llvm::MemoryBuffer::getMemBuffer(
          llvm::MemoryBufferRef(chunk, input.getBufferIdentifier()),
          /*RequiresNullTerminator=*/false),
      llvm::SMLoc());
  Block block;
  AsmParserState state;
  {
    // the driver parsed this text already and reported its errors
    ScopedDiagnosticHandler quiet(ctx, [](Diagnostic &) { return success(); });
    ParserConfig config(ctx, /*verifyAfterParse=*/false);
    if (failed(parseAsmSourceFile(sm, &block, config, &state)))
      return failure();
  }
  SmallVector<std::pair<Operation *, Operation *>> ops;
  SmallVector<std::pair<Value, Value>> args;
  // the parsed op is the chunk's one op (an explicit module), else the
  // container the driver made around its ops
  bool same = block.getOperations().size() == 1 &&
              pairUp(&block.front(), top, ops, args);
  if (!same) {
    ops.clear();
    args.clear();
    if (top->getNumRegions() != 1 || !top->getRegion(0).hasOneBlock())
      return failure();
    Block &body = top->getRegion(0).front();
    if (body.getOperations().size() != block.getOperations().size())
      return failure();
    for (auto [x, y] : llvm::zip(block, body))
      if (!pairUp(&x, &y, ops, args))
        return failure();
  }
  fillPositions(state, sm);
  for (auto [from, to] : ops)
    to->setLoc(from->getLoc());
  for (auto [from, to] : args)
    to.setLoc(from.getLoc());
  return success();
}

/// The program `op` is or is in, by symbol name ("" outside one).
static std::string programOf(Operation *op) {
  auto p = !op                  ? ProgramOp()
           : isa<ProgramOp>(op) ? cast<ProgramOp>(op)
                                : op->getParentOfType<ProgramOp>();
  // null-safe: with --link the module is not verified yet (no sym_name)
  if (!p)
    return std::string();
  auto name = p->getAttrOfType<StringAttr>(SymbolTable::getSymbolAttrName());
  return name ? name.getValue().str() : std::string();
}

/// `<op> <type>`.
static std::string describeValue(Value v) {
  std::string text;
  llvm::raw_string_ostream os(text);
  if (Operation *def = v.getDefiningOp())
    os << def->getName().getStringRef();
  else
    os << "block-arg";
  os << " " << v.getType();
  return text;
}

/// Fills `query` from the parser's state: each definition of a name the
/// query asks for. Run after the positions are set (the locations are the
/// ones the lowered program's ops start from).
static void lookUpNames(const AsmParserState &state, InputNameQuery &query) {
  query.parsed = true;
  if (query.names.empty())
    return;
  std::set<std::string> wanted(query.names.begin(), query.names.end());
  auto text = [](llvm::SMRange r) {
    return std::string(r.Start.getPointer(),
                       r.End.getPointer() - r.Start.getPointer());
  };
  // `what` is called only for a wanted name (type printing is not free)
  auto add = [&](const std::string &name, Operation *in, auto what,
                 Location loc) {
    if (wanted.count(name))
      query.found.insert({name, {programOf(in), what(), loc}});
  };
  for (const AsmParserState::OperationDefinition &def : state.getOpDefs()) {
    Operation *op = def.op;
    const auto &groups = def.resultGroups;
    for (size_t g = 0; g < groups.size(); ++g) {
      std::string base = text(groups[g].definition.loc);
      unsigned begin = groups[g].startIndex;
      unsigned end = g + 1 < groups.size() ? groups[g + 1].startIndex
                                           : op->getNumResults();
      for (unsigned i = begin; i < end; ++i) {
        std::string name =
            end - begin == 1 ? base : base + "#" + std::to_string(i - begin);
        Value r = op->getResult(i);
        add(name, op, [&] { return describeValue(r); }, op->getLoc());
      }
    }
  }
  for (const AsmParserState::BlockDefinition &def : state.getBlockDefs()) {
    Block *b = def.block;
    Operation *parent = b->getParentOp();
    if (def.definition.loc.isValid() && !b->empty())
      add(
          text(def.definition.loc), parent, [] { return std::string("block"); },
          b->front().getLoc());
    for (auto ad : llvm::zip(b->getArguments(), def.arguments)) {
      mlir::BlockArgument arg = std::get<0>(ad);
      const auto &adef = std::get<1>(ad);
      add(
          text(adef.loc), parent, [&] { return describeValue(arg); },
          arg.getLoc());
    }
  }
}

OwningOpRef<ModuleOp> parseInputFile(StringRef filename, MLIRContext *context,
                                     InputNameQuery *query, bool verify) {
  std::string error;
  std::unique_ptr<llvm::MemoryBuffer> buf = openInputFile(filename, &error);
  if (!buf) {
    emitError(UnknownLoc::get(context)) << error;
    return nullptr;
  }
  ParserConfig config(context, verify);
  llvm::SourceMgr sm;
  sm.AddNewSourceBuffer(std::move(buf), llvm::SMLoc());
  // bytecode carries no source positions: the plain parser
  if (isBytecode(*sm.getMemoryBuffer(sm.getMainFileID()))) {
    OwningOpRef<ModuleOp> m = parseSourceFile<ModuleOp>(sm, config);
    if (m && failed(checkTopLevelOps(*m)))
      return nullptr;
    return m;
  }
  Location fileLoc = FileLineColLoc::get(
      context, sm.getMemoryBuffer(sm.getMainFileID())->getBufferIdentifier(), 0,
      0);
  Block block;
  AsmParserState state;
  if (failed(parseAsmSourceFile(sm, &block, config, &state)))
    return nullptr;
  fillPositions(state, sm);
  if (query)
    lookUpNames(state, *query);
  OwningOpRef<ModuleOp> module =
      mlir::detail::constructContainerOpForParserIfNecessary<ModuleOp>(
          &block, context, fileLoc);
  if (module && failed(checkTopLevelOps(*module)))
    return nullptr;
  return module;
}

LogicalResult checkUndefinedCalls(Operation *module, StringRef kind) {
  CallOp c = findUndefinedCall(module);
  if (!c)
    return success();
  diag::error(kind,
              "sea.call of @" + c.getCallee().str() +
                  ", a declaration without a definition (link one: "
                  "--link=<side file>; docs/design/PureFunctions.md)",
              c.getLoc());
  return failure();
}

LogicalResult checkTopLevelOps(ModuleOp module) {
  for (Operation &op : *module.getBody())
    if (!isa<ProgramOp, FuncOp, LemmaOp>(op)) {
      diag::error("input.top-level-op",
                  "'" + op.getName().getStringRef() +
                      "' at the top level: an input holds sea.program, "
                      "sea.func and sea.lemma ops only",
                  op.getLoc());
      return failure();
    }
  return success();
}

} // namespace sea
