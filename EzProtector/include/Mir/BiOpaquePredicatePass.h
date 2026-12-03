#ifndef EZPROTECTOR_MIR_BI_OPAQUE_PREDICATE_PASS_H
#define EZPROTECTOR_MIR_BI_OPAQUE_PREDICATE_PASS_H

#include "EzProtectorCommon.h"
#include "Pipeline/IProtectionPass.h"

namespace EzProtector
{

/**
 * Post-SSA MIR pass that injects symbolic bi-opaque predicates relying on
 * symbolic memory indexing or floating-point invariants (REQ-OBF-03).
 */
class EZPROTECTOR_API BiOpaquePredicatePass final : public IProtectionPass
{
  public:
    std::string_view getId() const noexcept override { return "mir.opaque"; }
    std::string_view getName() const noexcept override { return "Symbolic Bi-Opaque Predicates"; }
    ProtectionPhase getPhase() const noexcept override { return ProtectionPhase::PostSsaMir; }
    std::vector<std::string_view> getDependencies() const override { return { "mir.mba" }; }
    bool isEnabled(const ProtectionPolicy &policy) const noexcept override
    {
        return policy.obfuscation.enableOpaquePredicates || policy.obfuscation.enableBiOpaquePredicates;
    }

    ProtectionPassResult runOnMir(MirBuilderContext &mir, ProtectionContext &ctx) override;
};

} // namespace EzProtector

#endif // EZPROTECTOR_MIR_BI_OPAQUE_PREDICATE_PASS_H
