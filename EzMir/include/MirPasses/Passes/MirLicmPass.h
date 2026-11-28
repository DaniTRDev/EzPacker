#ifndef EZMIR_MIR_LICM_PASS_H
#define EZMIR_MIR_LICM_PASS_H

#include "EzMirCommon.h"
#include "MirPasses/IMirTransformPass.h"

/**
 * Result metrics for MirLicmPass.
 */
struct MirLicmPassResult
{
    size_t m_loopsProcessed{ 0 };     ///< Total natural loops inspected.
    size_t m_preheadersCreated{ 0 };  ///< Number of dedicated loop preheader blocks synthesized.
    size_t m_instructionsHoisted{ 0 }; ///< Number of loop-invariant instructions hoisted to preheaders.

    /**
     * Resets all LICM counters to zero.
     */
    void reset()
    {
        m_loopsProcessed = 0;
        m_preheadersCreated = 0;
        m_instructionsHoisted = 0;
    }

    /**
     * Returns the total number of instructions hoisted out of loops.
     * @return Number of hoisted instructions.
     */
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
    /**
     * Constructs a LICM pass bound to the compilation context.
     * @param ctx MIR builder context.
     */
    explicit MirLicmPass(class MirBuilderContext *ctx);
    ~MirLicmPass() override = default;

    /**
     * Returns "MirLicmPass".
     */
    const char *getName() const override;

    /**
     * Returns MirPassIterationPlace::Function.
     */
    MirPassIterationPlace getIterationPlace() const override;

    /**
     * Executes innermost-first loop-invariant code motion over the targeted function.
     * @param it Iterator to the function to optimize.
     * @param passManager Pass manager providing CodeFlowAnalysisPass and MirAliasAnalysisPass.
     * @return Pass execution status indicating whether any instructions were hoisted or preheaders created.
     */
    MirPassResult run(IntrusiveLinkedList<class MirFunction>::const_iterator it,
                      class MirPassManager *passManager) override;

    /**
     * Resets accumulated LICM metrics.
     */
    void reset() override;

    /**
     * Prints a summary of LICM transformations.
     */
    void printResult() override;

    /**
     * Returns the accumulated LICM transformation metrics.
     * @return Reference to MirLicmPassResult.
     */
    [[nodiscard]] const MirLicmPassResult &getResult() const { return m_result; }

  private:
    class MirBuilderContext *m_ctx;
    MirLicmPassResult m_result;
};

#endif // EZMIR_MIR_LICM_PASS_H
