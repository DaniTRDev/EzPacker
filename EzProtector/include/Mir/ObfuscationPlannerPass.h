#ifndef EZPROTECTOR_MIR_OBFUSCATION_PLANNER_PASS_H
#define EZPROTECTOR_MIR_OBFUSCATION_PLANNER_PASS_H

#include "EzProtectorCommon.h"
#include "Pipeline/IProtectionPass.h"

namespace EzProtector
{

/**
 * Post-SSA MIR pass that evaluates functions against ProtectionPolicy and records
 * MBA, control-flow flattening, and constant-encryption eligibility metrics.
 */
class EZPROTECTOR_API ObfuscationPlannerPass final : public IProtectionPass
{
  public:
    std::string_view getId() const noexcept override { return "mir.obfuscation.planner"; }
    std::string_view getName() const noexcept override { return "MIR Obfuscation Planner"; }
    ProtectionPhase getPhase() const noexcept override { return ProtectionPhase::PostSsaMir; }
    bool isEnabled(const ProtectionPolicy &policy) const noexcept override
    {
        const auto &o = policy.obfuscation;
        return o.enableMba || o.enableControlFlowFlattening || o.enableOpaquePredicates ||
               o.enableConstantEncryption || o.enableStringEncryption;
    }

    ProtectionPassResult runOnMir(MirBuilderContext &mir, ProtectionContext &ctx) override;
};

} // namespace EzProtector

#endif // EZPROTECTOR_MIR_OBFUSCATION_PLANNER_PASS_H
