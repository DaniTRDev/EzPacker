#ifndef EZPROTECTOR_MIR_MBA_SUBSTITUTION_PASS_H
#define EZPROTECTOR_MIR_MBA_SUBSTITUTION_PASS_H

#include "EzProtectorCommon.h"
#include "Pipeline/IProtectionPass.h"

namespace EzProtector
{

/**
 * Post-SSA MIR pass that replaces linear arithmetic/bitwise instructions
 * (ADD, SUB, XOR, AND, OR) with semantically equivalent Mixed Boolean-Arithmetic
 * (MBA) identities selected deterministically via DeterministicRng.
 */
class EZPROTECTOR_API MbaSubstitutionPass final : public IProtectionPass
{
  public:
    std::string_view getId() const noexcept override { return "mir.mba"; }
    std::string_view getName() const noexcept override { return "Mixed Boolean-Arithmetic Obfuscation"; }
    ProtectionPhase getPhase() const noexcept override { return ProtectionPhase::PostSsaMir; }
    std::vector<std::string_view> getDependencies() const override { return { "mir.obfuscation.planner" }; }
    bool isEnabled(const ProtectionPolicy &policy) const noexcept override { return policy.obfuscation.enableMba; }

    ProtectionPassResult runOnMir(MirBuilderContext &mir, ProtectionContext &ctx) override;
};

} // namespace EzProtector

#endif // EZPROTECTOR_MIR_MBA_SUBSTITUTION_PASS_H
