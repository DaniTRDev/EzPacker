#ifndef EZMIR_MIR_LOOP_ROTATE_PASS_H
#define EZMIR_MIR_LOOP_ROTATE_PASS_H

#include "EzMirCommon.h"
#include "MirPasses/IMirTransformPass.h"

/**
 * Target-agnostic loop rotation pass.
 *
 * Converts simple top-tested natural loops (header -> BR_COND(body, exit))
 * into bottom-tested loops by duplicating the loop-header condition into
 * the preheader (guard) and latch (backedge), cutting loop branch count in half.
 */
class MirLoopRotatePass : public IMirTransformPass
{
  public:
    explicit MirLoopRotatePass(class MirBuilderContext *ctx);
    ~MirLoopRotatePass() override = default;

    const char *getName() const override;
    MirPassIterationPlace getIterationPlace() const override;
    MirPassResult run(IntrusiveLinkedList<class MirFunction>::const_iterator it,
                      class MirPassManager *passManager) override;
    void reset() override;
    void printResult() override;

    [[nodiscard]] size_t getRotatedCount() const { return m_rotatedCount; }

  private:
    class MirBuilderContext *m_ctx;
    size_t m_rotatedCount{ 0 };
};

#endif // EZMIR_MIR_LOOP_ROTATE_PASS_H
