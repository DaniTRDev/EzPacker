#ifndef EZTRIPLE_MIR_ADDRESSING_MODE_MATCHER_H
#define EZTRIPLE_MIR_ADDRESSING_MODE_MATCHER_H

#include "EzTripleCommon.h"
#include <cstdint>
#include <vector>

class MirBuilderContext;
class MirOperand;
class MirRegister;
class MirInstruction;
class MirInstructionSelector;

/**
 * Outcome of matching an address operand against a hardware addressing mode.
 * Captures the base/index registers, scale and displacement of an x86 SIB operand together with
 * the address-computation instructions that became dead once the mode was folded.
 */
struct MatchedAddressingMode
{
    MirRegister *m_base{ nullptr };  ///< Base register of the mode, or nullptr when absent.
    int64_t m_disp{ 0 };             ///< Constant byte displacement added to the computed address.
    MirRegister *m_index{ nullptr }; ///< Scaled index register, or nullptr for a simple [base + disp].
    uint8_t m_scale{ 1 };            ///< Index multiplier (1, 2, 4 or 8).
    std::vector<MirInstruction *> m_foldedInstructions; ///< Address computations folded away and eligible for erasure.
};

class MirAddressingModeMatcher
{
  public:
    virtual ~MirAddressingModeMatcher() = default;

    /**
     * Binds the selector used to resolve register definitions while folding (no-op by default).
     */
    virtual void setSelector(MirInstructionSelector * /*selector*/) {}

    /**
     * Sets the instruction currently being selected (no-op by default).
     */
    virtual void setCurrentInstruction(MirInstruction * /*inst*/) {}

    /**
     * Matches an address operand (register or pointer computation tree) into hardware addressing mode.
     */
    virtual bool matchAddress(MirBuilderContext *ctx, MirOperand *addrOp, MatchedAddressingMode &outMode) = 0;
};

namespace EzTriple
{
/// Re-exports the global addressing-mode types under the EzTriple namespace.
using MatchedAddressingMode = ::MatchedAddressingMode;
using MirAddressingModeMatcher = ::MirAddressingModeMatcher;
} // namespace EzTriple

#endif // EZTRIPLE_MIR_ADDRESSING_MODE_MATCHER_H
