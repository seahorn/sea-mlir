// SPDX-FileCopyrightText: 2026 The sea-mlir Authors
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

//===- FpMathTest.cpp - the declared bound of the sea.fp math ops ---------===//
//
// fpSteps (FpMath.h) and checkFpBound / fpMathFnName (FpOps.h) on f32
// values chosen at the edges of docs/design/FpMath.md, 5.1: one step and
// n + 1 steps, overflow to inf, a zero's sign, NaN, special inputs.
// Prints one line per failed check and `fp-math: checks=<n> failures=<k>`.
//
//===----------------------------------------------------------------------===//

#include "sea/Dialect/Sea/FpMath.h"
#include "sea/Dialect/Sea/FpOps.h"
#include "sea/Dialect/Sea/SeaDialect.h"
#include "sea/Dialect/Sea/SeaOps.h"

#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/MLIRContext.h"
#include "mlir/Parser/Parser.h"
#include "llvm/Support/raw_ostream.h"

#include <map>
#include <string>

using namespace mlir;
using llvm::APInt;

static unsigned checks = 0, failures = 0;

static void expect(bool ok, const std::string &what) {
  ++checks;
  if (!ok) {
    ++failures;
    llvm::outs() << "FAIL: " << what << "\n";
  }
}

static APInt f32(uint32_t bits) { return APInt(32, bits); }

static const char *kModule = R"mlir(
module attributes {sea.fp_env = {nan = "canonical", denormal = "ieee",
                                 fp_to_int = "saturate"}} {
sea.program @p {
  %x = sea.nondet "x" [0] : f32
  %e2 = sea.fp.exp to_nearest_even %x ulp 2 : f32
  %e = sea.fp.exp to_nearest_even %x : f32
  %l1 = sea.fp.log to_nearest_even %x ulp 1 : f32
  %s1 = sea.fp.sqrt upward %x ulp 1 : f32
  %r3 = sea.fp.reciprocal toward_zero %x ulp 3 : f32
  %d = sea.nondet "d" [1] : f64
  %e64 = sea.fp.exp to_nearest_even %d ulp 2 : f64
  sea.halt
}
}
)mlir";

int main() {
  MLIRContext ctx;
  ctx.loadDialect<sea::SeaDialect>();
  OwningOpRef<ModuleOp> m = parseSourceString<ModuleOp>(kModule, &ctx);
  if (!m) {
    llvm::outs() << "FAIL: parse\n";
    return 1;
  }
  std::vector<Operation *> math;
  m->walk([&](Operation *op) {
    if (sea::isFpMathOp(op))
      math.push_back(op);
  });
  Operation *exp2 = math[0], *exp0 = math[1], *log1 = math[2], *sqrt1 = math[3],
            *recip3 = math[4], *exp64 = math[5];
  const llvm::fltSemantics &sem = llvm::APFloat::IEEEsingle();

  // fpSteps: the encoding's distance, same sign and non-NaN only
  expect(sea::fpSteps(sem, f32(0x3f800000), f32(0x3f800000)) == 0u, "steps 0");
  expect(sea::fpSteps(sem, f32(0x3f800001), f32(0x3f800000)) == 1u, "steps 1");
  expect(sea::fpSteps(sem, f32(0x3f7fffff), f32(0x3f800000)) == 1u,
         "steps 1 across the binade");
  expect(sea::fpSteps(sem, f32(0x7f800000), f32(0x7f7fffff)) == 1u,
         "inf is one step past the largest finite");
  expect(sea::fpSteps(sem, f32(0x00000001), f32(0x00000000)) == 1u,
         "the smallest subnormal is one step from +0");
  expect(!sea::fpSteps(sem, f32(0x80000000), f32(0x00000000)),
         "-0 and +0: other sign");
  expect(!sea::fpSteps(sem, f32(0x7fc00000), f32(0x7fc00000)), "NaN");
  expect(sea::fpSteps(sem, f32(0xbf800002), f32(0xbf800000)) == 2u,
         "negative values");

  // fpSteps against a definition by counting APFloat::next steps: from a
  // sample of f16 values c (every 37th encoding, NaNs skipped), each value
  // k <= 8 steps up and down that keeps c's sign and is no NaN is
  // fpSteps(y, c) = k (FpMath.md, 8)
  {
    const llvm::fltSemantics &h = llvm::APFloat::IEEEhalf();
    unsigned bad = 0, pairs = 0;
    for (uint32_t a = 0; a < (1u << 16); a += 37) {
      llvm::APFloat c(h, APInt(16, a));
      if (c.isNaN())
        continue;
      for (bool down : {false, true}) {
        llvm::APFloat y = c;
        for (uint64_t k = 1; k <= 8; ++k) {
          llvm::APFloat prev = y;
          y.next(down);
          if (y.isNaN() || y.isNegative() != c.isNegative() ||
              y.bitwiseIsEqual(prev))
            break;
          ++pairs;
          if (sea::fpSteps(h, y.bitcastToAPInt(), c.bitcastToAPInt()) != k)
            ++bad;
        }
      }
    }
    expect(bad == 0 && pairs > 10000, "f16 steps by APFloat::next (" +
                                          std::to_string(pairs) + " pairs, " +
                                          std::to_string(bad) + " wrong)");
  }
  // powers of two: one step down crosses the binade
  for (uint32_t p2 : {0x3c00u, 0x0400u, 0x7800u})
    expect(sea::fpSteps(llvm::APFloat::IEEEhalf(), APInt(16, p2 - 1),
                        APInt(16, p2)) == 1u,
           "f16 power of two");

  // names (M12)
  expect(sea::fpMathFnName(exp2) == "fn.sea.fp.exp.f32.rne.ulp2", "name exp");
  expect(sea::fpMathFnName(exp0) == "fn.sea.fp.exp.f32", "name exact exp");
  expect(sea::fpMathFnName(sqrt1) == "fn.sea.fp.sqrt.f32.rtp.ulp1",
         "name sqrt");
  expect(sea::fpMathFnName(recip3) == "fn.sea.fp.reciprocal.f32.rtz.ulp3",
         "name reciprocal");

  // exp ulp 2 at 1.0: reference 0x402df854
  auto within = [](Operation *op, uint32_t x, uint32_t y) {
    return sea::checkFpBound(op, f32(x), f32(y)).within;
  };
  expect(sea::checkFpBound(exp2, f32(0x3f800000), f32(0x402df854)).ref ==
             f32(0x402df854),
         "exp(1) reference");
  expect(within(exp2, 0x3f800000, 0x402df856), "exp 2 steps up");
  expect(within(exp2, 0x3f800000, 0x402df852), "exp 2 steps down");
  expect(!within(exp2, 0x3f800000, 0x402df857), "exp 3 steps");
  expect(!within(exp0, 0x3f800000, 0x402df855),
         "exact exp: only the reference");
  expect(within(exp0, 0x3f800000, 0x402df854), "exact exp: the reference");
  // overflow: exp(0x42b17218) = +inf; 2 steps down is allowed, 3 not
  expect(within(exp2, 0x42b17218, 0x7f7ffffe), "overflow, 2 below inf");
  expect(!within(exp2, 0x42b17218, 0x7f7ffffd), "overflow, 3 below inf");
  expect(!within(exp2, 0x42b17218, 0xff800000), "overflow, -inf");
  expect(!within(exp2, 0x42b17218, 0x7fc00000), "overflow, NaN");
  // special inputs: only the reference
  expect(!within(exp2, 0x00000000, 0x3f800001), "exp(+0) is exact");
  expect(within(exp2, 0x00000000, 0x3f800000), "exp(+0) = 1");
  expect(!within(exp2, 0xff800000, 0x00000001), "exp(-inf) is exact");
  expect(within(exp2, 0x7fc00000, 0x7fc00000), "exp(NaN) = NaN");
  expect(!within(exp2, 0x7fc00000, 0x3f800000), "exp(NaN) only NaN");
  // log ulp 1: log(1) = +0 is not special: +0 or the smallest subnormal
  expect(within(log1, 0x3f800000, 0x00000000), "log(1) = +0");
  expect(within(log1, 0x3f800000, 0x00000001), "log(1) one step");
  expect(!within(log1, 0x3f800000, 0x80000000), "log(1) not -0");
  expect(!within(log1, 0xbf800000, 0x00000000), "log(-1) only NaN");
  expect(within(log1, 0xbf800000, 0x7fc00000), "log(-1) = NaN");
  // sqrt upward ulp 1 at 2: reference 0x3fb504f4
  expect(within(sqrt1, 0x40000000, 0x3fb504f3), "sqrt one step down");
  expect(!within(sqrt1, 0x40000000, 0x3fb504f2), "sqrt two steps down");
  expect(!within(sqrt1, 0x80000000, 0x00000000), "sqrt(-0) = -0 exactly");
  // reciprocal toward_zero ulp 3 at 3: reference 0x3eaaaaaa
  expect(within(recip3, 0x40400000, 0x3eaaaaad), "recip 3 steps");
  expect(!within(recip3, 0x40400000, 0x3eaaaaae), "recip 4 steps");
  expect(!within(recip3, 0xc0400000, 0x3eaaaaaa), "recip(-3): sign");

  // fpMathDrawWithin: k = pick mod (2n + 1) - n steps of the magnitude,
  // clamped at +-0 / +-inf, the sign kept; the reference for an exact op
  // and a special input (FpMath.md 6.2)
  auto draw = [](Operation *op, uint32_t x, uint64_t pick) {
    return sea::fpMathDrawWithin(op, f32(x), pick).getZExtValue();
  };
  expect(draw(exp2, 0x3f800000, 0) == 0x402df852, "draw exp(1) k=-2");
  expect(draw(exp2, 0x3f800000, 2) == 0x402df854, "draw exp(1) k=0");
  expect(draw(exp2, 0x3f800000, 4) == 0x402df856, "draw exp(1) k=+2");
  expect(draw(exp2, 0x3f800000, 9) == 0x402df856, "draw pick mod 5");
  expect(draw(exp2, 0x42b17218, 4) == 0x7f800000, "draw clamped at +inf");
  expect(draw(exp2, 0x42b17218, 0) == 0x7f7ffffe, "draw 2 below +inf");
  expect(draw(log1, 0x3f800000, 0) == 0x00000000, "draw clamped at +0");
  expect(draw(log1, 0x3f800000, 2) == 0x00000001, "draw log(1) k=+1");
  expect(draw(recip3, 0xc0400000, 6) == 0xbeaaaaad, "draw sign kept");
  expect(draw(recip3, 0xc0400000, 0) == 0xbeaaaaa7, "draw sign kept, down");
  expect(draw(exp0, 0x3f800000, 0) == 0x402df854, "draw exact op");
  expect(draw(exp2, 0x00000000, 0) == 0x3f800000, "draw exp(+0) special");
  expect(draw(exp2, 0x7fc00000, 4) == 0x7fc00000, "draw exp(NaN) special");
  expect(draw(log1, 0xbf800000, 0) == 0x7fc00000, "draw log(-1) special");
  // f64: exp(1) ulp 2, reference 0x4005bf0a8b145769
  {
    APInt one(64, 0x3ff0000000000000ull);
    expect(sea::fpMathDrawWithin(exp64, one, 2).getZExtValue() ==
               0x4005bf0a8b145769ull,
           "draw f64 k=0");
    expect(sea::fpMathDrawWithin(exp64, one, 0).getZExtValue() ==
               0x4005bf0a8b145767ull,
           "draw f64 k=-2");
    expect(sea::fpMathDrawWithin(exp64, one, 4).getZExtValue() ==
               0x4005bf0a8b14576bull,
           "draw f64 k=+2");
  }
  // every draw is within the bound: a sample of f32 inputs, every pick
  {
    unsigned bad = 0;
    for (Operation *op : {exp2, log1, sqrt1, recip3})
      for (uint64_t x = 0; x < (1ull << 32); x += 0x01000193)
        for (uint64_t pick = 0; pick < 7; ++pick) {
          APInt y = sea::fpMathDrawWithin(op, f32(uint32_t(x)), pick);
          if (!sea::checkFpBound(op, f32(uint32_t(x)), y).within)
            ++bad;
        }
    expect(bad == 0,
           "draws within the bound (" + std::to_string(bad) + " outside)");
  }

  llvm::outs() << "fp-math: checks=" << checks << " failures=" << failures
               << "\n";
  return failures ? 1 : 0;
}
