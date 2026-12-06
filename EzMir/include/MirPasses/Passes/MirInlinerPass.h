#ifndef EZMIR_MIR_INLINER_PASS_H
#define EZMIR_MIR_INLINER_PASS_H

#include "EzMirCommon.h"
#include "MirPasses/IMirTransformPass.h"

/**
 * Configuration thresholds for module-level function inlining.
 */
struct MirInlinerConfig
{
    size_t m_maxCalleeInsts{ 40 };             ///< Default instruction count threshold for general callees.
    size_t m_singleCallInternalMaxInsts{ 200 }; ///< Higher threshold for static/Internal callees with 1 call site.
    size_t m_maxCallerInsts{ 800 };            ///< Maximum caller instruction count after inlining.
    size_t m_maxInlineDepth{ 4 };              ///< Maximum nested inline expansion depth.
};

/**
 * Module-level pre-SSA function inlining pass.
 *
 * Scans all defined functions in the MirBuilderContext, builds a lightweight
 * direct-call graph, and inlines eligible small or single-call-site static
 * callees bottom-up before per-function Mem2Reg and SSA construction.
 */
class MirInlinerPass : public IMirTransformPass
{
  public:
    explicit MirInlinerPass(class MirBuilderContext *ctx, MirInlinerConfig config = {});

    const char *getName() const override;
    MirPassIterationPlace getIterationPlace() const override;
    void printResult() override;
    void reset() override;

    MirPassResult runOnModule(class MirBuilderContext *ctx, class MirPassManager *passManager) override;

    size_t getInlinedCount() const { return m_inlinedCount; }

  private:
    class MirBuilderContext *m_ctx{ nullptr };
    MirInlinerConfig m_config;
    size_t m_inlinedCount{ 0 };
};

#endif // EZMIR_MIR_INLINER_PASS_H
