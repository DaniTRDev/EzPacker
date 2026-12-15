#ifndef EZTRIPLE_MIR_BLOCK_LAYOUT_PASS_H
#define EZTRIPLE_MIR_BLOCK_LAYOUT_PASS_H

#include "MirPasses/IMirTransformPass.h"

class MirBlockLayoutPass : public IMirTransformPass
{
  public:
    explicit MirBlockLayoutPass(class MirBuilderContext *ctx);

    const char *getName() const override { return "MirBlockLayoutPass"; }
    MirPassIterationPlace getIterationPlace() const override { return MirPassIterationPlace::Function; }
    void printResult() override {}
    void reset() override {}

    MirPassResult run(IntrusiveLinkedList<class MirBlock>::const_iterator /*it*/, class MirPassManager * /*pm*/) override
    {
        return { .m_modifiedMir = false, .m_executed = false, .m_succeeded = true };
    }

    MirPassResult run(IntrusiveLinkedList<class MirFunction>::const_iterator it,
                      class MirPassManager *passManager) override;

  private:
    class MirBuilderContext *m_ctx{ nullptr };
};

#endif // EZTRIPLE_MIR_BLOCK_LAYOUT_PASS_H
