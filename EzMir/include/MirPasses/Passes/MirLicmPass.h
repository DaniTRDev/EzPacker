#ifndef EZMIR_MIR_LICM_PASS_H
#define EZMIR_MIR_LICM_PASS_H

#include "EzMirCommon.h"
#include "MirPasses/IMirTransformPass.h"

/**
 * Result metrics for MirLicmPass.
 */
struct MirLicmPassResult
{
    size_t m_loopsProcessed{ 0 };
    size_t m_preheadersCreated{ 0 };
    size_t m_instructionsHoisted{ 0 };

    void reset()
    {
        m_loopsProcessed = 0;
        m_preheadersCreated = 0;
        m_instructionsHoisted = 0;
    }

    [[nodiscard]] size_t totalTransformations() const { return m_instructionsHoisted; }
};

/**
 * Middle-end Loop-Invariant Code Motion (LICM) pass (OPT-02).
 *
 * Iterates natural loops innermost-first, identifies loop-invariant pure/non-trapping
 * instructions and alias-safe header loads, lazily reuses or creates loop preheaders,
 * and hoists invariant instructions in topological order.
 */
class MirLicmPass : public IMirTransformPass
{
  public:
    explicit MirLicmPass(class MirBuilderContext *ctx);
    ~MirLicmPass() override = default;

    const char *getName() const override;
    MirPassIterationPlace getIterationPlace() const override;
    MirPassResult run(IntrusiveLinkedList<class MirFunction>::const_iterator it,
                      class MirPassManager *passManager) override;
    void reset() override;
    void printResult() override;

    [[nodiscard]] const MirLicmPassResult &getResult() const { return m_result; }

  private:
    class MirBuilderContext *m_ctx;
    MirLicmPassResult m_result;
};

#endif // EZMIR_MIR_LICM_PASS_H
