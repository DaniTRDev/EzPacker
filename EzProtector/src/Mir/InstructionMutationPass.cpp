#include "Mir/InstructionMutationPass.h"
#include "Core/ProtectionContext.h"
#include "Block/MirBlock.h"
#include "Builder/MirBuilderContext.h"
#include "Function/MirFunction.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionBuilder.h"

namespace EzProtector
{

ProtectionPassResult InstructionMutationPass::runOnMir(MirBuilderContext &mir, ProtectionContext &ctx)
{
    const auto &policy = ctx.getPolicy();
    size_t mutatedCount = 0;

    for (MirFunction *fn : mir.getFunctions())
    {
        if (!fn || fn->isDeclaration())
        {
            continue;
        }
        size_t fnInstCount = 0;
        for (const auto *b : fn->getBlocks())
        {
            if (b)
            {
                fnInstCount += b->getInstrCount();
            }
        }
        if (fnInstCount > 1024)
        {
            continue;
        }
        size_t fnMutated = 0;
        MirBuilderContext::setActiveFunction(fn);
        DeterministicRng fnRng = ctx.getRng().deriveSubRng(std::string(getId()) + ":" + std::string(fn->getName()));

        for (MirBlock *blk : fn->getBlocks())
        {
            if (!blk)
            {
                continue;
            }
            std::vector<MirInstruction *> snapshot;
            for (MirInstruction *inst : blk->getInstructions())
            {
                if (!inst || inst->getOperandCount() != 3)
                {
                    continue;
                }
                const auto op = inst->getOpCode();
                MirOperand *lhs = inst->getOperand(1);
                MirOperand *rhs = inst->getOperand(2);
                if (!lhs || !rhs || !lhs->get<MirRegister>() || !rhs->get<MirRegister>())
                {
                    continue;
                }
                if ((op == MirInstructionOpCode::ADD || op == MirInstructionOpCode::MUL ||
                     op == MirInstructionOpCode::AND || op == MirInstructionOpCode::OR ||
                     op == MirInstructionOpCode::XOR) &&
                    fnRng.nextBool(policy.obfuscation.mutationRate))
                {
                    snapshot.push_back(inst);
                }
            }
            for (MirInstruction *inst : snapshot)
            {
                if (fnMutated >= 64)
                {
                    break;
                }
                const auto op = inst->getOpCode();
                MirInstructionBuilder builder(&mir, inst, InsertionType::InsertBefore);
                MirOperand *dst = inst->getOperand(0);
                MirOperand *lhs = inst->getOperand(1);
                MirOperand *rhs = inst->getOperand(2);
                builder.build(op, inst->getSourceRef(), { dst, rhs, lhs });
                inst->eraseFromOwner();
                ++mutatedCount;
                ++fnMutated;
            }
        }
    }
    MirBuilderContext::setActiveFunction(nullptr);

    return ProtectionPassResult::ok("Mutated " + std::to_string(mutatedCount) + " MIR instructions");
}

} // namespace EzProtector
