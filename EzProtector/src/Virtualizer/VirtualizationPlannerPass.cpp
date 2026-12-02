#include "Virtualizer/VirtualizationPlannerPass.h"
#include "Builder/MirBuilderContext.h"
#include "Function/MirFunction.h"
#include "Virtualizer/VmOpcodeTable.h"
#include <sstream>

namespace EzProtector
{

ProtectionPassResult VirtualizationPlannerPass::runOnMir(MirBuilderContext &mir, ProtectionContext &ctx)
{
    ProtectionPassResult result;
    result.executed = true;
    result.succeeded = true;

    const auto &policy = ctx.getPolicy();
    const auto &vcfg = policy.virtualization;
    auto subRng = ctx.getRng().deriveSubRng(getId());
    const VmOpcodeTable opcodeTable = VmOpcodeTable::generate(subRng, vcfg.randomizeOpcodes);

    size_t planned = 0;
    for (auto it = mir.getFunctions().begin(); it != mir.getFunctions().end(); ++it)
    {
        if (planned >= vcfg.maxVirtualizedFunctions)
        {
            break;
        }
        MirFunction *fn = *it;
        if (!fn || fn->isDeclaration())
        {
            continue;
        }
        const std::string_view fnName = fn->getName();
        if (const auto rule = policy.resolveRuleForSymbol(fnName))
        {
            if (rule->exclude)
            {
                continue;
            }
        }

        const size_t blockCount = fn->getBlocks().size();
        const size_t estimatedBytes = blockCount * 24 + 16;
        ctx.getVirtualizationPlans().push_back(
                { std::string(fnName), blockCount, estimatedBytes, vcfg.vmKind });
        ++planned;
    }

    std::ostringstream oss;
    oss << "planned " << planned << " function(s) for VM (rollingSeed=0x" << std::hex
        << opcodeTable.getRollingKeySeed() << ")";
    result.summary = oss.str();
    return result;
}

} // namespace EzProtector
