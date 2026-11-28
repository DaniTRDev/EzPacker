#ifndef EZMIR_MIR_CFG_SIMPLIFY_PASS_H
#define EZMIR_MIR_CFG_SIMPLIFY_PASS_H

#include "EzMirCommon.h"
#include "MirPasses/IMirTransformPass.h"

/**
 * Result metrics for MirCfgSimplifyPass.
 */
struct MirCfgSimplifyResult
{
    size_t m_constBranchesFolded{ 0 };
    size_t m_trivialPhisFolded{ 0 };
    size_t m_unreachableBlocksErased{ 0 };
    size_t m_jumpsThreaded{ 0 };
    size_t m_blocksMerged{ 0 };

    void reset()
    {
        m_constBranchesFolded = 0;
        m_trivialPhisFolded = 0;
        m_unreachableBlocksErased = 0;
        m_jumpsThreaded = 0;
        m_blocksMerged = 0;
    }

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
    explicit MirCfgSimplifyPass(class MirBuilderContext *ctx);
    ~MirCfgSimplifyPass() override = default;

    const char *getName() const override;
    MirPassIterationPlace getIterationPlace() const override;
    MirPassResult run(IntrusiveLinkedList<class MirFunction>::const_iterator it,
                      class MirPassManager *passManager) override;
    void reset() override;
    void printResult() override;

    [[nodiscard]] const MirCfgSimplifyResult &getResult() const { return m_result; }

  private:
    class MirBuilderContext *m_ctx;
    MirCfgSimplifyResult m_result;
};

#endif // EZMIR_MIR_CFG_SIMPLIFY_PASS_H
