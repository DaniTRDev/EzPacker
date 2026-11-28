#ifndef EZTRIPLE_MIR_LEGALIZER_PASS_H
#define EZTRIPLE_MIR_LEGALIZER_PASS_H

#include "EzTripleCommon.h"
#include "MirPasses/IMirTransformPass.h"

class MirBuilderContext;
class TargetDesc;

/**
 * Driver pass executing function signature legalization, call/return legalization,
 * and generic instruction legalization across all functions in the module.
 */
class MirLegalizerPass : public IMirTransformPass
{
  public:
    MirLegalizerPass(MirBuilderContext *ctx, TargetDesc *targetDesc);
    ~MirLegalizerPass() override = default;

    /**
     * Overrides the target legalizer with a per-worker isolated instance.
     */
    void setLegalizer(class MirLegalizer *legalizer) noexcept { m_overrideLegalizer = legalizer; }

    const char *getName() const override;
    MirPassIterationPlace getIterationPlace() const override;

    MirPassResult run(IntrusiveLinkedList<class MirFunction>::const_iterator it,
                      class MirPassManager *passManager) override;

  private:
    MirBuilderContext *m_ctx; ///< Shared builder context passed to the sub-legalizers.
    TargetDesc *m_targetDesc; ///< Target supplying the legalizer and legality information.
    class MirLegalizer *m_overrideLegalizer{ nullptr };
};

#endif // EZTRIPLE_MIR_LEGALIZER_PASS_H
