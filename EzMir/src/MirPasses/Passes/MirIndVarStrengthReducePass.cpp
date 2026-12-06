#include "MirPasses/Passes/MirIndVarStrengthReducePass.h"
#include "Block/MirBlock.h"
#include "Builder/MirBuilderContext.h"
#include "Diagnostics/DiagnosticCollector.h"
#include "Function/MirFunction.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionBuilder.h"
#include "Instruction/MirInstructionSet.h"
#include "MirPasses/MirPassManager.h"
#include "MirPasses/Passes/CodeFlowAnalysisPass.h"
#include "Operand/MirOperandBuilder.h"
#include "Operand/MirOperands.h"
#include "Type/MirType.h"
#include <format>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace
{

MirBlock *resolveBlockRef(MirOperand *op, MirBuilderContext *ctx)
{
    if (!op || !op->isOfType<MirReference>())
        return nullptr;
    const MirReference *ref = op->get<MirReference>();
    if (!ref || !ref->isBlock())
        return nullptr;
    return ctx->getBlockById(ref->getRefId());
}

struct BasicIV
{
    MirRegister *m_phiDst{ nullptr };
    MirOperand *m_initOp{ nullptr };
    int64_t m_step{ 0 };
};

} // namespace

MirIndVarStrengthReducePass::MirIndVarStrengthReducePass(MirBuilderContext *ctx) : m_ctx(ctx) {}

const char *MirIndVarStrengthReducePass::getName() const
{
    return "MirIndVarStrengthReducePass";
}

MirPassIterationPlace MirIndVarStrengthReducePass::getIterationPlace() const
{
    return MirPassIterationPlace::Function;
}

void MirIndVarStrengthReducePass::reset()
{
    m_reducedCount = 0;
}

void MirIndVarStrengthReducePass::printResult()
{
    if (!m_ctx || !m_ctx->getDiagCollector())
        return;
    if (m_ctx->getDiagCollector()->isDiagEnabledForType(Diag_Debug))
    {
        m_ctx->getDiagCollector()->builder(Diag_Debug, "MirIndVarStrengthReducePass")
                << std::format("Strength-reduced {} induction variable multiplies.", m_reducedCount);
    }
}

MirPassResult MirIndVarStrengthReducePass::run(IntrusiveLinkedList<MirFunction>::const_iterator it,
                                               MirPassManager *passManager)
{
    MirFunction *func = *it;
    if (!func || func->getBlocks().empty() || !passManager)
    {
        return { .m_modifiedMir = false, .m_executed = true, .m_succeeded = true };
    }

    auto *cfgPass = passManager->getAnalysis<CodeFlowAnalysisPass>(m_ctx);
    if (!cfgPass)
    {
        return { .m_modifiedMir = false, .m_executed = false, .m_succeeded = false };
    }

    const CodeFlowResult *cfg = cfgPass->getResult();
    const std::span<const NaturalLoop> loopsSpan = cfg->getLoops(func->getId());
    if (loopsSpan.empty())
    {
        return { .m_modifiedMir = false, .m_executed = true, .m_succeeded = true };
    }

    bool anyModified = false;

    for (const NaturalLoop &loop : loopsSpan)
    {
        MirBlock *header = func->getBlock(loop.m_header);
        if (!header || loop.m_blocks.empty())
            continue;

        std::unordered_set<MirId> loopBlockIds(loop.m_blocks.begin(), loop.m_blocks.end());

        MirBlock *preheader = nullptr;
        MirBlock *latch = nullptr;
        bool badPreds = false;
        for (MirId predId : cfg->getPredecessors(header->getId()))
        {
            MirBlock *pred = func->getBlock(predId);
            if (!pred)
                continue;
            if (loopBlockIds.count(pred->getId()) > 0)
            {
                if (latch) { badPreds = true; break; }
                latch = pred;
            }
            else
            {
                if (preheader) { badPreds = true; break; }
                preheader = pred;
            }
        }
        if (badPreds || !preheader || !latch || preheader == header || latch == header)
            continue;

        MirInstruction *preTerm = preheader->getInstructions().empty() ? nullptr : preheader->getInstructions().back();
        MirInstruction *latchTerm = latch->getInstructions().empty() ? nullptr : latch->getInstructions().back();
        if (!preTerm || !latchTerm)
            continue;

        // Map register id -> defining instruction inside loop.
        std::unordered_map<MirId, MirInstruction *> defInLoop;
        for (MirId bId : loop.m_blocks)
        {
            MirBlock *blk = func->getBlock(bId);
            if (!blk)
                continue;
            for (MirInstruction *inst : blk->getInstructions())
            {
                if (!inst || inst->isErased() || inst->getOperandCount() == 0)
                    continue;
                if (auto *dst = inst->getOpAs<MirRegister>(0))
                {
                    defInLoop[dst->getRef().getId()] = inst;
                }
            }
        }

        // 1. Identify basic induction variables in header.
        std::unordered_map<MirId, BasicIV> basicIVs;
        for (MirInstruction *inst : header->getInstructions())
        {
            if (!inst || inst->isErased() || inst->getOpCode() != MirInstructionOpCode::PHI || inst->getOperandCount() < 5)
                continue;
            MirRegister *phiDst = inst->getOpAs<MirRegister>(0);
            if (!phiDst)
                continue;

            MirOperand *initOp = nullptr;
            MirOperand *nextOp = nullptr;
            for (size_t i = 1; i + 1 < inst->getOperandCount(); i += 2)
            {
                MirBlock *inBlk = resolveBlockRef(inst->getOperand(i + 1), m_ctx);
                if (inBlk == preheader)
                    initOp = inst->getOperand(i);
                else if (inBlk == latch)
                    nextOp = inst->getOperand(i);
            }
            if (!initOp || !nextOp || nextOp->getType() != MirOperandType::Register)
                continue;

            auto defIt = defInLoop.find(nextOp->get<MirRegister>()->getRef().getId());
            if (defIt == defInLoop.end())
                continue;
            MirInstruction *stepInst = defIt->second;
            if (stepInst->getOpCode() != MirInstructionOpCode::ADD || stepInst->getOperandCount() < 3)
                continue;

            MirOperand *s1 = stepInst->getOperand(1);
            MirOperand *s2 = stepInst->getOperand(2);
            int64_t stepVal = 0;
            if (s1 && s1->getType() == MirOperandType::Register &&
                s1->get<MirRegister>()->getRef().getId() == phiDst->getRef().getId() &&
                s2 && s2->getType() == MirOperandType::Integer)
            {
                stepVal = s2->get<MirInteger>()->getValue().getI64();
            }
            else if (s2 && s2->getType() == MirOperandType::Register &&
                     s2->get<MirRegister>()->getRef().getId() == phiDst->getRef().getId() &&
                     s1 && s1->getType() == MirOperandType::Integer)
            {
                stepVal = s1->get<MirInteger>()->getValue().getI64();
            }
            else
            {
                continue;
            }

            if (stepVal != 0)
            {
                basicIVs[phiDst->getRef().getId()] = BasicIV{ phiDst, initOp, stepVal };
            }
        }

        if (basicIVs.empty())
            continue;

        // 2. Find MUL/IMUL of basic IV by a constant stride inside the loop.
        MirOperandBuilder ob(m_ctx);
        for (MirId bId : loop.m_blocks)
        {
            MirBlock *blk = func->getBlock(bId);
            if (!blk)
                continue;
            for (MirInstruction *inst : blk->getInstructions())
            {
                if (!inst || inst->isErased())
                    continue;
                const auto opc = inst->getOpCode();
                if ((opc != MirInstructionOpCode::MUL && opc != MirInstructionOpCode::IMUL) ||
                    inst->getOperandCount() < 3)
                {
                    continue;
                }
                MirRegister *mulDst = inst->getOpAs<MirRegister>(0);
                if (!mulDst || !mulDst->getMirType())
                    continue;

                MirOperand *op1 = inst->getOperand(1);
                MirOperand *op2 = inst->getOperand(2);
                MirId ivId = MIRID_INVALID;
                int64_t stride = 0;

                if (op1 && op1->getType() == MirOperandType::Register && op2 && op2->getType() == MirOperandType::Integer)
                {
                    ivId = op1->get<MirRegister>()->getRef().getId();
                    stride = op2->get<MirInteger>()->getValue().getI64();
                }
                else if (op2 && op2->getType() == MirOperandType::Register && op1 && op1->getType() == MirOperandType::Integer)
                {
                    ivId = op2->get<MirRegister>()->getRef().getId();
                    stride = op1->get<MirInteger>()->getValue().getI64();
                }
                else
                {
                    continue;
                }

                if (stride == 0 || stride == 1)
                    continue;

                auto ivIt = basicIVs.find(ivId);
                if (ivIt == basicIVs.end())
                    continue;
                const BasicIV &iv = ivIt->second;

                // Only strength-reduce when types match to avoid implicit width mismatches.
                if (iv.m_phiDst->getMirType() != mulDst->getMirType())
                    continue;

                MirType *ty = mulDst->getMirType();
                const int64_t accStep = iv.m_step * stride;

                MirOperand *initAccOp = nullptr;
                if (iv.m_initOp->getType() == MirOperandType::Integer)
                {
                    const int64_t initVal = iv.m_initOp->get<MirInteger>()->getValue().getI64();
                    initAccOp = ob.buildInt(ty, FlexInt(initVal * stride, ty->getTotalSizeInBits()));
                }
                else
                {
                    MirRegister *initAccReg = ob.buildVReg(ty, "ivsr_init", inst->getSourceRef());
                    MirInstructionBuilder preIb(m_ctx, preTerm, InsertionType::InsertBefore);
                    preIb.build(opc, inst->getSourceRef(),
                                { initAccReg, iv.m_initOp, ob.buildInt(ty, FlexInt(stride, ty->getTotalSizeInBits())) });
                    initAccOp = initAccReg;
                }

                MirRegister *accPhi = ob.buildVReg(ty, "ivsr_acc", inst->getSourceRef());
                MirRegister *accNext = ob.buildVReg(ty, "ivsr_next", inst->getSourceRef());

                MirInstruction *firstHeaderInst = header->getInstructions().empty() ? nullptr : header->getInstructions().front();
                MirInstructionBuilder hdrIb(m_ctx, firstHeaderInst, InsertionType::InsertBefore);
                hdrIb.build(MirInstructionOpCode::PHI, inst->getSourceRef(),
                            { accPhi, initAccOp, ob.buildRef(preheader), accNext, ob.buildRef(latch) });

                MirInstructionBuilder latchIb(m_ctx, latchTerm, InsertionType::InsertBefore);
                latchIb.ADD(accNext, accPhi, ob.buildInt(ty, FlexInt(accStep, ty->getTotalSizeInBits())));

                MirInstructionBuilder curIb(m_ctx, inst, InsertionType::InsertBefore);
                curIb.swapOperand(inst, accPhi, 1);
                curIb.clearOperand(inst, 2);
                inst->setOpcode(MirInstructionOpCode::MOV);

                ++m_reducedCount;
                anyModified = true;
            }
        }
    }

    return { .m_modifiedMir = anyModified, .m_executed = true, .m_succeeded = true };
}
