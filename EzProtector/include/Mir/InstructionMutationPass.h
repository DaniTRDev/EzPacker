#ifndef EZPROTECTOR_MIR_INSTRUCTION_MUTATION_PASS_H
#define EZPROTECTOR_MIR_INSTRUCTION_MUTATION_PASS_H

#include "EzProtectorCommon.h"
#include "Pipeline/IProtectionPass.h"

namespace EzProtector
{

/**
 * Post-SSA MIR pass implementing low-overhead instruction mutation (REQ-OBF-01):
 * equivalent sequence substitutions and commutative operand swaps to defeat
 * static signatures (IDA FLIRT, PEiD+KANAL) with minimal pipeline overhead.
 */
class EZPROTECTOR_API InstructionMutationPass final : public IProtectionPass
{
  public:
    std::string_view getId() const noexcept override { return "mir.inst_mutate"; }
    std::string_view getName() const noexcept override { return "Instruction Mutation"; }
    ProtectionPhase getPhase() const noexcept override { return ProtectionPhase::PostSsaMir; }
    std::vector<std::string_view> getDependencies() const override { return { "mir.cff" }; }
    bool isEnabled(const ProtectionPolicy &policy) const noexcept override
    {
        return policy.obfuscation.enableInstructionMutation;
    }

    ProtectionPassResult runOnMir(MirBuilderContext &mir, ProtectionContext &ctx) override;
};

} // namespace EzProtector

#endif // EZPROTECTOR_MIR_INSTRUCTION_MUTATION_PASS_H
