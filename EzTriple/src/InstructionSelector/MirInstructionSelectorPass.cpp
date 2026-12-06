#include "InstructionSelector/MirInstructionSelectorPass.h"
#include "Block/MirBlock.h"
#include "Block/MirBlockBuilder.h"
#include "Builder/MirBuilderContext.h"
#include "Descriptors/TargetDesc.h"
#include "Function/MirFunction.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionBuilder.h"
#include "InstructionSelector/MirInstructionSelector.h"
#include "MirPasses/MirPassManager.h"
#include "Operand/MirOperandBuilder.h"
#include "Operand/MirOperands.h"
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace
{

bool splitCriticalPhiEdges(MirBuilderContext *ctx, MirFunction *func)
{
    if (!ctx || !func)
    {
        return false;
    }

    bool anySplit = false;

    std::vector<MirBlock *> phiBlocks;
    for (MirBlock *b : func->getBlocks())
    {
        if (!b || b->getPredecessors().size() <= 1)
        {
            continue;
        }
        bool hasPhi = false;
        for (MirInstruction *inst : b->getInstructions())
        {
            if (inst && inst->getOpCode() == MirInstructionOpCode::PHI)
            {
                hasPhi = true;
                break;
            }
        }
        if (hasPhi)
        {
            phiBlocks.push_back(b);
        }
    }

    MirOperandBuilder ob(ctx);
    MirBlockBuilder bb(ctx, func);

    for (MirBlock *currBlock : phiBlocks)
    {
        std::pmr::vector<MirBlock *> newPreds = currBlock->getPredecessors();
        bool predsChanged = false;

        for (size_t predIdx = 0; predIdx < newPreds.size(); ++predIdx)
        {
            MirBlock *predBlock = newPreds[predIdx];
            if (!predBlock)
            {
                continue;
            }

            bool hasBrCond = false;
            for (MirInstruction *inst : predBlock->getInstructions())
            {
                if (inst && inst->getOpCode() == MirInstructionOpCode::BR_COND)
                {
                    hasBrCond = true;
                    break;
                }
            }
            if (!hasBrCond)
            {
                continue;
            }

            MirBlock *edgeBlock = bb.build(nullptr, "phi_edge");
            MirInstructionBuilder(ctx, edgeBlock, InsertionType::Append).JMP(ob.buildRef(currBlock));
            std::pmr::vector<MirBlock *> edgePreds(ctx->getGlobalAllocator());
            edgePreds.push_back(predBlock);
            edgeBlock->setPredecessors(std::move(edgePreds));

            bool retargeted = false;
            for (MirInstruction *inst : predBlock->getInstructions())
            {
                if (!inst)
                {
                    continue;
                }
                if (inst->getOpCode() != MirInstructionOpCode::BR_COND &&
                    inst->getOpCode() != MirInstructionOpCode::JMP)
                {
                    continue;
                }
                auto &ops = inst->getOperands();
                for (size_t opIdx = 0; opIdx < ops.size(); ++opIdx)
                {
                    MirOperand *op = ops[opIdx];
                    if (op && op->isOfType<MirReference>())
                    {
                        MirReference *ref = op->get<MirReference>();
                        if (ref && ref->isBlock() && ref->getRefId() == currBlock->getId())
                        {
                            MirInstructionBuilder(ctx, inst, InsertionType::InsertBefore)
                                    .swapOperand(inst, ob.buildRef(edgeBlock), opIdx);
                            retargeted = true;
                        }
                    }
                }
            }

            if (!retargeted && predBlock->getNext() == currBlock)
            {
                MirInstructionBuilder(ctx, predBlock, InsertionType::Append).JMP(ob.buildRef(edgeBlock));
            }

            newPreds[predIdx] = edgeBlock;
            predsChanged = true;
            anySplit = true;
        }

        if (predsChanged)
        {
            currBlock->setPredecessors(std::move(newPreds));
        }
    }

    return anySplit;
}

bool eliminatePhiParallelCopyCycles(MirBuilderContext *ctx, MirFunction *func)
{
    if (!ctx || !func)
    {
        return false;
    }

    bool modified = false;
    MirOperandBuilder ob(ctx);

    for (MirBlock *currBlock : func->getBlocks())
    {
        if (!currBlock)
        {
            continue;
        }

        std::vector<MirInstruction *> phis;
        std::unordered_set<MirId> phiDstIds;
        for (MirInstruction *inst : currBlock->getInstructions())
        {
            if (!inst || inst->getOpCode() != MirInstructionOpCode::PHI)
            {
                continue;
            }
            phis.push_back(inst);
            if (inst->getOperandCount() >= 1 && inst->getOperand(0) &&
                inst->getOperand(0)->getType() == MirOperandType::Register)
            {
                if (MirRegister *dstReg = inst->getOperand(0)->get<MirRegister>(); dstReg && dstReg->isVirtual())
                {
                    phiDstIds.insert(dstReg->getRegId());
                }
            }
        }

        if (phis.size() < 2)
        {
            continue;
        }

        const auto &preds = currBlock->getPredecessors();
        for (size_t predIdx = 0; predIdx < preds.size(); ++predIdx)
        {
            MirBlock *predBlock = preds[predIdx];
            if (!predBlock)
            {
                continue;
            }

            MirInstruction *insertBeforeInst = nullptr;
            for (MirInstruction *pInst : predBlock->getInstructions())
            {
                if (!pInst)
                {
                    continue;
                }
                const MirInstructionOpCode pOp = pInst->getOpCode();
                const MirInstructionFlags pFlags = pInst->getFlags();
                if (pOp == MirInstructionOpCode::JMP || pOp == MirInstructionOpCode::BR_COND ||
                    pOp == MirInstructionOpCode::RET ||
                    (pFlags & (MirInstructionFlags::IsBranch | MirInstructionFlags::IsTerminator |
                               MirInstructionFlags::IsReturn)))
                {
                    insertBeforeInst = pInst;
                    break;
                }
            }

            std::unordered_map<MirId, MirRegister *> snapshots;
            for (MirInstruction *phi : phis)
            {
                if (phi->getOperandCount() <= 1 + predIdx)
                {
                    continue;
                }
                MirOperand *dstOp = phi->getOperand(0);
                MirOperand *inOp = phi->getOperand(1 + predIdx);
                if (!dstOp || dstOp->getType() != MirOperandType::Register || !inOp ||
                    inOp->getType() != MirOperandType::Register)
                {
                    continue;
                }
                MirRegister *dstReg = dstOp->get<MirRegister>();
                MirRegister *srcReg = inOp->get<MirRegister>();
                if (!dstReg || !dstReg->isVirtual() || !srcReg || !srcReg->isVirtual())
                {
                    continue;
                }
                if (phiDstIds.count(srcReg->getRegId()) == 0 || srcReg->getRegId() == dstReg->getRegId())
                {
                    continue;
                }

                MirRegister *tmp = nullptr;
                if (auto it = snapshots.find(srcReg->getRegId()); it != snapshots.end())
                {
                    tmp = it->second;
                }
                else
                {
                    tmp = ob.buildVReg(srcReg->getMirType(), "phi_tmp", phi->getSourceRef());
                    if (insertBeforeInst)
                    {
                        MirInstructionBuilder(ctx, insertBeforeInst, InsertionType::InsertBefore)
                                .MOV(phi->getSourceRef(), tmp, srcReg);
                    }
                    else
                    {
                        MirInstructionBuilder(ctx, predBlock, InsertionType::Append)
                                .MOV(phi->getSourceRef(), tmp, srcReg);
                    }
                    snapshots.emplace(srcReg->getRegId(), tmp);
                }

                MirInstructionBuilder(ctx, phi, InsertionType::InsertBefore)
                        .swapOperand(phi, tmp, 1 + predIdx);
                modified = true;
            }
        }
    }

    return modified;
}

} // namespace

/**
 * Stores the shared context and target descriptor used when running the pass.
 */
MirInstructionSelectorPass::MirInstructionSelectorPass(MirBuilderContext *ctx, TargetDesc *targetDesc) :
    m_ctx(ctx), m_targetDesc(targetDesc)
{
}

/// Returns the diagnostic name of this pass.
const char *MirInstructionSelectorPass::getName() const { return "MirInstructionSelectorPass"; }

/// Runs once per function rather than once per module.
MirPassIterationPlace MirInstructionSelectorPass::getIterationPlace() const { return MirPassIterationPlace::Function; }

/**
 * Selects target instructions for the function referenced by it.
 * Fails without modification when the function is null or the target has no selector.
 */
MirPassResult MirInstructionSelectorPass::run(IntrusiveLinkedList<MirFunction>::const_iterator it,
                                              MirPassManager *passManager)
{
    MirFunction *func = *it;
    if (!func)
    {
        return { .m_modifiedMir = false, .m_executed = true, .m_succeeded = false };
    }

    bool modified = false;
    MirInstructionSelector *selector =
            m_overrideSelector ? m_overrideSelector : (m_targetDesc ? m_targetDesc->getInstructionSelector() : nullptr);
    if (selector)
    {
        if (m_overrideMatcher)
        {
            selector->setAddressingModeMatcher(m_overrideMatcher);
        }
        // Split critical edges entering PHI blocks before instruction selection so selectPHI
        // never places edge-copy MOVs on a multi-successor block before a conditional branch.
        if (splitCriticalPhiEdges(m_ctx, func) && passManager)
        {
            passManager->invalidateAnalysis();
        }
        if (eliminatePhiParallelCopyCycles(m_ctx, func) && passManager)
        {
            passManager->invalidateAnalysis();
        }

        // Delegate the whole function to the target selector; it handles all blocks.
        bool ok = selector->selectFunction(m_ctx, func);
        if (!ok)
        {
            return { .m_modifiedMir = modified, .m_executed = true, .m_succeeded = false };
        }
        modified = true;
    }

    return { .m_modifiedMir = modified, .m_executed = true, .m_succeeded = true };
}
