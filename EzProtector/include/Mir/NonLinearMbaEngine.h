#ifndef EZPROTECTOR_MIR_NON_LINEAR_MBA_ENGINE_H
#define EZPROTECTOR_MIR_NON_LINEAR_MBA_ENGINE_H

#include "Core/DeterministicRng.h"
#include "EzProtectorCommon.h"
#include "Type/MirType.h"

class MirInstructionBuilder;
class MirOperandBuilder;
class MirRegister;
class MirTypeTable;
class SourceReference;

namespace EzProtector
{

/**
 * Permutation polynomial P(x) = a0 + a1*x + a2*x^2 (mod 2^w) with odd a1, even a2,
 * invertible over Z / 2^w Z via Hensel lifting (REQ-OBF-02).
 */
struct EZPROTECTOR_API PermutationPolynomial
{
    uint64_t a0{ 0 };
    uint64_t a1{ 1 };
    uint64_t a2{ 0 };
    uint32_t bitWidth{ 64 };

    static PermutationPolynomial generate(DeterministicRng &rng, uint32_t bitWidth) noexcept;
    uint64_t eval(uint64_t x) const noexcept;
    uint64_t evalInverse(uint64_t y) const noexcept;
};

/**
 * High-diversity non-linear Mixed Boolean-Arithmetic (MBA) synthesis engine (REQ-OBF-02).
 */
class EZPROTECTOR_API NonLinearMbaEngine
{
  public:
    static uint64_t maskForWidth(uint32_t bitWidth) noexcept;

    static void synthesizeBinary(MirInstructionBuilder &builder,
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
                                 uint32_t depth);

    static MirRegister *emitNonLinearZeroTerm(MirInstructionBuilder &builder,
                                              MirOperandBuilder &opBuilder,
                                              MirRegister *x,
                                              MirRegister *y,
                                              MirType *type,
                                              SourceReference *srcRef);
};

} // namespace EzProtector

#endif // EZPROTECTOR_MIR_NON_LINEAR_MBA_ENGINE_H
