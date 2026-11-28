#ifndef EZMIR_MIR_GVN_PASS_H
#define EZMIR_MIR_GVN_PASS_H

#include "EzMirCommon.h"
#include "MirPasses/IMirTransformPass.h"

/**
 * Result metrics for MirGvnPass.
 */
struct MirGvnPassResult
{
    size_t m_constantsFolded{ 0 };
    size_t m_algebraicSimplified{ 0 };
    size_t m_cseEliminated{ 0 };
    size_t m_loadsForwarded{ 0 };
    size_t m_deadInstsEliminated{ 0 };

    void reset()
    {
        m_constantsFolded = 0;
        m_algebraicSimplified = 0;
        m_cseEliminated = 0;
        m_loadsForwarded = 0;
        m_deadInstsEliminated = 0;
    }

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
    explicit MirGvnPass(class MirBuilderContext *ctx);
    ~MirGvnPass() override = default;

    const char *getName() const override;
    MirPassIterationPlace getIterationPlace() const override;
    MirPassResult run(IntrusiveLinkedList<class MirFunction>::const_iterator it,
                      class MirPassManager *passManager) override;
    void reset() override;
    void printResult() override;

    [[nodiscard]] const MirGvnPassResult &getResult() const { return m_result; }

  private:
    class MirBuilderContext *m_ctx;
    MirGvnPassResult m_result;
};

#endif // EZMIR_MIR_GVN_PASS_H
