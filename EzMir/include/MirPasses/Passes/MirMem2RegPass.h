#ifndef EZMIR_MIR_MEM2REG_PASS_H
#define EZMIR_MIR_MEM2REG_PASS_H

#include "EzMirCommon.h"
#include "MirPasses/IMirTransformPass.h"

/**
 * Target-agnostic MIR pass that promotes non-escaping scalar stack objects to virtual registers
 * before SSA construction, eliminating redundant stack loads and stores in loops and straight-line code.
 */
class MirMem2RegPass : public IMirTransformPass
{
  public:
    explicit MirMem2RegPass(class MirBuilderContext *ctx);
    ~MirMem2RegPass() override = default;

    const char *getName() const override;
    MirPassIterationPlace getIterationPlace() const override;
    MirPassResult run(IntrusiveLinkedList<class MirFunction>::const_iterator it,
                      class MirPassManager *passManager) override;
    void printResult() override;
    void reset() override;

  private:
    class MirBuilderContext *m_ctx{ nullptr };
    size_t m_promotedSlots{ 0 };
};

#endif // EZMIR_MIR_MEM2REG_PASS_H
