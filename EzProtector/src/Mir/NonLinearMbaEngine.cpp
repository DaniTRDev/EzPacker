#include "Mir/NonLinearMbaEngine.h"
#include "Instruction/MirInstructionBuilder.h"
#include "Operand/MirOperandBuilder.h"
#include "Operand/MirOperands.h"
#include "Type/MirTypeTable.h"

namespace EzProtector
{

uint64_t NonLinearMbaEngine::maskForWidth(uint32_t bitWidth) noexcept
{
    if (bitWidth >= 64)
    {
        return ~0ULL;
    }
    if (bitWidth == 0)
    {
        return 0ULL;
    }
    return (1ULL << bitWidth) - 1ULL;
}

PermutationPolynomial PermutationPolynomial::generate(DeterministicRng &rng, uint32_t bitWidth) noexcept
{
    PermutationPolynomial p;
    p.bitWidth = bitWidth;
    const uint64_t mask = NonLinearMbaEngine::maskForWidth(bitWidth);
    p.a0 = rng.nextU64() & mask;
    p.a1 = (rng.nextU64() | 1ULL) & mask;
    p.a2 = (rng.nextU64() & ~1ULL) & mask;
    return p;
}

uint64_t PermutationPolynomial::eval(uint64_t x) const noexcept
{
    const uint64_t mask = NonLinearMbaEngine::maskForWidth(bitWidth);
    const uint64_t xm = x & mask;
    const uint64_t x2 = (xm * xm) & mask;
    return (a0 + ((a1 * xm) & mask) + ((a2 * x2) & mask)) & mask;
}

uint64_t PermutationPolynomial::evalInverse(uint64_t y) const noexcept
{
    const uint64_t mask = NonLinearMbaEngine::maskForWidth(bitWidth);
    const uint64_t ym = y & mask;
    uint64_t x = 0;
    for (uint32_t bit = 0; bit < bitWidth; ++bit)
    {
        const uint64_t bitMask = 1ULL << bit;
        const uint64_t cand = x | bitMask;
        const uint64_t lowMask = (bit == 63) ? ~0ULL : ((1ULL << (bit + 1)) - 1ULL);
        if ((eval(cand) & lowMask) == (ym & lowMask))
        {
            x = cand;
        }
    }
    return x & mask;
}

MirRegister *NonLinearMbaEngine::emitNonLinearZeroTerm(MirInstructionBuilder &builder,
                                                      MirOperandBuilder &opBuilder,
                                                      MirRegister *x,
                                                      MirRegister *y,
                                                      MirType *type,
                                                      SourceReference *srcRef)
{
    // (x & y) * (x | y) + (x & ~y) * (~x & y) - (x * y) == 0 (mod 2^w)
    const size_t bits = type->getTotalSizeInBits();
    auto *allOnesImm = opBuilder.buildInt(type, FlexInt(maskForWidth(static_cast<uint32_t>(bits)), bits));
    auto *allOnes = opBuilder.buildVReg(type);
    builder.build(MirInstructionOpCode::MOV, srcRef, { allOnes, allOnesImm });

    auto *notX = opBuilder.buildVReg(type);
    auto *notY = opBuilder.buildVReg(type);
    builder.build(MirInstructionOpCode::XOR, srcRef, { notX, x, allOnes });
    builder.build(MirInstructionOpCode::XOR, srcRef, { notY, y, allOnes });

    auto *xAndY = opBuilder.buildVReg(type);
    auto *xOrY = opBuilder.buildVReg(type);
    auto *p1 = opBuilder.buildVReg(type);
    builder.build(MirInstructionOpCode::AND, srcRef, { xAndY, x, y });
    builder.build(MirInstructionOpCode::OR, srcRef, { xOrY, x, y });
    builder.build(MirInstructionOpCode::IMUL, srcRef, { p1, xAndY, xOrY });

    auto *xAndNotY = opBuilder.buildVReg(type);
    auto *notXAndY = opBuilder.buildVReg(type);
    auto *p2 = opBuilder.buildVReg(type);
    builder.build(MirInstructionOpCode::AND, srcRef, { xAndNotY, x, notY });
    builder.build(MirInstructionOpCode::AND, srcRef, { notXAndY, notX, y });
    builder.build(MirInstructionOpCode::IMUL, srcRef, { p2, xAndNotY, notXAndY });

    auto *sum = opBuilder.buildVReg(type);
    auto *xy = opBuilder.buildVReg(type);
    auto *zero = opBuilder.buildVReg(type);
    builder.build(MirInstructionOpCode::ADD, srcRef, { sum, p1, p2 });
    builder.build(MirInstructionOpCode::IMUL, srcRef, { xy, x, y });
    builder.build(MirInstructionOpCode::SUB, srcRef, { zero, sum, xy });
    return zero;
}

void NonLinearMbaEngine::synthesizeBinary(MirInstructionBuilder &builder,
                                          MirOperandBuilder &opBuilder,
                                          uint32_t opCode,
                                          MirRegister *dst,
                                          MirRegister *lhs,
                                          MirRegister *rhs,
                                          MirType *type,
                                          MirTypeTable *typeTable,
                                          SourceReference *srcRef,
                                          DeterministicRng &rng,
                                          bool enablePoly,
                                          bool enableMixedWidth,
                                          uint32_t depth)
{
    const auto op = static_cast<MirInstructionOpCode>(opCode);
    const size_t bits = type->getTotalSizeInBits();
    auto *core = opBuilder.buildVReg(type);

    if (op == MirInstructionOpCode::ADD)
    {
        auto *xr = opBuilder.buildVReg(type);
        auto *an = opBuilder.buildVReg(type);
        auto *mul2 = opBuilder.buildVReg(type);
        auto *one = opBuilder.buildInt(type, FlexInt(uint64_t{ 1 }, bits));
        builder.build(MirInstructionOpCode::XOR, srcRef, { xr, lhs, rhs });
        builder.build(MirInstructionOpCode::AND, srcRef, { an, lhs, rhs });
        builder.build(MirInstructionOpCode::SHL, srcRef, { mul2, an, one });
        builder.build(MirInstructionOpCode::ADD, srcRef, { core, xr, mul2 });
    }
    else if (op == MirInstructionOpCode::SUB)
    {
        auto *allOnesImm = opBuilder.buildInt(type, FlexInt(maskForWidth(static_cast<uint32_t>(bits)), bits));
        auto *allOnes = opBuilder.buildVReg(type);
        builder.build(MirInstructionOpCode::MOV, srcRef, { allOnes, allOnesImm });
        auto *notX = opBuilder.buildVReg(type);
        auto *notY = opBuilder.buildVReg(type);
        auto *t1 = opBuilder.buildVReg(type);
        auto *t2 = opBuilder.buildVReg(type);
        builder.build(MirInstructionOpCode::XOR, srcRef, { notX, lhs, allOnes });
        builder.build(MirInstructionOpCode::XOR, srcRef, { notY, rhs, allOnes });
        builder.build(MirInstructionOpCode::AND, srcRef, { t1, lhs, notY });
        builder.build(MirInstructionOpCode::AND, srcRef, { t2, notX, rhs });
        builder.build(MirInstructionOpCode::SUB, srcRef, { core, t1, t2 });
    }
    else if (op == MirInstructionOpCode::XOR)
    {
        auto *o = opBuilder.buildVReg(type);
        auto *a = opBuilder.buildVReg(type);
        builder.build(MirInstructionOpCode::OR, srcRef, { o, lhs, rhs });
        builder.build(MirInstructionOpCode::AND, srcRef, { a, lhs, rhs });
        builder.build(MirInstructionOpCode::SUB, srcRef, { core, o, a });
    }
    else if (op == MirInstructionOpCode::AND)
    {
        auto *s = opBuilder.buildVReg(type);
        auto *o = opBuilder.buildVReg(type);
        builder.build(MirInstructionOpCode::ADD, srcRef, { s, lhs, rhs });
        builder.build(MirInstructionOpCode::OR, srcRef, { o, lhs, rhs });
        builder.build(MirInstructionOpCode::SUB, srcRef, { core, s, o });
    }
    else
    {
        auto *x = opBuilder.buildVReg(type);
        auto *a = opBuilder.buildVReg(type);
        builder.build(MirInstructionOpCode::XOR, srcRef, { x, lhs, rhs });
        builder.build(MirInstructionOpCode::AND, srcRef, { a, lhs, rhs });
        builder.build(MirInstructionOpCode::ADD, srcRef, { core, x, a });
    }

    MirRegister *cur = core;
    if (enablePoly && bits >= 16)
    {
        MirRegister *zeroPoly = emitNonLinearZeroTerm(builder, opBuilder, lhs, rhs, type, srcRef);
        auto *next = opBuilder.buildVReg(type);
        builder.build(MirInstructionOpCode::ADD, srcRef, { next, cur, zeroPoly });
        cur = next;
    }

    if (enableMixedWidth && typeTable && bits > 16 && depth > 1)
    {
        MirType *narrowTy = typeTable->i8();
        auto *tr = opBuilder.buildVReg(narrowTy);
        auto *ze = opBuilder.buildVReg(type);
        auto *diff = opBuilder.buildVReg(type);
        auto *next = opBuilder.buildVReg(type);
        builder.build(MirInstructionOpCode::TRUNC, srcRef, { tr, cur });
        builder.build(MirInstructionOpCode::ZEXT, srcRef, { ze, tr });
        builder.build(MirInstructionOpCode::SUB, srcRef, { diff, ze, ze });
        builder.build(MirInstructionOpCode::XOR, srcRef, { next, cur, diff });
        cur = next;
    }

    const uint64_t cVal = rng.nextU64() & 0x7FFFFFFFULL & maskForWidth(static_cast<uint32_t>(bits));
    auto *cImm = opBuilder.buildInt(type, FlexInt(cVal, bits));
    auto *c = opBuilder.buildVReg(type);
    builder.build(MirInstructionOpCode::MOV, srcRef, { c, cImm });
    auto *biased = opBuilder.buildVReg(type);
    builder.build(MirInstructionOpCode::ADD, srcRef, { biased, cur, c });
    builder.build(MirInstructionOpCode::SUB, srcRef, { dst, biased, c });
}

} // namespace EzProtector
