#ifndef EZPROTECTOR_VIRTUALIZER_VIRTUALIZATION_PLANNER_PASS_H
#define EZPROTECTOR_VIRTUALIZER_VIRTUALIZATION_PLANNER_PASS_H

#include "EzProtectorCommon.h"
#include "Pipeline/IProtectionPass.h"

namespace EzProtector
{

/**
 * Pre-lowering MIR pass that selects eligible functions for polymorphic VM
 * virtualization and records VirtualizedFunctionPlan entries in ProtectionContext.
 */
class EZPROTECTOR_API VirtualizationPlannerPass final : public IProtectionPass
{
  public:
    std::string_view getId() const noexcept override { return "virtualizer.planner"; }
    std::string_view getName() const noexcept override { return "Polymorphic VM Virtualization Planner"; }
    ProtectionPhase getPhase() const noexcept override { return ProtectionPhase::PreLoweringMir; }
    std::vector<std::string_view> getDependencies() const override
    {
        return { "mir.obfuscation.planner", "mir.mba", "mir.const_encrypt" };
    }
    bool isEnabled(const ProtectionPolicy &policy) const noexcept override { return policy.virtualization.enabled; }

    ProtectionPassResult runOnMir(MirBuilderContext &mir, ProtectionContext &ctx) override;
};

} // namespace EzProtector

#endif // EZPROTECTOR_VIRTUALIZER_VIRTUALIZATION_PLANNER_PASS_H
