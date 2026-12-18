// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- PlaceStatic.cpp - static placement of objects ------------*- C++ -*-===//
//
// Lowers the abstract memory level (!sea.ptr) to the concrete one
// (!sea.addr) by placing every object at a constant address, as SeaHorn's
// static allocator does (lib/seahorn/BvOpSem2Allocators.cc, dev18 0cb925cd):
// functions from the text segment start (4 units each), then globals, then
// the heap; stack objects downwards from the stack top. An allocation whose
// size is not a constant gets `max-symbolic-size` units and an explicit
// sea.assume (or sea.assert) that its size fits: symbolic-size=assume marks
// counts it on the program (kSymbolicSizeBoundAttr: the answer rests on
// it, sea-vc reports assume.symbolic-size-bound), symbolic-size=assert makes it
// a premise assert (kPremiseAttr = "symbolic-size-bound": a failure is not
// the property's, sea-vc reports premise.failed), symbolic-size=refuse is an
// error. The object keeps its symbolic size for bounds (the fat-pointer size
// companion); the room matters only for placement (no overlap). The
// placement is recorded as sea.segment ops at the start of the entry block;
// a segment's result is the object's base address, and every use of the
// object becomes that result (plus sea.addr.add for offsets), not a
// numeral: the object stays visible to the VC (SeaM) while the interpreter
// and the default VC see its base.
//
// Contract.
//   Accepts: abstract programs without struct values (scalarize first) and
//     with each allocation op executed at most once (loop-free).
//   Produces: no !sea.ptr anywhere (checked: sea::isAbstract is false);
//     a sea.segment per placed object (its result replaces the object's
//     uses); segments do not overlap. Every object is followed by its
//     redzone (option redzone, sea-vc --place-redzone, at least 1 unit,
//     default 1, kPlaceRedzoneDefault): [base + room, base + room + redzone)
//     holds no other object and lies inside the address width (checked),
//     so the one-past-the-end address of an object is never the address of
//     another object or in it: a pointer's address and its object's bounds
//     identify the object (the address check of sea-lower-fat-pointers
//     ptr-meta-addr=check relies on it). The redzone is part of the address
//     space an object takes, so the largest object that fits shrinks by it;
//     an aligned slot holds room + redzone (with 1 unit the slots are the
//     ones before the redzone was a parameter: 2^s > room); in a file
//     (place-in) a gap smaller than the redzone is an error
//     (place.in-redzone). Every object has its own base: an
//     object of size 0 keeps size 0 in its segment but takes one unit of
//     address space, in every layout (no two segments share a base; C's
//     malloc(0) returns null or a unique pointer; a Rust zero-sized type or
//     dangling pointer is not a placed object here). Tool metadata keyed
//     by object identity (sea-lower-tracking's shadow cells at sea.ptr.base)
//     needs it (docs/design/SeaM-null.md, "Shadow memories"). The null pointer
//     is an object too (docs/design/SeaM-null.md): if the program has
//     sea.ptr.null, a segment "null" (kind null, base 0, size 0) whose result
//     replaces every sea.ptr.null; its value is 0, as the numeral was. Only
//     sea.ptr.null is null: an integer 0 cast to a pointer stays a number.
//   Errors: place.struct, place.shadow-unlowered (a pointer-indexed shadow
//     memory sea-lower-shadow did not mark of the per-object form:
//     sea-lower-shadow first),
//     place.reuse-unimplemented, and the size and
//     layout errors below.
//
// External placement (place-in / place-out, sea-vc --place-in /
// --place-out): place-out writes the placement computed, one object per
// line, `name=<n> kind=<k> base=<hex> size=<n> align=<n>` (`#` comments).
// place-in takes the bases from such a file instead of computing them:
// the pass is still the allocator and checks them as it places (kind, size
// and align equal to the object's own, base aligned, inside the address
// width, null at 0 and nothing else there, no overlap); a violation is an
// error (place.in-*). An object of the program the file does not name is
// an error (place.in-unplaced): the file's writer must have every object
// of the reader (a pass that creates objects is not supported); objects of
// the file the program does not have are holes. Objects are matched by
// their segment names (<kind>.<key>, global.<name>, func.<name>,
// nondet.<key>, null; <key> = sea::siteKey, the site and the context of
// an unrolled copy: stack.4.2.0), unique in the program
// (place.duplicate-name). Two
// lowerings of one program that share a file place their common objects
// at the same bases (utils/cover-diff.py --level=1). With either file the
// module must hold one program (place.file-programs).
//
// Slots (slots=aligned, sea-vc --place-slots=aligned; the default; none:
// the plain rule, each object at its own align): every
// object but null owns one power-of-two slot. Its exponent s is the least
// s >= 1 with 2^s >= room + redzone (with the default redzone 1:
// bitwidth(max(room, 1)), the least s with 2^s > room, so the
// one-past-the-end address base + room is in the slot too), the slot is
// [base, base + 2^s) and base is a multiple of max(2^s, align). Order and
// windows are those of the layout (functions, globals, heap upwards, stack
// downwards; compact upwards from 1); a symbolic size takes its room
// (max-symbolic-size); null stays at 0, in no slot. If the slots do not fit
// (the address width, the stack window, or an align that is not a power of
// two), every object is placed by the plain rule instead, with the warning
// place.slots-fallback (all objects or none). The result is one placement
// under the same contract (own base, no overlap, aligned, in the width):
// nothing downstream reads the mode; a consumer that needs alignment reads
// it from the bases (expr::BaseRegistry::alignedTo / ownsSlot). Checked
// after placing (postcondition): each slot is aligned, no other object
// meets it. The program's kPlaceStatsAttr records counts read from the
// bases (sea-vc's place.* lines), not the rule: a place-in of the file a
// placement wrote makes the same program.
// place-in and the file format do not change: a file of an aligned
// placement is a file like any other; slots=aligned with place-in is an
// error (place.slots-place-in).
//
//===----------------------------------------------------------------------===//

#include "PassUtils.h"
#include "sea/Dialect/Sea/SeaOps.h"
#include "sea/Dialect/Sea/ShadowMemory.h"
#include "sea/Support/Diag.h"
#include "sea/Support/WriteFile.h"
#include "sea/Transforms/Passes.h"

#include "mlir/IR/Builders.h"
#include "mlir/Pass/Pass.h"
#include "mlir/Pass/PassManager.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Format.h"
#include "llvm/Support/MathExtras.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/raw_ostream.h"

#include <functional>

using namespace mlir;
using llvm::APInt;

namespace sea {
namespace {

// SeaHorn's layout constants (BvOpSem2Allocators.hh).
constexpr uint64_t kTextSegmentStart = 0x08048000;
constexpr uint64_t kMaxStackAddr = 0xC0000000;
constexpr uint64_t kMinStackAddr = kMaxStackAddr - 9437184;
// Every function gets this many units (SeaHorn's falloc).
constexpr uint64_t kFuncSize = 4;
// The null object's alignment: its base 0 is a multiple of anything.
constexpr uint64_t kNullAlign = uint64_t(1) << 62;

struct Object {
  Operation *op;     // the first op denoting the object (erased by step 2)
  Location loc;      // its location, kept for the segment op
  std::string name;  // segment name
  StringRef kind;    // stack, heap, global, func, null
  uint64_t room = 0; // units reserved
  uint64_t align = 1;
  bool symbolicSize = false;
  uint64_t base = 0;
  StringAttr label = {}; // the producer's label (alloca / malloc / global)
  uint64_t redzone = kPlaceRedzoneDefault; // free units after the room
};

class PlaceStaticPass
    : public PassWrapper<PlaceStaticPass, OperationPass<ProgramOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(PlaceStaticPass)

  PlaceStaticPass() = default;
  PlaceStaticPass(const PlaceStaticPass &other) : PassWrapper(other) {}
  explicit PlaceStaticPass(const PlaceFiles &files) {
    placeIn = files.in;
    placeOut = files.out;
    symbolicSize = files.symbolicSize;
    maxSymbolicSize = files.maxSymbolicSize;
    // only a value other than the default counts as given (sea-vc refuses
    // --place-slots with --place-in itself)
    if (files.slots != "aligned")
      slots = files.slots;
    redzone = files.redzone;
  }

  StringRef getArgument() const final { return "sea-place-static"; }
  StringRef getDescription() const final {
    return "Place every object at a constant address (abstract pointers to "
           "addresses) and record the segment map";
  }

  Option<uint64_t> maxSymbolicSize{
      *this, "max-symbolic-size",
      llvm::cl::desc("Units reserved for an allocation of non-constant size"),
      llvm::cl::init(kPlaceMaxSymbolicSize)};
  Option<std::string> symbolicSize{
      *this, "symbolic-size",
      llvm::cl::desc("How a non-constant size is bounded: assume, assert, "
                     "refuse"),
      llvm::cl::init("assume")};
  Option<std::string> layout{
      *this, "layout",
      llvm::cl::desc("seahorn (SeaHorn's segments; needs 32-bit or wider "
                     "pointers), compact (all objects upwards from 1), auto "
                     "(seahorn if it fits)"),
      llvm::cl::init("auto")};
  Option<std::string> slots{
      *this, "slots",
      llvm::cl::desc("aligned (default: each object owns a power-of-two "
                     "slot above its room, aligned to it; falls back to none "
                     "with a warning when it does not fit) or none (each "
                     "object at its own align)"),
      llvm::cl::init("aligned")};
  Option<uint64_t> redzone{
      *this, "redzone",
      llvm::cl::desc("Units of free address space after every object, at "
                     "least 1 (default 1): the one-past-the-end address of "
                     "an object is never in another object"),
      llvm::cl::init(kPlaceRedzoneDefault)};
  Option<bool> reuse{*this, "reuse",
                     llvm::cl::desc("Share space between objects with "
                                    "disjoint lifetimes (not implemented)"),
                     llvm::cl::init(false)};
  Option<std::string> placeIn{
      *this, "place-in",
      llvm::cl::desc("Take every object's base from this placement file "
                     "(written by place-out), checked; an object the file "
                     "does not name is an error"),
      llvm::cl::init("")};
  Option<std::string> placeOut{
      *this, "place-out",
      llvm::cl::desc("Write the placement to this file (one object per "
                     "line)"),
      llvm::cl::init("")};

  void runOnOperation() override;

private:
  LogicalResult collect(ProgramOp program, SmallVector<Object> &objects,
                        llvm::DenseMap<Operation *, unsigned> &objectOf);
  LogicalResult place(ProgramOp program, unsigned width,
                      SmallVector<Object> &objects, bool &fellBack);
  LogicalResult placeFromFile(ProgramOp program, unsigned width,
                              SmallVector<Object> &objects);
  LogicalResult writeFile(ProgramOp program, ArrayRef<Object> objects);
};

/// One object of a placement file.
struct Placed {
  std::string kind;
  uint64_t base = 0, size = 0, align = 0;
  unsigned line = 0;
};

/// The objects of a placement file by name; every malformed line is an
/// error (place.in-format).
static FailureOr<llvm::StringMap<Placed>> readPlacement(StringRef path,
                                                        Location loc) {
  auto buf = llvm::MemoryBuffer::getFile(path, /*IsText=*/true);
  if (!buf) {
    diag::error("place.in-file",
                "sea-place-static: cannot read the placement file '" + path +
                    "': " + buf.getError().message(),
                loc);
    return failure();
  }
  llvm::StringMap<Placed> out;
  bool ok = true;
  SmallVector<StringRef> lines;
  (*buf)->getBuffer().split(lines, '\n');
  for (unsigned i = 0; i < lines.size(); ++i) {
    StringRef line = lines[i].trim();
    if (line.empty() || line.starts_with("#"))
      continue;
    auto bad = [&](const Twine &why) {
      diag::error("place.in-format",
                  "sea-place-static: " + path + ":" + Twine(i + 1) + ": " + why,
                  loc);
      ok = false;
    };
    llvm::StringMap<StringRef> kv;
    SmallVector<StringRef> fields;
    line.split(fields, ' ', -1, /*KeepEmpty=*/false);
    bool lineOk = true;
    for (StringRef f : fields) {
      auto [k, v] = f.split('=');
      if (!f.contains('=') || v.empty() ||
          !llvm::is_contained({"name", "kind", "base", "size", "align"}, k)) {
        bad("expected name=, kind=, base=, size=, align=, got '" + f + "'");
        lineOk = false;
        break;
      }
      if (!kv.try_emplace(k, v).second) {
        bad("'" + k + "' twice");
        lineOk = false;
        break;
      }
    }
    if (!lineOk)
      continue;
    if (kv.size() != 5) {
      bad("an object needs name=, kind=, base=, size= and align=");
      continue;
    }
    Placed p;
    p.kind = kv["kind"].str();
    p.line = i + 1;
    if (!llvm::is_contained({"stack", "heap", "global", "func", "null"},
                            p.kind)) {
      bad("kind '" + p.kind + "' is not stack, heap, global, func or null");
      continue;
    }
    if (kv["base"].getAsInteger(0, p.base) ||
        kv["size"].getAsInteger(0, p.size) ||
        kv["align"].getAsInteger(0, p.align) || p.align == 0) {
      bad("base, size and align are unsigned 64-bit numbers, align > 0");
      continue;
    }
    StringRef name = kv["name"];
    if (!out.try_emplace(name, p).second)
      bad("object '" + name + "' twice");
  }
  if (!ok)
    return failure();
  return out;
}

/// The pointer width used by the program (all pointers must agree).
static FailureOr<unsigned> pointerWidth(ProgramOp program) {
  std::optional<unsigned> width;
  bool mixed = false;
  auto visit = [&](Type t) {
    if (auto m = dyn_cast<MemType>(t))
      t = m.getIndex();
    auto p = dyn_cast<PtrType>(t);
    if (!p)
      return;
    if (width && *width != p.getWidth())
      mixed = true;
    width = p.getWidth();
  };
  program.walk([&](Operation *op) {
    for (Type t : op->getResultTypes())
      visit(t);
    for (Region &r : op->getRegions())
      for (Block &b : r)
        for (Type t : b.getArgumentTypes())
          visit(t);
  });
  if (mixed) {
    program.emitError("sea-place-static: pointers of different widths");
    return failure();
  }
  return width.value_or(0);
}

/// True if `block` is on a cycle of the CFG.
static bool onCycle(Block *block) {
  llvm::SmallPtrSet<Block *, 16> seen;
  SmallVector<Block *> work(block->getSuccessors().begin(),
                            block->getSuccessors().end());
  while (!work.empty()) {
    Block *b = work.pop_back_val();
    if (b == block)
      return true;
    if (!seen.insert(b).second)
      continue;
    work.append(b->getSuccessors().begin(), b->getSuccessors().end());
  }
  return false;
}

LogicalResult
PlaceStaticPass::collect(ProgramOp program, SmallVector<Object> &objects,
                         llvm::DenseMap<Operation *, unsigned> &objectOf) {
  llvm::StringMap<unsigned> byName; // globals and functions
  bool ok = true;
  // The null object (SeaM-null.md): first, so its order is 0. Size 0 (no
  // access of positive width is in it), at address 0 (outside every other
  // object: placement starts at 1 or at the text segment).
  bool hasNull = false;
  program.walk([&](PtrNullOp) { hasNull = true; });
  if (hasNull) {
    Object o{nullptr, program.getLoc(), "null", "null"};
    o.room = 0;
    o.align = kNullAlign;
    objects.push_back(o);
  }
  program.walk([&](Operation *op) {
    // objects are named by their site and its context (sea::siteKey):
    // unrolled copies of an allocation are distinct objects
    auto addAlloc = [&](Value size, uint64_t align, StringRef kind) {
      if (onCycle(op->getBlock())) {
        diag::error("place.alloc-in-loop",
                    "sea-place-static: an allocation inside a loop cannot be "
                    "placed statically (unroll first)",
                    op->getLoc());
        ok = false;
        return;
      }
      Object o{op, op->getLoc(),
               (kind + "." + siteKey(cast<NondetSiteOpInterface>(op))).str(),
               kind};
      o.align = align;
      // A size computed from constants (calloc's n * size) is a constant.
      if (std::optional<APInt> c = foldConstant(size)) {
        o.room = c->getZExtValue();
      } else {
        o.symbolicSize = true;
        o.room = maxSymbolicSize;
      }
      o.label = op->getAttrOfType<StringAttr>("label");
      o.redzone = redzone;
      objectOf[op] = objects.size();
      objects.push_back(o);
    };
    if (auto pn = dyn_cast<PtrNondetOp>(op)) {
      // size 0, but one unit of address space: distinct from every object
      Object o{op, op->getLoc(), "nondet." + siteKey(pn), "heap"};
      o.room = 1;
      o.redzone = redzone;
      objectOf[op] = objects.size();
      objects.push_back(o);
    } else if (auto a = dyn_cast<AllocaOp>(op))
      addAlloc(a.getSize(), a.getAlign(), "stack");
    else if (auto m = dyn_cast<MallocOp>(op))
      addAlloc(m.getSize(), m.getAlign(), "heap");
    else if (auto g = dyn_cast<GlobalOp>(op)) {
      auto [it, inserted] =
          byName.try_emplace(("global:" + g.getName()).str(), objects.size());
      if (inserted) {
        Object o{op, op->getLoc(), ("global." + g.getName()).str(), "global"};
        o.room = g.getSize();
        o.align = g.getAlign();
        o.redzone = redzone;
        objects.push_back(o);
      }
      if (!objects[it->second].label)
        objects[it->second].label = g.getLabelAttr();
      objectOf[op] = it->second;
    } else if (auto f = dyn_cast<FuncAddrOp>(op)) {
      auto [it, inserted] =
          byName.try_emplace(("func:" + f.getName()).str(), objects.size());
      if (inserted) {
        Object o{op, op->getLoc(), ("func." + f.getName()).str(), "func"};
        o.room = kFuncSize;
        o.align = kFuncSize;
        o.redzone = redzone;
        objects.push_back(o);
      }
      objectOf[op] = it->second;
    }
  });
  return success(ok);
}

/// The address space an object takes: its room and its redzone (at least
/// one unit; saturated at 2^64 - 1, which fits nowhere). The redzone keeps
/// the one-past-the-end address of the object, base + room, out of every
/// other object. An object of size 0 (malloc(0), alloca of 0, an empty
/// global) keeps size 0 (no access of positive width is in it) but gets
/// its own base, so no two objects share a base (C: malloc(0) returns null
/// or a unique pointer). Tool metadata keyed by object base
/// (sea-lower-tracking's shadow) relies on it. The null object is not
/// placed by this (base 0, below every other).
static uint64_t addressRoom(const Object &o) {
  uint64_t r;
  if (__builtin_add_overflow(o.room, o.redzone, &r))
    return ~uint64_t(0);
  return r;
}

/// The slot exponent of an object: the least s with 2^s >= addressRoom(o),
/// and at least 1 (an object of size 0 has a slot of 2, as before the
/// redzone was a parameter); 64 for 2^63 or more: no slot fits a 64-bit
/// space. With the redzone 1 it is the least s with 2^s > max(room, 1):
/// the slot always held the one-past-the-end address.
static unsigned slotBits(const Object &o) {
  return llvm::bit_width(std::max<uint64_t>(addressRoom(o) - 1, 1));
}

/// Where an object goes in a layout: the space it reserves and the
/// alignment of its base.
struct Slot {
  uint64_t reserve, align;
};

/// The object's slot under slots=aligned (reserve 2^s, align max(2^s,
/// align)), or its plain room and align; nullopt if there is no slot (an
/// align that is not a power of two, s = 64).
static std::optional<Slot> slotOf(const Object &o, bool slots) {
  if (!slots)
    return Slot{addressRoom(o), o.align};
  unsigned s = slotBits(o);
  if (s >= 64 || !llvm::isPowerOf2_64(o.align))
    return std::nullopt;
  uint64_t reserve = uint64_t(1) << s;
  return Slot{reserve, std::max(reserve, o.align)};
}

/// Places the non-null objects by one rule (slots or plain); the object
/// that does not fit, or null if all do. Bases of the objects placed before
/// a failure are left set (the caller reruns or stops).
static const Object *layoutObjects(SmallVector<Object> &objects, bool seahorn,
                                   const APInt &limit, bool slots) {
  if (!seahorn) {
    // Address 0 stays null; objects follow in program order.
    uint64_t next = 1;
    for (Object &o : objects) {
      if (o.kind == "null")
        continue; // base 0, no room
      std::optional<Slot> sl = slotOf(o, slots);
      if (!sl)
        return &o;
      uint64_t base = llvm::alignTo(next, sl->align);
      uint64_t end;
      // unchecked uint64 arithmetic wrapped a huge object (malloc(-1)) onto
      // low addresses: overflow is out of space
      if (base < next || __builtin_add_overflow(base, sl->reserve, &end) ||
          APInt(64, end - 1).ugt(limit.zext(64)))
        return &o;
      o.base = base;
      next = end;
    }
    return nullptr;
  }

  // SeaHorn: functions, then globals, then heap upwards from the text
  // segment start; stack downwards from the stack top.
  // An object of size 0 gets one unit of address space (addressRoom): its
  // own base, as in the compact layout.
  uint64_t next = kTextSegmentStart;
  const Object *last = nullptr; // the last object placed upwards
  for (StringRef kind : {"func", "global", "heap"})
    for (Object &o : objects)
      if (o.kind == kind) {
        std::optional<Slot> sl = slotOf(o, slots);
        if (!sl)
          return &o;
        o.base = llvm::alignTo(next, sl->align);
        uint64_t end;
        if (o.base < next || __builtin_add_overflow(o.base, sl->reserve, &end))
          return &o;
        next = llvm::alignTo(end, o.align);
        if (next < end)
          return &o;
        last = &o;
      }
  // the upward objects reach into the stack window: the last one placed
  // is the one that does not fit
  if (next > kMinStackAddr)
    return last ? last : &objects.back();
  uint64_t top = kMaxStackAddr;
  for (Object &o : objects)
    if (o.kind == "stack") {
      std::optional<Slot> sl = slotOf(o, slots);
      if (!sl || top < sl->reserve)
        return &o;
      top = llvm::alignDown(top - sl->reserve, sl->align);
      if (top < kMinStackAddr)
        return &o;
      o.base = top;
    }
  return nullptr;
}

LogicalResult PlaceStaticPass::place(ProgramOp program, unsigned width,
                                     SmallVector<Object> &objects,
                                     bool &fellBack) {
  APInt limit = APInt::getMaxValue(width);
  bool seahorn =
      layout == "seahorn" || (layout == "auto" && limit.uge(kMaxStackAddr));
  if (layout == "seahorn" && limit.ult(kMaxStackAddr)) {
    diag::error("place.layout-too-wide",
                "sea-place-static: the seahorn layout needs 32-bit or wider "
                "pointers, the program uses " +
                    llvm::Twine(width) + " bits",
                program.getLoc());
    return failure();
  }
  if (!seahorn && layout == "auto")
    diag::warn("place.compact-layout",
               "pointers of " + llvm::Twine(width) +
                   " bits are too narrow for SeaHorn's layout; placing all "
                   "objects upwards from address 1",
               program.getLoc());

  fellBack = false;
  if (slots == "aligned") {
    const Object *at = layoutObjects(objects, seahorn, limit, /*slots=*/true);
    if (!at)
      return success();
    // all objects or none: the plain rule for every object
    fellBack = true;
    diag::warn("place.slots-fallback",
               "sea-place-static: no aligned slot for " + at->name + " (" +
                   llvm::Twine(at->room) + " units, align " +
                   llvm::Twine(at->align) + ") in the " +
                   (seahorn ? "seahorn" : "compact") + " layout of a " +
                   llvm::Twine(width) +
                   "-bit address space; placing every object without slots",
               at->loc);
  }
  if (const Object *at =
          layoutObjects(objects, seahorn, limit, /*slots=*/false)) {
    // the seahorn layout places stack objects in a window of its own: a
    // stack object that does not fit has filled that window, not the
    // address space; the heap has the room
    if (seahorn && at->kind == "stack") {
      uint64_t need = 0;
      for (const Object &o : objects)
        if (o.kind == "stack" &&
            __builtin_add_overflow(need, addressRoom(o), &need))
          need = ~uint64_t(0);
      auto hex = [](uint64_t v) {
        std::string t;
        llvm::raw_string_ostream(t) << llvm::format_hex(v, 10);
        return t;
      };
      diag::error("place.out-of-space",
                  "sea-place-static: no room for " + at->name + " (" +
                      llvm::Twine(at->room) + " units and a redzone of " +
                      llvm::Twine(at->redzone) +
                      ") in the stack window of the seahorn layout: " +
                      llvm::Twine(kMaxStackAddr - kMinStackAddr) + " bytes (" +
                      llvm::Twine((kMaxStackAddr - kMinStackAddr) >> 20) +
                      " MiB) from " + hex(kMinStackAddr) + " up to " +
                      hex(kMaxStackAddr) + "; the stack objects request " +
                      llvm::Twine(need) +
                      " bytes with their redzones (before alignment); "
                      "allocate large objects with sea.malloc (the heap "
                      "grows upwards from " +
                      hex(kTextSegmentStart) + ")",
                  at->loc);
      return failure();
    }
    diag::error("place.out-of-space",
                "sea-place-static: no room for " + at->name + " (" +
                    llvm::Twine(at->room) + " units and a redzone of " +
                    llvm::Twine(at->redzone) + ") in a " + llvm::Twine(width) +
                    "-bit address space",
                at->loc);
    return failure();
  }
  return success();
}

LogicalResult PlaceStaticPass::placeFromFile(ProgramOp program, unsigned width,
                                             SmallVector<Object> &objects) {
  FailureOr<llvm::StringMap<Placed>> file =
      readPlacement(placeIn, program.getLoc());
  if (failed(file))
    return failure();
  APInt limit = APInt::getMaxValue(width);
  bool ok = true;
  auto error = [&](StringRef kind, const Object &o, const Twine &why) {
    diag::error(kind, "sea-place-static: " + o.name + " " + why, o.loc);
    ok = false;
  };
  for (Object &o : objects) {
    auto it = file->find(o.name);
    if (it == file->end()) {
      error("place.in-unplaced", o,
            "is not in the placement file " + placeIn +
                " (its writer did not have this object)");
      continue;
    }
    const Placed &p = it->second;
    if (p.kind != o.kind || p.size != o.room || p.align != o.align) {
      error("place.in-mismatch", o,
            "is kind=" + o.kind + " size=" + Twine(o.room) +
                " align=" + Twine(o.align) + " here, kind=" + p.kind +
                " size=" + Twine(p.size) + " align=" + Twine(p.align) + " in " +
                placeIn + ":" + Twine(p.line));
      continue;
    }
    if ((o.kind == "null") != (p.base == 0)) {
      error("place.in-null", o,
            o.kind == "null" ? "is null: its base must be 0, " + placeIn +
                                   " gives " + Twine(p.base)
                             : "is at address 0 in " + placeIn +
                                   ", the null pointer's address");
      continue;
    }
    if (p.base % o.align) {
      error("place.in-align", o,
            "is at " + Twine(p.base) + " in " + placeIn +
                ", not a multiple of its align " + Twine(o.align));
      continue;
    }
    uint64_t end;
    if (o.kind != "null" &&
        (__builtin_add_overflow(p.base, addressRoom(o), &end) ||
         APInt(64, end - 1).ugt(limit.zext(64)))) {
      error("place.in-width", o,
            "at " + Twine(p.base) + " (" + Twine(o.room) +
                " units and a redzone of " + Twine(o.redzone) +
                ") does not fit a " + Twine(width) + "-bit address space");
      continue;
    }
    o.base = p.base;
  }
  if (!ok)
    return failure();
  // no overlap: the address ranges of the objects, by base
  SmallVector<const Object *> byBase;
  for (const Object &o : objects)
    if (o.kind != "null")
      byBase.push_back(&o);
  llvm::sort(byBase, [](const Object *a, const Object *b) {
    return a->base < b->base;
  });
  for (unsigned i = 1; i < byBase.size(); ++i) {
    const Object &prev = *byBase[i - 1];
    if (prev.base + std::max<uint64_t>(prev.room, 1) > byBase[i]->base)
      error("place.in-overlap", *byBase[i],
            "overlaps " + prev.name + " in " + placeIn);
    else if (prev.base + addressRoom(prev) > byBase[i]->base)
      error("place.in-redzone", *byBase[i],
            "is in the redzone of " + prev.name + " (" + Twine(prev.redzone) +
                " units after its end) in " + placeIn);
  }
  return success(ok);
}

LogicalResult PlaceStaticPass::writeFile(ProgramOp program,
                                         ArrayRef<Object> objects) {
  return sea::writeFileAtomic(
      placeOut,
      [&](llvm::raw_ostream &os) {
        os << "# sea-place-static placement of @" << program.getSymName()
           << ": one object per line\n";
        for (const Object &o : objects)
          os << "name=" << o.name << " kind=" << o.kind << " base=0x"
             << llvm::utohexstr(o.base, /*LowerCase=*/true)
             << " size=" << o.room << " align=" << o.align << "\n";
        return success();
      },
      "place.out-file", "sea-place-static: the placement file",
      program.getLoc());
}

void PlaceStaticPass::runOnOperation() {
  ProgramOp program = getOperation();
  MLIRContext *ctx = &getContext();
  WalkResult structs = program.walk([](Operation *op) {
    auto isStruct = [](Type t) { return isa<StructType>(t); };
    if (llvm::any_of(op->getResultTypes(), isStruct))
      return WalkResult::interrupt();
    for (Region &r : op->getRegions())
      for (Block &b : r)
        if (llvm::any_of(b.getArgumentTypes(), isStruct))
          return WalkResult::interrupt();
    return WalkResult::advance();
  });
  if (structs.wasInterrupted()) {
    diag::error("place.struct",
                "sea-place-static: the program has struct values (run "
                "sea-scalarize-structs first)",
                program.getLoc());
    return signalPassFailure();
  }
  // a pointer-indexed shadow memory not marked of the per-object form
  // (sea-lower-shadow, sea-lower-tracking): placement would key it by
  // address, where an access outside its object meets another object's
  // cell (docs/design/ShadowMemories.md)
  {
    Operation *bad = nullptr;
    program.walk([&](Operation *op) {
      if (!bad && isShadowRoot(op) &&
          isa<PtrType>(cast<MemType>(op->getResult(0).getType()).getIndex()) &&
          !op->hasAttr(kShadowPerObjectAttr))
        bad = op;
    });
    if (bad) {
      diag::error("place.shadow-unlowered",
                  "sea-place-static: a pointer-indexed shadow memory not "
                  "lowered by sea-lower-shadow (pair keys or the per-object "
                  "form)",
                  bad->getLoc());
      return signalPassFailure();
    }
  }
  if (reuse) {
    diag::error("place.reuse-unimplemented",
                "sea-place-static: reuse=true is not implemented",
                program.getLoc());
    return signalPassFailure();
  }
  if (symbolicSize != "assume" && symbolicSize != "assert" &&
      symbolicSize != "refuse") {
    program.emitError("sea-place-static: symbolic-size must be assume, "
                      "assert or refuse");
    return signalPassFailure();
  }
  if (redzone == 0) {
    diag::error("place.redzone",
                "sea-place-static: redzone must be at least 1 unit (the "
                "one-past-the-end address of an object must not be in "
                "another one)",
                program.getLoc());
    return signalPassFailure();
  }
  if (slots != "none" && slots != "aligned") {
    program.emitError("sea-place-static: slots must be none or aligned");
    return signalPassFailure();
  }
  // place-in takes the bases from the file: no rule to apply
  // (the default aligned does not apply to a file, slots=aligned given
  // does)
  if (slots == "aligned" && slots.hasValue() && !placeIn.empty()) {
    diag::error("place.slots-place-in",
                "sea-place-static: slots=aligned and place-in exclude each "
                "other (the file gives the bases)",
                program.getLoc());
    return signalPassFailure();
  }

  const bool files = !placeIn.empty() || !placeOut.empty();
  if (!placeIn.empty() && !placeOut.empty()) {
    diag::error("place.file-both",
                "sea-place-static: place-in and place-out exclude each other",
                program.getLoc());
    return signalPassFailure();
  }
  if (files) {
    // one file, one program (the file has no program names)
    auto programs = program->getParentOp()->getRegion(0).getOps<ProgramOp>();
    if (std::distance(programs.begin(), programs.end()) != 1) {
      diag::error("place.file-programs",
                  "sea-place-static: place-in / place-out need a module "
                  "with one sea.program",
                  program.getLoc());
      return signalPassFailure();
    }
  }

  FailureOr<unsigned> width = pointerWidth(program);
  if (failed(width))
    return signalPassFailure();
  if (*width == 0) {
    // nothing abstract: already concrete, no object to place; the file is
    // read (checked) or written (empty) all the same
    if ((!placeIn.empty() &&
         failed(readPlacement(placeIn, program.getLoc()))) ||
        (!placeOut.empty() && failed(writeFile(program, {}))))
      return signalPassFailure();
    return;
  }

  SmallVector<Object> objects;
  llvm::DenseMap<Operation *, unsigned> objectOf;
  if (failed(collect(program, objects, objectOf)))
    return signalPassFailure();
  if (files) {
    // the file matches objects by name
    llvm::StringSet<> names;
    for (const Object &o : objects)
      if (!names.insert(o.name).second) {
        diag::error("place.duplicate-name",
                    "sea-place-static: two objects named " + o.name +
                        " (place-in / place-out match objects by name)",
                    o.loc);
        return signalPassFailure();
      }
  }
  bool fellBack = false;
  if (failed(placeIn.empty() ? place(program, *width, objects, fellBack)
                             : placeFromFile(program, *width, objects)))
    return signalPassFailure();
  const bool slotted = placeIn.empty() && slots == "aligned" && !fellBack;
  if (slotted) {
    // postcondition: every slot is aligned to 2^s and meets no other
    // object (slots are disjoint, each object's room is in its slot, null
    // at 0 is in none)
    SmallVector<const Object *> byBase;
    for (const Object &o : objects)
      if (o.kind != "null")
        byBase.push_back(&o);
    llvm::sort(byBase, [](const Object *a, const Object *b) {
      return a->base < b->base;
    });
    for (unsigned i = 0; i < byBase.size(); ++i) {
      const Object &o = *byBase[i];
      uint64_t slot = uint64_t(1) << slotBits(o);
      if (o.base % slot || o.base == 0 ||
          (i + 1 < byBase.size() && byBase[i + 1]->base - o.base < slot)) {
        (void)postconditionFailed(
            "sea-place-static",
            "the slot of " + o.name + " is not aligned or meets " +
                (i + 1 < byBase.size() ? byBase[i + 1]->name
                                       : std::string("nothing")),
            program.getOperation());
        return signalPassFailure();
      }
    }
  }
  // postcondition: every object is followed by its redzone, free of other
  // objects and inside the address width, so the one-past-the-end address
  // base + room of an object is in no other object (a file's bases were
  // checked as they were read: place.in-redzone, place.in-width)
  {
    SmallVector<const Object *> sorted;
    for (const Object &o : objects)
      if (o.kind != "null")
        sorted.push_back(&o);
    llvm::sort(sorted, [](const Object *a, const Object *b) {
      return a->base < b->base;
    });
    APInt limit = APInt::getMaxValue(*width).zext(128);
    for (unsigned i = 0; i < sorted.size(); ++i) {
      const Object &o = *sorted[i];
      // the last unit of the redzone, at 128 bits: no wrap
      APInt last =
          APInt(128, o.base) + APInt(128, o.room) + APInt(128, o.redzone) - 1;
      bool bad = last.ugt(limit) || (i + 1 < sorted.size() &&
                                     last.uge(APInt(128, sorted[i + 1]->base)));
      if (bad) {
        (void)postconditionFailed(
            "sea-place-static",
            "the redzone of " + o.name + " (" + std::to_string(o.redzone) +
                " units) meets " +
                (i + 1 < sorted.size() ? sorted[i + 1]->name
                                       : std::string("the address width")),
            program.getOperation());
        return signalPassFailure();
      }
    }
  }
  // postcondition: every object has its own base
  llvm::DenseMap<uint64_t, const Object *> byBase;
  for (const Object &o : objects)
    if (!byBase.try_emplace(o.base, &o).second) {
      (void)postconditionFailed("sea-place-static",
                                "two objects at one base (" +
                                    byBase[o.base]->name + ", " + o.name + ")",
                                program.getOperation());
      return signalPassFailure();
    }

  // 1. Retype: pointers become addresses, memories are indexed by them.
  auto addrTy = AddrType::get(ctx, *width, 8);
  auto convert = [&](Type t) -> Type {
    if (isa<PtrType>(t))
      return addrTy;
    if (auto m = dyn_cast<MemType>(t))
      if (isa<PtrType>(m.getIndex()))
        return MemType::get(ctx, addrTy, m.getCell(), m.getLayout());
    return t;
  };
  program.walk([&](Operation *op) {
    for (Value r : op->getResults())
      r.setType(convert(r.getType()));
    for (Region &region : op->getRegions())
      for (Block &b : region)
        for (BlockArgument a : b.getArguments())
          a.setType(convert(a.getType()));
  });

  // 2. Rewrite the ops of the abstract level. Values are already retyped,
  // so use untyped operands (typed accessors would cast to !sea.ptr).
  OpBuilder b(ctx);
  auto iW = IntegerType::get(ctx, *width);
  auto constant = [&](Location loc, const APInt &v) -> Value {
    return ConstOp::create(b, loc, iW, IntegerAttr::get(iW, v));
  };
  // The segment map first, at the start of the entry block: its results are
  // the objects' base addresses, which replace the objects below (an object
  // keeps its identity through placement; docs/design/SeaM.md).
  b.setInsertionPointToStart(&program.getBody().front());
  auto i64 = IntegerType::get(ctx, 64);
  SmallVector<Value> baseOf;
  for (const Object &o : objects)
    baseOf.push_back(SegmentOp::create(
        b, o.loc, addrTy, b.getStringAttr(o.name),
        IntegerAttr::get(iW, APInt(*width, o.base)),
        IntegerAttr::get(iW, APInt(*width, o.room)),
        IntegerAttr::get(i64, o.align), b.getStringAttr(o.kind), o.label));
  unsigned nullIndex = ~0u;
  for (unsigned i = 0; i < objects.size(); ++i)
    if (objects[i].kind == "null")
      nullIndex = i;
  bool ok = true;
  uint64_t sizeBounds = 0, sizeBoundRoom = 0;
  SmallVector<Operation *> toErase;
  program.walk([&](Operation *op) {
    b.setInsertionPoint(op);
    Location loc = op->getLoc();
    auto replace = [&](Value v) {
      op->getResult(0).replaceAllUsesWith(v);
      toErase.push_back(op);
    };
    if (isa<AllocaOp, MallocOp>(op)) {
      Object &o = objects[objectOf.lookup(op)];
      if (o.symbolicSize) {
        Value size = op->getOperand(0);
        if (symbolicSize == "refuse") {
          diag::error("place.symbolic-size-refused",
                      "an allocation of non-constant size (symbolic-size="
                      "refuse)",
                      loc);
          ok = false;
          return;
        }
        diag::warn("place.symbolic-size-" + symbolicSize.getValue(),
                   "an allocation of non-constant size gets " +
                       llvm::Twine(o.room) + " units; its size is " +
                       (symbolicSize == "assume" ? "assumed" : "asserted") +
                       " to fit",
                   loc);
        Value fits = ICmpOp::create(b, loc, ICmpPredicate::ule, size,
                                    constant(loc, APInt(*width, o.room)));
        // assume: the answer rests on it (counted on the program,
        // kSymbolicSizeBoundAttr: sea-vc's assume.symbolic-size-bound);
        // assert: a premise assert (kPremiseAttr), whose failure is not the
        // property's
        if (symbolicSize == "assume") {
          AssumeOp::create(b, loc, fits);
          ++sizeBounds;
          sizeBoundRoom = std::max(sizeBoundRoom, o.room);
        } else
          AssertOp::create(b, loc, fits)
              ->setAttr(kPremiseAttr, b.getStringAttr("symbolic-size-bound"));
      }
      replace(baseOf[objectOf.lookup(op)]);
    } else if (isa<GlobalOp, FuncAddrOp, PtrNondetOp>(op)) {
      replace(baseOf[objectOf.lookup(op)]);
    } else if (isa<FreeOp>(op)) {
      // Lifetimes do not matter without reuse.
      toErase.push_back(op);
    } else if (auto p = dyn_cast<PtrAddOp>(op)) {
      replace(AddrAddOp::create(b, loc, addrTy, op->getOperand(0),
                                op->getOperand(1)));
    } else if (auto p = dyn_cast<PtrIndexOp>(op)) {
      // the same arithmetic on the base's address (flags kept: placement
      // turns the abstract pointer into its address, the promise is the
      // same, P3 now about that address)
      replace(PtrIndexOp::create(b, loc, addrTy, p.getBase(), p.getIndices(),
                                 p.getStrides(), p.getOffset(), p.getInbounds(),
                                 p.getNusw(), p.getNuw()));
    } else if (auto p = dyn_cast<PtrDiffOp>(op)) {
      replace(AddrDiffOp::create(b, loc, p.getType(), op->getOperand(0),
                                 op->getOperand(1)));
    } else if (auto p = dyn_cast<PtrCmpOp>(op)) {
      replace(AddrCmpOp::create(b, loc, p.getPredicate(), op->getOperand(0),
                                op->getOperand(1)));
    } else if (isa<PtrNullOp>(op)) {
      replace(baseOf[nullIndex]);
    } else if (isa<PtrBaseOp, PtrDereferenceableOp, IsModifiedOp,
                   ResetModifiedOp, TrackingOnOp, TrackingOffOp>(op) ||
               op->hasAttr("tracked")) {
      diag::error("place.fat-pointer-op",
                  op->getName().getStringRef() +
                      " needs the object of a pointer, which addresses do "
                      "not keep: it needs the fat-pointer / shadow-memory "
                      "lowering (not implemented yet)",
                  loc);
      ok = false;
    } else if (auto p = dyn_cast<PtrToIntOp>(op)) {
      replace(AddrToIntOp::create(b, loc, p.getType(), op->getOperand(0)));
    } else if (auto p = dyn_cast<PtrFromIntOp>(op)) {
      replace(AddrFromIntOp::create(b, loc, addrTy, op->getOperand(0)));
    }
  });
  for (Operation *op : toErase)
    op->erase();
  if (!ok)
    return signalPassFailure();
  // added to the counts already there (a program placed in parts)
  if (auto d = program->getAttrOfType<DictionaryAttr>(kSymbolicSizeBoundAttr);
      d && sizeBounds) {
    if (auto n = d.getAs<IntegerAttr>("allocs"))
      sizeBounds += n.getInt();
    if (auto r = d.getAs<IntegerAttr>("room"))
      sizeBoundRoom = std::max<uint64_t>(sizeBoundRoom, r.getInt());
  }
  if (sizeBounds)
    program->setAttr(
        kSymbolicSizeBoundAttr,
        b.getDictionaryAttr(
            {b.getNamedAttr("allocs", b.getI64IntegerAttr(sizeBounds)),
             b.getNamedAttr("room", b.getI64IntegerAttr(sizeBoundRoom))}));

  // what the placement did (sea-vc's place.* lines)
  {
    uint64_t placed = 0, overAligned = 0;
    unsigned bitsMax = 0;
    // [lo, hi) of the stack objects and of the others (in the seahorn
    // layout the stack window and the upward one)
    uint64_t lo[2] = {~uint64_t(0), ~uint64_t(0)}, hi[2] = {0, 0};
    for (const Object &o : objects) {
      if (o.kind == "null")
        continue;
      ++placed;
      bitsMax = std::max(bitsMax, slotBits(o));
      unsigned w = o.kind == "stack";
      lo[w] = std::min(lo[w], o.base);
      hi[w] = std::max(hi[w], o.base + std::max<uint64_t>(o.room, 1));
      // the base's own alignment (its lowest set bit) exceeds the object's
      if (o.base && (o.base & -o.base) > o.align)
        ++overAligned;
    }
    // numbers of the bases only, not the rule that made them: a place-in of
    // a written placement makes the same program
    program->setAttr(
        kPlaceStatsAttr,
        b.getDictionaryAttr(
            {b.getNamedAttr("objects", b.getI64IntegerAttr(placed)),
             b.getNamedAttr("slot-bits-max", b.getI64IntegerAttr(bitsMax)),
             b.getNamedAttr("span-up",
                            b.getI64IntegerAttr(hi[0] ? hi[0] - lo[0] : 0)),
             b.getNamedAttr("span-stack",
                            b.getI64IntegerAttr(hi[1] ? hi[1] - lo[1] : 0)),
             b.getNamedAttr("over-aligned",
                            b.getI64IntegerAttr(overAligned))}));
  }

  if (isAbstract(program)) {
    Operation *at = findValueOfType(program, [](Type t) {
      if (auto m = dyn_cast<MemType>(t))
        t = m.getIndex();
      return isa<PtrType>(t);
    });
    (void)postconditionFailed("sea-place-static", "a pointer",
                              at ? at : program.getOperation());
    return signalPassFailure();
  }
  if (!placeOut.empty() && failed(writeFile(program, objects)))
    return signalPassFailure();
}

} // namespace

std::unique_ptr<Pass> createPlaceStaticPass() {
  return std::make_unique<PlaceStaticPass>();
}

std::unique_ptr<Pass> createPlaceStaticPass(const PlaceFiles &files) {
  return std::make_unique<PlaceStaticPass>(files);
}

} // namespace sea
