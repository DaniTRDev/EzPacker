#include "Mir/HotLoopExclusionPass.h"
#include "Core/ProtectionContext.h"
#include "Builder/MirBuilderContext.h"
#include "Function/MirFunction.h"
#include "MirPasses/MirPassManager.h"
#include "MirPasses/Passes/CodeFlowAnalysisPass.h"

namespace EzProtector
{

ProtectionPassResult HotLoopExclusionPass::runOnMir(MirBuilderContext &mir, ProtectionContext &ctx)
{
    const auto &policy = ctx.getPolicy();
    auto &tags = ctx.getFunctionTags();
    tags.clear();

    MirPassManager cfaMgr(ctx.getDiagCollector(), ctx.getArena());
    cfaMgr.setTestMode();
    CodeFlowAnalysisPass cfaPass(&mir);

    size_t hotCount = 0;
    for (MirFunction *fn : mir.getFunctions())
    {
        if (!fn || fn->isDeclaration())
        {
            continue;
        }

        cfaMgr.runOnFunction(&cfaPass, fn, &mir);

        uint32_t maxDepth = 0;
        const auto loops = cfaPass.getResult()->getLoops(fn->getId());
        for (const auto &loop : loops)
        {
            if (loop.m_depth > maxDepth)
            {
                maxDepth = static_cast<uint32_t>(loop.m_depth);
            }
        }

        FunctionProtectionTag tag;
        tag.functionName = std::string(fn->getName());
        tag.maxLoopDepth = maxDepth;
        tag.isHotLoop = maxDepth > policy.virtualization.maxLoopDepthForVirtualization;
        tag.preferredVmProfile = policy.virtualization.vmProfile;

        if (const auto rule = policy.resolveRuleForSymbol(fn->getName()))
        {
            tag.excludeVirtualize = rule->exclude;
            tag.forceVirtualize = rule->virtualize;
        }

        if (tag.isHotLoop && !tag.forceVirtualize)
        {
            tag.excludeVirtualize = true;
            ++hotCount;
        }

        tags.push_back(std::move(tag));
        cfaPass.reset();
    }

    return ProtectionPassResult::ok(
        "Analyzed " + std::to_string(tags.size()) + " functions (" + std::to_string(hotCount) +
        " tagged as hot-loop excluded)");
}

} // namespace EzProtector
