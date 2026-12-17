#ifndef EZPROTECTOR_MIR_SVP_ANTI_DSE_PASS_H
#define EZPROTECTOR_MIR_SVP_ANTI_DSE_PASS_H

#include "EzProtectorCommon.h"
#include "Pipeline/IProtectionPass.h"

namespace EzProtector
{

/**
 * Post-SSA MIR pass that integrates Single-Value Path (SVP) explosion (REQ-OBF-04)
 * by inserting k lightweight bounded loops whose bounds depend on distinct input bytes
 * and recompute live program values, expanding symbolic search space by 2^(8k)
 * while preserving concrete values.
 */
class EZPROTECTOR_API SvpAntiDsePass final : public IProtectionPass
{
  public:
    std::string_view getId() const noexcept override { return "mir.svp"; }
    std::string_view getName() const noexcept override { return "Single-Value Path Anti-DSE"; }
    ProtectionPhase getPhase() const noexcept override { return ProtectionPhase::PostSsaMir; }
    std::vector<std::string_view> getDependencies() const override { return { "mir.opaque" }; }
    bool isEnabled(const ProtectionPolicy &policy) const noexcept override
    {
        return policy.obfuscation.enableSvpAntiDse;
    }

    ProtectionPassResult runOnMir(MirBuilderContext &mir, ProtectionContext &ctx) override;
};

} // namespace EzProtector

#endif // EZPROTECTOR_MIR_SVP_ANTI_DSE_PASS_H
