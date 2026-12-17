#ifndef EZMIR_MIR_IND_VAR_STRENGTH_REDUCE_PASS_H
#define EZMIR_MIR_IND_VAR_STRENGTH_REDUCE_PASS_H

#include "EzMirCommon.h"
#include "MirPasses/IMirTransformPass.h"

/**
 * Target-agnostic Induction Variable Strength Reduction (IVSR) pass.
 *
 * Converts loop-invariant-stride multiplications of basic induction variables
 * (e.g. `iv * stride`) into running additive accumulators updated in the loop latch.
 */
class MirIndVarStrengthReducePass : public IMirTransformPass
{
  public:
    explicit MirIndVarStrengthReducePass(class MirBuilderContext *ctx);
    ~MirIndVarStrengthReducePass() override = default;

    const char *getName() const override;
    MirPassIterationPlace getIterationPlace() const override;
    MirPassResult run(IntrusiveLinkedList<class MirFunction>::const_iterator it,
                      class MirPassManager *passManager) override;
    void reset() override;
    void printResult() override;

    [[nodiscard]] size_t getReducedCount() const { return m_reducedCount; }

  private:
    class MirBuilderContext *m_ctx;
    size_t m_reducedCount{ 0 };
};

#endif // EZMIR_MIR_IND_VAR_STRENGTH_REDUCE_PASS_H
