#ifndef EZMIR_MIR_CFG_SIMPLIFY_PASS_H
#define EZMIR_MIR_CFG_SIMPLIFY_PASS_H

#include "EzMirCommon.h"
#include "MirPasses/IMirTransformPass.h"

/**
 * Result metrics for MirCfgSimplifyPass.
 */
struct MirCfgSimplifyResult
{
    size_t m_constBranchesFolded{ 0 };    ///< Number of constant or identical-target conditional branches folded.
    size_t m_trivialPhisFolded{ 0 };      ///< Number of trivial single-value PHI nodes folded.
    size_t m_unreachableBlocksErased{ 0 }; ///< Number of unreachable basic blocks removed.
    size_t m_jumpsThreaded{ 0 };          ///< Number of empty trampoline blocks bypassed via jump threading.
    size_t m_blocksMerged{ 0 };           ///< Number of linear predecessor-successor block pairs merged.

    /**
     * Resets all simplification counters to zero.
     */
    void reset()
    {
        m_constBranchesFolded = 0;
        m_trivialPhisFolded = 0;
        m_unreachableBlocksErased = 0;
        m_jumpsThreaded = 0;
        m_blocksMerged = 0;
    }

    /**
     * Returns the total number of CFG simplification transformations applied.
     * @return Sum of all transformation counters.
     */
    [[nodiscard]] size_t totalTransformations() const
    {
        return m_constBranchesFolded + m_trivialPhisFolded + m_unreachableBlocksErased + m_jumpsThreaded +
                m_blocksMerged;
    }
};

/**
 * Middle-end CFG simplification pass on SSA MIR.
 *
 * Iterates to a fixed point (max 16 rounds):
 * 1. Constant BR_COND folding (and identical-target BR_COND -> JMP).
 * 2. Trivial PHI folding (1-input or uniform non-self incoming value).
 * 3. Unreachable block elimination.
 * 4. Empty trampoline jump threading.
 * 5. Linear block merging (A -> B).
 *
 * Preserves EzMir PHI ascending-MirId predecessor ordering and implicit fallthrough semantics.
 */
class MirCfgSimplifyPass : public IMirTransformPass
{
  public:
    /**
     * Constructs a CFG simplification pass bound to the compilation context.
     * @param ctx MIR builder context containing functions and instruction builders.
     */
    explicit MirCfgSimplifyPass(class MirBuilderContext *ctx);
    ~MirCfgSimplifyPass() override = default;

    /**
     * Returns "MirCfgSimplifyPass".
     */
    const char *getName() const override;

    /**
     * Returns MirPassIterationPlace::Function.
     */
    MirPassIterationPlace getIterationPlace() const override;

    /**
     * Executes fixed-point CFG simplification over the targeted function.
     * @param it Iterator to the function to simplify.
     * @param passManager Pass manager coordinating analysis queries and invalidation.
     * @return Pass execution status indicating whether the IR was modified.
     */
    MirPassResult run(IntrusiveLinkedList<class MirFunction>::const_iterator it,
                      class MirPassManager *passManager) override;

    /**
     * Resets accumulated simplification metrics.
     */
    void reset() override;

    /**
     * Prints a summary of CFG simplification transformations.
     */
    void printResult() override;

    /**
     * Returns the accumulated CFG simplification metrics.
     * @return Reference to MirCfgSimplifyResult.
     */
    [[nodiscard]] const MirCfgSimplifyResult &getResult() const { return m_result; }

  private:
    class MirBuilderContext *m_ctx;
    MirCfgSimplifyResult m_result;
};

#endif // EZMIR_MIR_CFG_SIMPLIFY_PASS_H
