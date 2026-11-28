#ifndef EZMIR_MIR_GVN_PASS_H
#define EZMIR_MIR_GVN_PASS_H

#include "EzMirCommon.h"
#include "MirPasses/IMirTransformPass.h"

/**
 * Result metrics for MirGvnPass.
 */
struct MirGvnPassResult
{
    size_t m_constantsFolded{ 0 };     ///< Number of constant expressions folded.
    size_t m_algebraicSimplified{ 0 }; ///< Number of algebraic identities simplified.
    size_t m_cseEliminated{ 0 };       ///< Number of redundant expressions eliminated via GVN/CSE.
    size_t m_loadsForwarded{ 0 };      ///< Number of redundant loads forwarded from prior loads/stores.
    size_t m_deadInstsEliminated{ 0 }; ///< Number of dead SSA instructions removed by worklist DCE.

    /**
     * Resets all GVN/CSE transformation counters to zero.
     */
    void reset()
    {
        m_constantsFolded = 0;
        m_algebraicSimplified = 0;
        m_cseEliminated = 0;
        m_loadsForwarded = 0;
        m_deadInstsEliminated = 0;
    }

    /**
     * Returns the total number of GVN, folding, forwarding, and DCE transformations applied.
     * @return Sum of all transformation counters.
     */
    [[nodiscard]] size_t totalTransformations() const
    {
        return m_constantsFolded + m_algebraicSimplified + m_cseEliminated + m_loadsForwarded +
                m_deadInstsEliminated;
    }
};

/**
 * Middle-end Global Value Numbering (GVN), constant folding, algebraic simplification,
 * local load/store-to-load forwarding, and worklist SSA DCE pass (OPT-01).
 */
class MirGvnPass : public IMirTransformPass
{
  public:
    /**
     * Constructs a GVN pass bound to the compilation context.
     * @param ctx MIR builder context.
     */
    explicit MirGvnPass(class MirBuilderContext *ctx);
    ~MirGvnPass() override = default;

    /**
     * Returns "MirGvnPass".
     */
    const char *getName() const override;

    /**
     * Returns MirPassIterationPlace::Function.
     */
    MirPassIterationPlace getIterationPlace() const override;

    /**
     * Executes dominator-tree GVN, local load forwarding, and worklist DCE on the targeted function.
     * @param it Iterator to the function to optimize.
     * @param passManager Pass manager providing CodeFlowAnalysisPass and MirAliasAnalysisPass.
     * @return Pass execution status indicating whether the IR was modified.
     */
    MirPassResult run(IntrusiveLinkedList<class MirFunction>::const_iterator it,
                      class MirPassManager *passManager) override;

    /**
     * Resets accumulated GVN transformation metrics.
     */
    void reset() override;

    /**
     * Prints a summary of GVN/CSE transformations.
     */
    void printResult() override;

    /**
     * Returns the accumulated GVN transformation metrics.
     * @return Reference to MirGvnPassResult.
     */
    [[nodiscard]] const MirGvnPassResult &getResult() const { return m_result; }

  private:
    class MirBuilderContext *m_ctx;
    MirGvnPassResult m_result;
};

#endif // EZMIR_MIR_GVN_PASS_H
