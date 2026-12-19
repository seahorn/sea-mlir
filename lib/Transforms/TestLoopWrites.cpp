// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- TestLoopWrites.cpp - sea::loopWrites as text (a test pass) ---------===//
//
// sea-test-loop-writes: sea::loopWrites (include/sea/Transforms/
// LoopWrites.h) of every sea.loop of each program, outer loops first, as
// `key: value` lines on stderr (the module stays alone on stdout):
//
//   loop-writes.program: <name>
//   loop-writes.loop: <head id>         the first sea.block_ids entry of the
//                                       head, else #<n>: its position among
//                                       the program's loops
//   loop-writes.memory: s<k> | none     the written memory state component
//   loop-writes.other-written: s<k>,... with memory=<k>: the other memory
//                                       state components the body writes
//   loop-writes.base: x<k>              the `ins` pointer (with updates)
//   loop-writes.update: <op> offset=<term> length=<term> [from-state=no]
//   loop-writes.updates: <n>
//   loop-writes.exits: <e>,...          per sea.loop.exit in body order, the
//                                       operand that passes the written
//                                       chain, or `-`; `none`: no exit
//   loop-writes.refused: <kind>         instead of memory / base / updates
//
// Terms: s<k> / x<k> are the head's state / input arguments k, an integer
// is a constant, `^<block>.<j>` a block argument of the body (block by its
// position in the body), any other op `<name>(<operands>)` without the
// `sea.` prefix (icmp with its predicate), a memory operand `mem`. An
// offset is `c + scale*value + ...`, its value sign-extended (`sext64`)
// when narrower than 64 bits; terms deeper than 12 ops print as `...`.
// `offset-from=<sources>` / `length-from=<sources>` (comma-separated
// writeSourceNames): printed when the offset terms / the length reach
// something besides the head's arguments and constants
// (LoopWrite::offsetSources / lengthSources: a nondet site, a read of an
// unwritten or of the written memory).
//
// Option memory=<k>: the claimed memory of every loop (loopWrites'
// `claimed`; docs/design/LoopWriteRules.md, section 3, "The claimed
// memory"); none by default.
//
// A refusal is also an error of its kind (sea::diag::error), and the pass
// fails after reporting every loop. The program is read, not changed.
//
//===----------------------------------------------------------------------===//

#include "PassUtils.h"
#include "sea/Dialect/Sea/ShadowMemory.h"
#include "sea/Support/Diag.h"
#include "sea/Transforms/LoopWrites.h"

#include "mlir/IR/BuiltinOps.h"
#include "mlir/Pass/Pass.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/raw_ostream.h"

using namespace mlir;

namespace sea {
namespace {

class TermPrinter {
public:
  explicit TermPrinter(LoopOp loop) : loop(loop) {
    unsigned i = 0;
    for (Block &b : loop.getBody())
      blockIndex[&b] = i++;
  }

  std::string print(Value v, unsigned depth = 0) {
    std::string s;
    llvm::raw_string_ostream os(s);
    if (isa<MemType>(v.getType()))
      return "mem";
    if (depth > 12)
      return "...";
    if (auto a = dyn_cast<BlockArgument>(v)) {
      unsigned nIter = loop.getIterInit().size();
      if (a.getOwner() == &loop.getHead()) {
        if (a.getArgNumber() < nIter)
          os << "s" << a.getArgNumber();
        else
          os << "x" << a.getArgNumber() - nIter;
      } else {
        os << "^" << blockIndex.lookup(a.getOwner()) << "." << a.getArgNumber();
      }
      return s;
    }
    Operation *d = v.getDefiningOp();
    if (auto c = dyn_cast<ConstOp>(d)) {
      if (auto i = dyn_cast<IntegerAttr>(c.getValue())) {
        i.getValue().print(os, /*isSigned=*/true);
        return s;
      }
      if (auto f = dyn_cast<FloatAttr>(c.getValue())) {
        // a float constant (an operand of a sea.fp op in a term): its
        // attribute, `2.000000e+00 : f32`, never taken for an integer
        f.print(os);
        return s;
      }
    }
    StringRef name = d->getName().getStringRef();
    name.consume_front("sea.");
    os << name;
    if (auto cmp = dyn_cast<ICmpOp>(d))
      os << "." << stringifyICmpPredicate(cmp.getPredicate());
    if (isa<SExtOp, ZExtOp, TruncOp>(d))
      os << bitWidthOf(v.getType());
    os << "(";
    llvm::interleave(
        d->getOperands(), os, [&](Value o) { os << print(o, depth + 1); },
        ", ");
    os << ")";
    return s;
  }

  std::string offset(const LoopWrite &w) {
    std::string s;
    llvm::raw_string_ostream os(s);
    os << w.constant;
    for (const LoopWriteTerm &t : w.terms) {
      os << "+";
      if (t.scale != 1)
        os << t.scale << "*";
      if (bitWidthOf(t.value.getType()) < 64)
        os << "sext64(" << print(t.value) << ")";
      else
        os << print(t.value);
    }
    return s;
  }

  std::string length(const LoopWrite &w) {
    if (w.constantLength)
      return std::to_string(*w.constantLength);
    return print(w.length);
  }

private:
  LoopOp loop;
  llvm::DenseMap<Block *, unsigned> blockIndex;
};

class TestLoopWritesPass
    : public PassWrapper<TestLoopWritesPass, OperationPass<ModuleOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(TestLoopWritesPass)
  TestLoopWritesPass() = default;
  TestLoopWritesPass(const TestLoopWritesPass &other) : PassWrapper(other) {}
  StringRef getArgument() const final { return "sea-test-loop-writes"; }
  StringRef getDescription() const final {
    return "Test only: print sea::loopWrites of every sea.loop (stderr)";
  }
  Option<int> memory{*this, "memory",
                     llvm::cl::desc("the claimed memory's state index for "
                                    "every loop (-1: none)"),
                     llvm::cl::init(-1)};

  void runOnOperation() override {
    if (memory < -1) {
      getOperation().emitError("memory must be >= 0, or -1 for none");
      return signalPassFailure();
    }
    bool refused = false;
    llvm::raw_ostream &os = llvm::errs();
    for (ProgramOp program : getOperation().getOps<ProgramOp>()) {
      os << "loop-writes.program: " << program.getSymName() << "\n";
      MemoryRoles roles(program.getOperation());
      unsigned index = 0;
      program.walk<WalkOrder::PreOrder>([&](LoopOp loop) {
        os << "loop-writes.loop: ";
        ArrayAttr ids = blockIdsOf(&loop.getHead());
        StringAttr id =
            ids && !ids.empty() ? dyn_cast<StringAttr>(ids[0]) : StringAttr();
        if (id)
          os << id.getValue();
        else
          os << "#" << index;
        os << "\n";
        ++index;
        LoopWritesRefusal why;
        std::optional<unsigned> claim;
        if (memory >= 0)
          claim = unsigned(memory);
        std::optional<LoopWrites> lw = loopWrites(loop, roles, why, claim);
        if (!lw) {
          os << "loop-writes.refused: " << why.kind << "\n";
          diag::error(why.kind, why.message, why.at->getLoc());
          refused = true;
          return;
        }
        TermPrinter tp(loop);
        if (!lw->memory) {
          os << "loop-writes.memory: none\n";
        } else {
          os << "loop-writes.memory: s" << *lw->memory << "\n";
          if (!lw->otherWritten.empty()) {
            os << "loop-writes.other-written:";
            for (auto [j, k] : llvm::enumerate(lw->otherWritten))
              os << (j ? ",s" : " s") << k;
            os << "\n";
          }
          if (!lw->updates.empty())
            os << "loop-writes.base: x" << lw->base << "\n";
        }
        for (const LoopWrite &w : lw->updates) {
          StringRef name = w.op->getName().getStringRef();
          name.consume_front("sea.");
          os << "loop-writes.update: " << name << " offset=" << tp.offset(w)
             << " length=" << tp.length(w);
          const unsigned args = write_source::State | write_source::Invariant;
          if (w.offsetSources & ~args)
            os << " offset-from="
               << llvm::join(writeSourceNames(w.offsetSources), ",");
          if (w.lengthSources & ~args)
            os << " length-from="
               << llvm::join(writeSourceNames(w.lengthSources), ",");
          os << "\n";
        }
        os << "loop-writes.updates: " << lw->updates.size() << "\n";
        os << "loop-writes.exits:";
        if (lw->exits.empty())
          os << " none";
        for (auto [j, ex] : llvm::enumerate(lw->exits))
          os << (j ? "," : " ")
             << (ex.operand ? std::to_string(*ex.operand) : std::string("-"));
        os << "\n";
      });
    }
    if (refused)
      signalPassFailure();
  }
};

} // namespace

std::unique_ptr<Pass> createTestLoopWritesPass() {
  return std::make_unique<TestLoopWritesPass>();
}

} // namespace sea
