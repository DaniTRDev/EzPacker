#ifndef EZPROTECTOR_MIR_CONSTANT_ENCRYPTION_PASS_H
#define EZPROTECTOR_MIR_CONSTANT_ENCRYPTION_PASS_H

#include "EzProtectorCommon.h"
#include "Pipeline/IProtectionPass.h"

namespace EzProtector
{

/**
 * Post-SSA MIR pass that splits integer immediate MOVs into masked/encoded
 * runtime expressions to hide magic constants from static binary analysis.
 */
class EZPROTECTOR_API ConstantEncryptionPass final : public IProtectionPass
{
  public:
    std::string_view getId() const noexcept override { return "mir.const_encrypt"; }
    std::string_view getName() const noexcept override { return "Constant Encryption & Splitting"; }
    ProtectionPhase getPhase() const noexcept override { return ProtectionPhase::PostSsaMir; }
    std::vector<std::string_view> getDependencies() const override { return { "mir.obfuscation.planner" }; }
    bool isEnabled(const ProtectionPolicy &policy) const noexcept override
    {
        return policy.obfuscation.enableConstantEncryption;
    }

    ProtectionPassResult runOnMir(MirBuilderContext &mir, ProtectionContext &ctx) override;
};

} // namespace EzProtector

#endif // EZPROTECTOR_MIR_CONSTANT_ENCRYPTION_PASS_H
