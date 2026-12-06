#ifndef EZTARGETS_X86_64_ADDRESSING_MODE_MATCHER_H
#define EZTARGETS_X86_64_ADDRESSING_MODE_MATCHER_H

#include "InstructionSelector/MirAddressingModeMatcher.h"

/**
 * Concrete addressing mode matcher for x86/x86-64 architectures.
 * Decomposes address calculation expression trees into [Base + Index * Scale + Disp] SIB operands
 * while tracking folded dead instructions.
 */
class X86AddressingModeMatcher : public MirAddressingModeMatcher
{
  public:
    explicit X86AddressingModeMatcher(MirInstructionSelector *selector = nullptr);

    void setSelector(MirInstructionSelector *selector) override { m_selector = selector; }
    void setCurrentInstruction(MirInstruction *inst) override { m_currentInst = inst; }
    bool matchAddress(MirBuilderContext *ctx, MirOperand *addrOp, MatchedAddressingMode &outMode) override;

  private:
    bool matchSubtree(MirBuilderContext *ctx, MirRegister *reg, MatchedAddressingMode &mode, size_t depth);
    bool canFold(MirInstruction *def) const;
    MirInstruction *getDef(MirBuilderContext *ctx, MirRegister *reg, MirInstruction *contextInst) const;

    MirInstructionSelector *m_selector{ nullptr };
    MirInstruction *m_currentInst{ nullptr };
};

namespace EzTriple
{
using X86AddressingModeMatcher = ::X86AddressingModeMatcher;
} // namespace EzTriple

#endif // EZTARGETS_X86_64_ADDRESSING_MODE_MATCHER_H
