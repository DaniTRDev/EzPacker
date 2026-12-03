#include "Virtualizer/VirtualizationPlannerPass.h"
#include "Builder/MirBuilderContext.h"
#include "Function/MirFunction.h"
#include "Virtualizer/VmBytecodeEngine.h"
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
    ctx.setVmOpcodeTable(opcodeTable);

    size_t planned = 0;
    size_t compiled = 0;
    size_t totalMba = 0;
    size_t totalConst = 0;
    size_t totalOpaque = 0;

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
        if (const auto *tag = ctx.findFunctionTag(fnName))
        {
            if (tag->excludeVirtualize)
            {
                continue;
            }
        }
        if (const auto rule = policy.resolveRuleForSymbol(fnName))
        {
            if (rule->exclude)
            {
                continue;
            }
        }

        const size_t blockCount = fn->getBlocks().size();
        const VmCompileOptions opts = VmCompileOptions::fromPolicy(policy, subRng.nextU64());
        std::string compileErr;
        if (auto modOpt = VmBytecodeCompiler::compile(*fn, opcodeTable, opts, compileErr, &mir))
        {
            modOpt->vmKind = vcfg.vmKind;
            totalMba += modOpt->mbaExpansions;
            totalConst += modOpt->encryptedConstants;
            totalOpaque += modOpt->opaquePredicates;
            ctx.getVirtualizationPlans().push_back(
                    { std::string(fnName), blockCount, modOpt->encryptedBytecode.size(), vcfg.vmKind });
            if (policy.enableDebugInfo)
            {
                ctx.getDebugInfo().recordEvent({ std::string(getId()),
                                                 std::string(fnName),
                                                 "",
                                                 "VM_COMPILE",
                                                 "compiled " + std::to_string(modOpt->encryptedBytecode.size()) +
                                                         "B bytecode, " + std::to_string(modOpt->debugMappings.size()) +
                                                         " debug mappings" });
            }
            ctx.getVirtualizedModules().push_back(std::move(*modOpt));
            ++compiled;
        }
        else
        {
            ctx.getVirtualizationPlans().push_back(
                    { std::string(fnName), blockCount, blockCount * 24 + 16, vcfg.vmKind });
        }
        ++planned;
    }

    result.modified = (compiled > 0);
    std::ostringstream oss;
    oss << "planned " << planned << ", compiled " << compiled << " VM module(s) (mba=" << totalMba
        << ", constEnc=" << totalConst << ", opaque=" << totalOpaque << ")";
    result.summary = oss.str();
    return result;
}

} // namespace EzProtector
