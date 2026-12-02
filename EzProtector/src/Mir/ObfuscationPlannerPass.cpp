#include "Mir/ObfuscationPlannerPass.h"
#include "Block/MirBlock.h"
#include "Builder/MirBuilderContext.h"
#include "Function/MirFunction.h"
#include <sstream>

namespace EzProtector
{

ProtectionPassResult ObfuscationPlannerPass::runOnMir(MirBuilderContext &mir, ProtectionContext &ctx)
{
    ProtectionPassResult result;
    result.executed = true;
    result.succeeded = true;

    const auto &policy = ctx.getPolicy();
    size_t eligibleFunctions = 0;
    size_t totalBlocks = 0;

    for (auto it = mir.getFunctions().begin(); it != mir.getFunctions().end(); ++it)
    {
        MirFunction *fn = *it;
        if (!fn || fn->isDeclaration())
        {
            continue;
        }
        if (const auto rule = policy.resolveRuleForSymbol(fn->getName()))
        {
            if (rule->exclude)
            {
                continue;
            }
        }
        ++eligibleFunctions;
        totalBlocks += fn->getBlocks().size();
    }

    std::ostringstream oss;
    oss << "analyzed " << eligibleFunctions << " function(s), " << totalBlocks << " block(s)";
    result.summary = oss.str();
    return result;
}

} // namespace EzProtector
