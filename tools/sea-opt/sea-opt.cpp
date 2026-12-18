// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- sea-opt.cpp - sea optimizer driver -----------------------*- C++ -*-===//

#include "mlir/Bytecode/BytecodeReader.h"
#include "mlir/IR/DialectRegistry.h"
#include "mlir/Pass/Pass.h"
#include "mlir/Pass/PassInstrumentation.h"
#include "mlir/Pass/PassManager.h"
#include "mlir/Support/FileUtilities.h"
#include "mlir/Tools/mlir-opt/MlirOptMain.h"
#include "mlir/Transforms/Passes.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/InitLLVM.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/SourceMgr.h"
#include "llvm/Support/ToolOutputFile.h"
#include "llvm/Support/raw_ostream.h"

#include "sea/Dialect/Sea/SeaDialect.h"
#include "sea/Dialect/SeaImp/SeaImpDialect.h"
#include "sea/Interp/ParseInput.h"
#include "sea/Reduce/Reduce.h"
#include "sea/Support/AgentGuide.h"
#include "sea/Support/Diag.h"
#include "sea/Support/Log.h"
#include "sea/Support/Version.h"
#include "sea/Transforms/Passes.h"
#include "sea/Transforms/SummarizeLoops.h"

static const char *const agentGuide = R"(sea-opt agent guide (plain, terse)

WHAT: the mlir-opt driver for the sea dialect (and seaimp, the variables
lowered to sea): parse, verify, print, and run passes on sea programs.

WHY BEAT MANUAL: the verifier checks what eyeballing misses (types of
block arguments, unique nondet sites, cast widths, terminators). Printing
through sea-opt gives the canonical form to diff against.

TYPICAL:
  sea-opt p.mlir                          # parse + verify + print
  sea-opt p.mlir --mlir-print-op-generic  # generic form (stable, simple)
  sea-opt p.mlir -split-input-file -verify-diagnostics  # negative tests
  sea-opt p.mlir --canonicalize --cse     # upstream passes work on sea
  sea-opt p.mlir --sccp                   # fold constants: pure ops on
                                          #   constants -> sea.const (values
                                          #   by evalPureOp); nsw/nuw ops,
                                          #   nondets, memory, pointers stay
  sea-opt p.mlir --sea-place-static       # abstract pointers -> addresses
  sea-opt p.mlir --sea-expand-intrinsics  # umin, bswap, fshl, uaddo.. -> core ops
  sea-opt p.mlir --sea-scalarize-structs  # struct values -> their leaves
  sea-opt p.mlir --sea-expand-memset      # symbolic-length memset -> bounded
                                          #   store chain + assume(n <= 16)
  sea-opt p.mlir --sea-expand-mem-fill    # sea.mem.fill -> one store per cell
                                          #   (cell type of the memory; the
                                          #   VC refuses a fill: vc.mem-fill,
                                          #   but under --seam a byte-memory
                                          #   fill is the mfill term);
                                          #   =keep-bytes=true keeps byte-
                                          #   memory fills (sea-vc --seam),
                                          #   counters in sea.expand_mem_fill
  sea-opt p.mlir --pass-pipeline='builtin.module(sea.program(sea-wrap-flags{mode=assume}))'
                                          # nsw/nuw promises -> assume|assert|drop
  sea-opt p.mlir --sea-widen-memory="k=8 report=true"
                                          # byte memories: per memory, the
                                          #   largest word size <= k (k, k/2,
                                          #   ..., 2) its accesses allow;
                                          #   per-class=false gives k only;
                                          #   counters in sea.widen_memory;
                                          #   report: why each memory widened
                                          #   or not (run sccp first)
  sea-opt p.mlir --sea-apply-tracking     # sea.tracking_on/off markers (at
                                          #   dominating positions) -> `tracked`
                                          #   on the updates between them
  sea-opt p.mlir --sea-lower-tracking     # is_modified / reset_modified /
                                          #   tracked -> a shadow memory chain
                                          #   keyed by sea.ptr.base
  sea-opt p.mlir --sea-lower-fat-pointers # pointer offset / object size as
                                          #   explicit companions (also in
                                          #   pointer-holding memory); then
                                          #   ptr.base / dereferenceable place
  sea-opt p.mlir --sea-print-strengthen --mlir-print-debuginfo
                                          # weak prints (names) -> strong
                                          #   (SSA operands, kept alive);
                                          #   --sea-print-weaken: back.
                                          #   Print names live in locations:
                                          #   keep --mlir-print-debuginfo
                                          #   (docs/design/Print.md)
  sea-opt p.mlir --sea-merge-asserts      # every assert -> one exit block
                                          #   (BMC form); warns
                                          #   fold.assert-false for a
                                          #   constant-0 assert but SeaHorn's
                                          #   unlocated error marker
                                          #   (report=false: no warning)
  sea-opt p.mlir --sea-lower-seaimp       # seaimp variables (var / get / set)
                                          #   -> SSA values and block
                                          #   arguments (Mem2Reg); a read
                                          #   before any set = sea.nondet
                                          #   "<name>" [<site>] of the var
                                          #   (memories: sea.mem.nondet, or
                                          #   sea.mem.const %v for
                                          #   `seaimp.var "m" init %v`;
                                          #   pointers: null); region ops
                                          #   (seaimp.load / store / memset
                                          #   / memmove / memhavoc / mem.fill
                                          #   / is_modified / reset_modified
                                          #   / print.mem / alloca / malloc
                                          #   / global) -> the sea op on the
                                          #   chain; no get / set of a
                                          #   memory variable (verifier);
                                          #   sea-run needs this first
                                          #   (docs/design/SeaImp.md)
  sea-opt p.mlir --sea-erase-mem-ssa      # the program's one memory chain ->
                                          #   seaimp region %mem (inverse of
                                          #   the above); errors
                                          #   erase-mem-ssa.non-linear (an
                                          #   earlier version used, two
                                          #   memory block arguments),
                                          #   .regions (several memories),
                                          #   .unsupported (the memory does
                                          #   not start at one root in the
                                          #   entry block: a second root,
                                          #   none, a sea.mem.const of a
                                          #   non-constant); a sea.mem.const
                                          #   root -> `seaimp.var "mem" init
                                          #   %v`; sea.mem.fill ->
                                          #   seaimp.mem.fill
  sea-opt p.mlir --sea-promote-allocas --sea-lower-seaimp
                                          # private stack cells (whole
                                          #   integer loads / stores at
                                          #   constant offsets, no escape)
                                          #   -> seaimp.var per slot -> SSA;
                                          #   kept: warning
                                          #   promote.kept-<reason> (array
                                          #   reasons: --log=promote.kept-
                                          #   array:2 only); lines
                                          #   promote: / promote.kept: on
                                          #   stderr; before sea-lcssa +
                                          #   sea-lift-loops for the loop
                                          #   rules (docs/design/
                                          #   PromoteAllocas.md)
  sea-opt p.mlir --sea-isolate-allocas --sea-lower-seaimp
                                          # private stack objects (any
                                          #   integer loads / stores, no
                                          #   escape) -> a memory of their
                                          #   own each; symbolic offsets
                                          #   with symbolic-offsets=true;
                                          #   kept: isolate.kept-<reason>
                                          #   (array reasons: log only);
                                          #   lines isolate: /
                                          #   isolate.kept: on stderr
                                          #   (PromoteAllocas.md, 6)
  sea-opt p.mlir --sea-dump-loops=format=wto -o /dev/null
                                          # each program's weak topological
                                          #   order (wto.* key: value lines
                                          #   on stderr; "format=wto
                                          #   edges=true": each edge's
                                          #   feedback / exits / entries;
                                          #   docs/design/Unroll.md)
  sea-opt p.mlir --sea-vc-lower           # what sea-vc --lower runs (placed input)
  sea-opt p.mlir --sea-vc-lower='reach=true'
                                          # what sea-vc --lower --reach runs:
                                          #   no sea-assume-fold, no
                                          #   sea-prune-edges (exact for the
                                          #   safety query only; with
                                          #   reach-fold-facts=true: as
                                          #   --reach-fold-facts); fuzz this
                                          #   with sea-vc --reach=blocks ids
  sea-opt p.mlir --sea-vc-lower='prune-edges=false'
                                          # without sea-prune-edges
                                          #   (--lower-disable=prune-edges)
  sea-opt p.mlir --pass-pipeline='builtin.module(sea-vc-lower{fold=false})'
                                          # the same without sccp (keeps every
                                          #   op's location)
  sea-opt p.mlir --pass-pipeline='builtin.module(sea.program(sea-place-static{symbolic-size=assert}))'
  sea-opt --help                          # all passes and flags

OUTPUT: the module on stdout; diagnostics on stderr as
`<file>:<line>:<col>: error: <message>`. sea-dump-loops{format=wto} writes
its wto.* lines to stderr, sea-promote-allocas its promote: lines,
sea-isolate-allocas its isolate: lines.

LOCATIONS: a name-only location, loc("a"), gets its op's position in the
input file before the first pass, as sea-vc reads it: loc("a"("f.mlir":7:3))
(docs/reference/output-formats.md, "Locations"); keep
--mlir-print-debuginfo (or --emit-bytecode) so a file sea-opt writes keeps
it. Parse and verifier diagnostics come before it. An empty pipeline gets
the pass sea-input-positions ("sea-opt input step" in IR dumps and
timings), which changes nothing itself. Not filled: bytecode input, an
empty pipeline with --mlir-very-unsafe-disable-verifier-on-parsing, and a
module with a dense_resource attribute (warning opt.input-positions).

STATUS CODES: 0 ok; 1 parse, verify or pass failure.
)";

namespace {
/// The input as MlirOptMain splits it: the chunks between the split
/// markers (the whole input without --split-input-file).
struct InputChunks {
  llvm::MemoryBufferRef input;
  std::vector<llvm::StringRef> chunks;
  /// the chunk after the last one MlirOptMain parsed (it runs them in
  /// order); used only when the module's location does not name its chunk
  size_t next = 0;

  /// The chunk `top` was parsed from: the one holding the position of
  /// `top`'s location in the input (the container MlirOptMain makes is
  /// located at its chunk's start, the input's first chunk at 0:0; an
  /// explicit module at its own position), else `next`.
  size_t chunkOf(mlir::Operation *top) const {
    auto f = llvm::dyn_cast<mlir::FileLineColLoc>(top->getLoc());
    if (!f || f.getFilename() != input.getBufferIdentifier())
      return next;
    if (f.getLine() == 0)
      return 0;
    llvm::SourceMgr sm;
    sm.AddNewSourceBuffer(llvm::MemoryBuffer::getMemBuffer(
                              input, /*RequiresNullTerminator=*/false),
                          llvm::SMLoc());
    auto pos = std::make_pair(f.getLine(), f.getColumn());
    for (size_t i = chunks.size(); i-- > 0;) {
      auto start =
          sm.getLineAndColumn(llvm::SMLoc::getFromPointer(chunks[i].data()));
      if (start <= pos)
        return i;
    }
    return next;
  }
};

/// The parsed module `top` gets the positions of its name-only locations,
/// as sea-vc gives them (sea::copyInputPositions,
/// include/sea/Interp/ParseInput.h), from the chunk of the input it was
/// parsed from.
void fillInput(InputChunks &in, mlir::Operation *top) {
  size_t i = in.chunkOf(top);
  if (i < in.chunks.size()) {
    in.next = i + 1;
    if (mlir::succeeded(sea::copyInputPositions(top, in.input, in.chunks[i])))
      return;
  }
  sea::diag::warn("opt.input-positions",
                  "sea-opt: the parsed module does not pair with its "
                  "chunk of the input: its name-only locations keep no "
                  "position",
                  top->getLoc());
}

/// fillInput before the pipeline's first pass runs (the textual pipeline
/// replaces the pass manager's passes, so it is no pass of it).
class InputPositions : public mlir::PassInstrumentation {
public:
  explicit InputPositions(InputChunks *in) : in(in) {}
  void runBeforePass(mlir::Pass *, mlir::Operation *op) override {
    if (done || op->getParentOp())
      return;
    done = true;
    fillInput(*in, op);
  }

private:
  InputChunks *in;
  bool done = false;
};

/// The pass sea-opt adds to an empty pipeline, so that fillInput runs
/// (MlirOptMain has no other hook between parsing and printing): it
/// changes nothing itself, InputPositions fills before it; all analyses
/// preserved, so the pass manager does not verify after it. It shows in
/// IR dumps and timings under the name "sea-opt input step" (reproducers
/// use its argument); registered, so that a reproducer naming it replays.
class InputPositionsPass
    : public mlir::PassWrapper<InputPositionsPass, mlir::OperationPass<>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(InputPositionsPass)

  llvm::StringRef getName() const final { return "sea-opt input step"; }
  llvm::StringRef getArgument() const final { return "sea-input-positions"; }
  llvm::StringRef getDescription() const final {
    return "sea-opt's input step, added to an empty pipeline: the positions "
           "of name-only locations (filled before the first pass of any "
           "pipeline; the pass itself changes nothing)";
  }
  void runOnOperation() override { markAllAnalysesPreserved(); }
};
} // namespace

int main(int argc, char **argv) {
  for (int i = 1; i < argc; ++i)
    if (llvm::StringRef(argv[i]) == "--agent" ||
        llvm::StringRef(argv[i]) == "-agent") {
      sea::printAgentGuide(llvm::outs(), agentGuide, argv[0]);
      return 0;
    }
  sea::log::init(); // SEA_LOG / SEA_LOG_FILE, before --log
  sea::setVersionPrinter("sea-opt");
  mlir::registerTransformsPasses();
  sea::registerPasses();
  sea::registerReducePasses();
  mlir::PassRegistration<InputPositionsPass>();
  struct Summary {
    ~Summary() { sea::diag::printSummary(); }
  } summary;

  mlir::DialectRegistry registry;
  registry.insert<sea::SeaDialect, sea::imp::SeaImpDialect>();
  // sea-summarize-loops{manifest=} needs locations in the output: bytecode
  // keeps them (the driver's parsed --emit-bytecode value)
  sea::setBytecodeOutputQuery([] {
    return mlir::MlirOptMainConfig::createFromCLOptions().shouldEmitBytecode();
  });

  // MlirOptMain(argc, argv, ...) with the input kept: the parsed module
  // gets the positions sea-vc gives (InputPositions)
  auto [inputFilename, outputFilename] = mlir::registerAndParseCLIOptions(
      argc, argv, "sea optimizer driver\n", registry);
  llvm::InitLLVM y(argc, argv);
  mlir::MlirOptMainConfig config =
      mlir::MlirOptMainConfig::createFromCLOptions();
  std::string errorMessage;
  std::unique_ptr<llvm::MemoryBuffer> file =
      mlir::openInputFile(inputFilename, &errorMessage);
  if (!file) {
    llvm::errs() << errorMessage << "\n";
    return 1;
  }
  std::unique_ptr<llvm::ToolOutputFile> output =
      mlir::openOutputFile(outputFilename, &errorMessage);
  if (!output) {
    llvm::errs() << errorMessage << "\n";
    return 1;
  }
  // bytecode carries no source positions: nothing to fill
  InputChunks chunks{file->getMemBufferRef(), {}, 0};
  if (!mlir::isBytecode(*file)) {
    llvm::StringRef text = file->getBuffer();
    llvm::StringRef marker = config.inputSplitMarker();
    if (marker.empty()) {
      chunks.chunks.push_back(text);
    } else {
      // the split MlirOptMain makes (mlir::splitAndProcessBuffer) at full
      // markers; a near miss joins two chunks there and here
      llvm::SmallVector<llvm::StringRef> parts;
      text.split(parts, marker);
      chunks.chunks.assign(parts.begin(), parts.end());
    }
    mlir::MlirOptMainConfig base = config;
    config.setPassPipelineSetupFn([base, &chunks](mlir::PassManager &pm) {
      if (mlir::failed(base.setupPassPipeline(pm)))
        return mlir::failure();
      // without verification on parsing, an empty pipeline stays empty (the
      // printer then verifies and falls back to the generic form): no fill
      if (pm.size() == 0 && base.shouldVerifyOnParsing())
        pm.addPass(std::make_unique<InputPositionsPass>());
      pm.addInstrumentation(std::make_unique<InputPositions>(&chunks));
      return mlir::success();
    });
  }
  if (mlir::failed(
          mlir::MlirOptMain(output->os(), std::move(file), registry, config)))
    return 1;
  output->keep();
  return 0;
}
