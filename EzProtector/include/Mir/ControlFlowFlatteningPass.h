#ifndef EZPROTECTOR_MIR_CONTROL_FLOW_FLATTENING_PASS_H
#define EZPROTECTOR_MIR_CONTROL_FLOW_FLATTENING_PASS_H

#include "EzProtectorCommon.h"
#include "Pipeline/IProtectionPass.h"

namespace EzProtector
{

/**
 * Post-SSA MIR pass implementing Hardened Control Flow Flattening (REQ-OBF-03):
 * replaces plain switch constants with branchless algebraic/affine state transitions
 * while preserving TRY/CATCH/THROW exception-handling blocks.
 */
class EZPROTECTOR_API ControlFlowFlatteningPass final : public IProtectionPass
{
  public:
    std::string_view getId() const noexcept override { return "mir.cff"; }
    std::string_view getName() const noexcept override { return "Hardened Control Flow Flattening"; }
    ProtectionPhase getPhase() const noexcept override { return ProtectionPhase::PostSsaMir; }
    std::vector<std::string_view> getDependencies() const override { return { "mir.svp" }; }
    bool isEnabled(const ProtectionPolicy &policy) const noexcept override
    {
        return policy.obfuscation.enableControlFlowFlattening;
    }

    ProtectionPassResult runOnMir(MirBuilderContext &mir, ProtectionContext &ctx) override;
};

} // namespace EzProtector

#endif // EZPROTECTOR_MIR_CONTROL_FLOW_FLATTENING_PASS_H
