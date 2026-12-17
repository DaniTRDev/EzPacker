#ifndef EZPROTECTOR_MIR_HOT_LOOP_EXCLUSION_PASS_H
#define EZPROTECTOR_MIR_HOT_LOOP_EXCLUSION_PASS_H

#include "EzProtectorCommon.h"
#include "Pipeline/IProtectionPass.h"

namespace EzProtector
{

/**
 * Pre-SSA/Post-SSA MIR pass that analyzes natural loop depths via CodeFlowAnalysisPass
 * and tags hot-loop functions in ProtectionContext so blanket virtualization excludes them
 * (REQ-VM-02).
 */
class EZPROTECTOR_API HotLoopExclusionPass final : public IProtectionPass
{
  public:
    std::string_view getId() const noexcept override { return "mir.hot_loop_analyzer"; }
    std::string_view getName() const noexcept override { return "Hot Loop Virtualization Exclusion Analyzer"; }
    ProtectionPhase getPhase() const noexcept override { return ProtectionPhase::PostSsaMir; }
    bool isEnabled(const ProtectionPolicy &policy) const noexcept override
    {
        return policy.virtualization.enabled || policy.obfuscation.enableSvpAntiDse;
    }

    ProtectionPassResult runOnMir(MirBuilderContext &mir, ProtectionContext &ctx) override;
};

} // namespace EzProtector

#endif // EZPROTECTOR_MIR_HOT_LOOP_EXCLUSION_PASS_H
