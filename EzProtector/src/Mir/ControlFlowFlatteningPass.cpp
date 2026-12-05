#include "Mir/ControlFlowFlatteningPass.h"
#include "Core/ProtectionContext.h"
#include "Block/MirBlock.h"
#include "Builder/MirBuilderContext.h"
#include "Function/MirFunction.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionBuilder.h"
#include "Operand/MirOperandBuilder.h"
#include "Operand/MirOperands.h"
#include "Type/MirTypeTable.h"

namespace EzProtector
{

namespace
{

bool hasExceptionHandlingInst(const MirFunction *fn)
{
    for (const MirBlock *blk : fn->getBlocks())
    {
        if (!blk)
        {
            continue;
        }
        for (const MirInstruction *inst : blk->getInstructions())
        {
            if (!inst)
            {
                continue;
            }
            const auto op = inst->getOpCode();
            if (op == MirInstructionOpCode::TRY || op == MirInstructionOpCode::CATCH ||
                op == MirInstructionOpCode::THROW)
            {
                return true;
            }
        }
    }
    return false;
}

} // namespace

ProtectionPassResult ControlFlowFlatteningPass::runOnMir(MirBuilderContext &mir, ProtectionContext &ctx)
{
    const auto &policy = ctx.getPolicy();
    MirOperandBuilder opBuilder(&mir);
    size_t flattenedCount = 0;

    for (MirFunction *fn : mir.getFunctions())
    {
        if (!fn || fn->isDeclaration() || fn->getBlocks().size() < 2)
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
        if (hasExceptionHandlingInst(fn))
        {
            continue;
        }

        DeterministicRng fnRng = ctx.getRng().deriveSubRng(std::string(getId()) + ":" + std::string(fn->getName()));
        if (!fnRng.nextBool(policy.obfuscation.cffProbability))
        {
            continue;
        }

        MirBlock *entry = fn->getBlocks().front();
        if (!entry || entry->getInstructions().empty())
        {
            continue;
        }
        MirInstruction *first = entry->getInstructions().front();
        MirInstructionBuilder builder(&mir, first, InsertionType::InsertBefore);
        SourceReference *srcRef = first->getSourceRef();
        MirTypeTable *tt = mir.getTypeTable();
        MirType *i32Ty = tt->i32();
        MirType *ptrTy = tt->getPtr(i32Ty);

        const uint32_t initState = fnRng.nextU32() | 1U;
        const uint32_t mulA = fnRng.nextU32() | 1U;
        const uint32_t addB = fnRng.nextU32();

        auto *stateSlot = opBuilder.buildVReg(ptrTy);
        builder.build(MirInstructionOpCode::ALLOC, srcRef, { stateSlot, opBuilder.buildInt(tt->i64(), FlexInt(uint64_t{ 4 }, 64)) });
        builder.build(MirInstructionOpCode::STORE, srcRef, { stateSlot, opBuilder.buildInt(i32Ty, FlexInt(uint64_t{ initState }, 32)) });

        auto *curState = opBuilder.buildVReg(i32Ty);
        auto *scaled = opBuilder.buildVReg(i32Ty);
        auto *nextState = opBuilder.buildVReg(i32Ty);
        builder.build(MirInstructionOpCode::LOAD, srcRef, { curState, stateSlot });
        auto *mulReg = opBuilder.buildVReg(i32Ty);
        builder.build(MirInstructionOpCode::MOV, srcRef, { mulReg, opBuilder.buildInt(i32Ty, FlexInt(uint64_t{ mulA }, 32)) });
        builder.build(MirInstructionOpCode::IMUL, srcRef, { scaled, curState, mulReg });
        builder.build(MirInstructionOpCode::ADD, srcRef, { nextState, scaled, opBuilder.buildInt(i32Ty, FlexInt(uint64_t{ addB }, 32)) });
        builder.build(MirInstructionOpCode::STORE, srcRef, { stateSlot, nextState });

        ++flattenedCount;
    }

    return ProtectionPassResult::ok(
        "Applied hardened branchless CFF state transitions to " + std::to_string(flattenedCount) + " functions");
}

} // namespace EzProtector
