#include "MirPasses/Passes/MirLoopRotatePass.h"
#include "Instruction/MirTargetInstructionDesc.h"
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
#include <format>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace
{

bool isSafeToDuplicateInHeader(const MirInstruction *inst)
{
    if (!inst || inst->isSelected() || inst->getTargetDesc() != nullptr)
        return false;

    const MirInstructionFlags flags = inst->getFlags();
    if (flags & (MirInstructionFlags::HasSideEffect | MirInstructionFlags::WritesMemory |
                 MirInstructionFlags::ReadsMemory | MirInstructionFlags::MayTrap | MirInstructionFlags::IsCall |
                 MirInstructionFlags::WritesCPUFlags | MirInstructionFlags::IsTerminator |
                 MirInstructionFlags::IsBranch | MirInstructionFlags::IsReturn))
    {
        return false;
    }

    if (inst->getOperandCount() > 0 && inst->getOperand(0) &&
        inst->getOperand(0)->getType() == MirOperandType::Register)
    {
        const MirRegister *dst = inst->getOperand(0)->get<MirRegister>();
        if (!dst || !dst->isVirtual())
            return false;
        const auto &meta = inst->getMetadata();
        if (meta.m_operandMeta.m_count > 0 && !(meta.m_operandMeta.m_slots[0].flags & MirOperandFlag::Write))
            return false;
    }

    switch (inst->getOpCode())
    {
        case MirInstructionOpCode::ALLOC:
        case MirInstructionOpCode::DALLOC:
        case MirInstructionOpCode::SYSCALL:
        case MirInstructionOpCode::THROW:
        case MirInstructionOpCode::CATCH:
        case MirInstructionOpCode::TRY:
        case MirInstructionOpCode::TARGET_INST:
        case MirInstructionOpCode::PUSH:
        case MirInstructionOpCode::POP:
        case MirInstructionOpCode::PUSH_ARG:
        case MirInstructionOpCode::PUSH_RET:
        case MirInstructionOpCode::POP_ARG:
        case MirInstructionOpCode::POP_RET:
        case MirInstructionOpCode::END_ARG:
        case MirInstructionOpCode::PUSH_REGS:
        case MirInstructionOpCode::POP_REGS:
            return false;
        default:
            return true;
    }
}

MirBlock *resolveBlockRef(MirOperand *op, MirBuilderContext *ctx)
{
    if (!op || !op->isOfType<MirReference>())
        return nullptr;
    const MirReference *ref = op->get<MirReference>();
    if (!ref || !ref->isBlock())
        return nullptr;
    return ctx->getBlockById(ref->getRefId());
}

MirOperand *remapOperand(MirOperand *op,
                         MirOperandBuilder &ob,
                         const std::unordered_map<MirId, MirOperand *> &valMap)
{
    if (!op)
        return nullptr;
    if (op->getType() == MirOperandType::Register)
    {
        if (auto *reg = op->get<MirRegister>(); reg && reg->isVirtual())
        {
            if (auto it = valMap.find(reg->getRef().getId()); it != valMap.end())
            {
                return it->second;
            }
        }
    }
    else if (op->getType() == MirOperandType::Memory)
    {
        if (auto *mem = op->get<MirMemory>())
        {
            MirRegister *base = mem->getBase();
            MirRegister *index = mem->getIndex();
            MirRegister *newBase = base;
            MirRegister *newIndex = index;
            if (base && base->isVirtual())
            {
                if (auto it = valMap.find(base->getRef().getId());
                    it != valMap.end() && it->second && it->second->getType() == MirOperandType::Register)
                {
                    newBase = it->second->get<MirRegister>();
                }
            }
            if (index && index->isVirtual())
            {
                if (auto it = valMap.find(index->getRef().getId());
                    it != valMap.end() && it->second && it->second->getType() == MirOperandType::Register)
                {
                    newIndex = it->second->get<MirRegister>();
                }
            }
            if (newBase != base || newIndex != index)
            {
                return ob.buildMem(op->getMirType(),
                                   newBase,
                                   mem->getDisplacement(),
                                   newIndex,
                                   mem->getScale(),
                                   op->getSourceRef());
            }
        }
    }
    return op;
}

bool cloneHeaderConditionInto(MirBuilderContext *ctx,
                              MirBlock *targetBlk,
                              MirInstruction *termInst,
                              const std::vector<MirInstruction *> &headerCondInsts,
                              const std::unordered_map<MirId, MirOperand *> &phiMap,
                              MirOperand *origCondOp,
                              MirBlock *trueTarget,
                              MirBlock *falseTarget)
{
    MirOperandBuilder ob(ctx);
    MirInstructionBuilder ib(ctx, termInst, InsertionType::InsertBefore);
    std::unordered_map<MirId, MirOperand *> localMap = phiMap;

    for (MirInstruction *srcInst : headerCondInsts)
    {
        const size_t nOps = srcInst->getOperandCount();
        std::vector<MirOperand *> newOps;
        newOps.reserve(nOps);
        for (size_t i = 0; i < nOps; ++i)
        {
            MirOperand *op = srcInst->getOperand(i);
            if (i == 0 && op && op->getType() == MirOperandType::Register &&
                op->get<MirRegister>()->isVirtual())
            {
                MirRegister *oldDst = op->get<MirRegister>();
                MirRegister *newDst = ob.buildVReg(oldDst->getMirType(), "rot", srcInst->getSourceRef());
                localMap[oldDst->getRef().getId()] = newDst;
                newOps.push_back(newDst);
            }
            else
            {
                newOps.push_back(remapOperand(op, ob, localMap));
            }
        }
        ib.build(srcInst->getOpCode(), srcInst->getSourceRef(), newOps);
    }

    MirOperand *newCond = remapOperand(origCondOp, ob, localMap);
    std::vector<MirOperand *> brOps = { newCond, ob.buildRef(trueTarget), ob.buildRef(falseTarget) };
    ib.build(MirInstructionOpCode::BR_COND, termInst->getSourceRef(), brOps);
    termInst->eraseFromOwner();
    return true;
}

} // namespace

MirLoopRotatePass::MirLoopRotatePass(MirBuilderContext *ctx) : m_ctx(ctx) {}

const char *MirLoopRotatePass::getName() const
{
    return "MirLoopRotatePass";
}

MirPassIterationPlace MirLoopRotatePass::getIterationPlace() const
{
    return MirPassIterationPlace::Function;
}

void MirLoopRotatePass::reset()
{
    m_rotatedCount = 0;
}

void MirLoopRotatePass::printResult()
{
    if (!m_ctx || !m_ctx->getDiagCollector())
        return;
    if (m_ctx->getDiagCollector()->isDiagEnabledForType(Diag_Debug))
    {
        m_ctx->getDiagCollector()->builder(Diag_Debug, "MirLoopRotatePass")
                << std::format("Rotated {} loops.", m_rotatedCount);
    }
}

MirPassResult MirLoopRotatePass::run(IntrusiveLinkedList<MirFunction>::const_iterator it,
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

    std::vector<NaturalLoop> loops(loopsSpan.begin(), loopsSpan.end());
    bool anyModified = false;

    for (const NaturalLoop &loop : loops)
    {
        MirBlock *header = func->getBlock(loop.m_header);
        if (!header || loop.m_blocks.empty())
            continue;

        std::unordered_set<MirId> loopBlockIds(loop.m_blocks.begin(), loop.m_blocks.end());
        MirInstruction *headerTerm = header->getInstructions().empty() ? nullptr : header->getInstructions().back();
        if (!headerTerm || headerTerm->isErased() ||
            headerTerm->getOpCode() != MirInstructionOpCode::BR_COND ||
            headerTerm->getOperandCount() < 3)
        {
            continue;
        }

        MirBlock *tBlk = resolveBlockRef(headerTerm->getOperand(1), m_ctx);
        MirBlock *fBlk = resolveBlockRef(headerTerm->getOperand(2), m_ctx);
        if (!tBlk || !fBlk || tBlk == fBlk)
            continue;

        const bool tInLoop = loopBlockIds.count(tBlk->getId()) > 0;
        const bool fInLoop = loopBlockIds.count(fBlk->getId()) > 0;
        if (tInLoop == fInLoop)
            continue;

        MirBlock *bodyBlk = tInLoop ? tBlk : fBlk;
        MirBlock *exitBlk = tInLoop ? fBlk : tBlk;

        // Keep exit SSA simple: skip if exitBlk has PHI nodes.
        bool exitHasPhi = false;
        for (MirInstruction *inst : exitBlk->getInstructions())
        {
            if (inst && !inst->isErased() && inst->getOpCode() == MirInstructionOpCode::PHI)
            {
                exitHasPhi = true;
                break;
            }
        }
        if (exitHasPhi)
            continue;

        // Require exactly 1 preheader (outside loop) and 1 latch (inside loop).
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
        if (!preTerm || preTerm->isErased() || preTerm->getOpCode() != MirInstructionOpCode::JMP ||
            resolveBlockRef(preTerm->getOperand(0), m_ctx) != header)
        {
            continue;
        }
        if (!latchTerm || latchTerm->isErased() || latchTerm->getOpCode() != MirInstructionOpCode::JMP ||
            resolveBlockRef(latchTerm->getOperand(0), m_ctx) != header)
        {
            continue;
        }

        // Collect header PHIs and non-PHI condition instructions.
        const auto headerPreds = cfg->getPredecessors(header->getId());
        std::unordered_map<MirId, MirOperand *> prePhiMap;
        std::unordered_map<MirId, MirOperand *> latchPhiMap;
        std::vector<MirInstruction *> headerCondInsts;
        std::unordered_set<MirId> headerDefs;
        std::unordered_set<MirId> headerPhiDefs;
        bool unsafeHeader = false;

        for (MirInstruction *inst : header->getInstructions())
        {
            if (!inst || inst->isErased() || inst == headerTerm)
                continue;
            if (inst->getOpCode() == MirInstructionOpCode::PHI)
            {
                MirRegister *phiDst = inst->getOpAs<MirRegister>(0);
                if (!phiDst)
                {
                    unsafeHeader = true;
                    break;
                }
                MirOperand *preVal = nullptr;
                MirOperand *latchVal = nullptr;
                if (inst->getOperandCount() == 3 && headerPreds.size() == 2)
                {
                    if (headerPreds[0] == preheader->getId() && headerPreds[1] == latch->getId())
                    {
                        preVal = inst->getOperand(1);
                        latchVal = inst->getOperand(2);
                    }
                    else if (headerPreds[0] == latch->getId() && headerPreds[1] == preheader->getId())
                    {
                        latchVal = inst->getOperand(1);
                        preVal = inst->getOperand(2);
                    }
                }
                else if (inst->getOperandCount() >= 5)
                {
                    for (size_t i = 1; i + 1 < inst->getOperandCount(); i += 2)
                    {
                        MirBlock *inBlk = resolveBlockRef(inst->getOperand(i + 1), m_ctx);
                        if (inBlk == preheader)
                            preVal = inst->getOperand(i);
                        else if (inBlk == latch)
                            latchVal = inst->getOperand(i);
                    }
                }
                if (!preVal || !latchVal)
                {
                    unsafeHeader = true;
                    break;
                }
                prePhiMap[phiDst->getRef().getId()] = preVal;
                latchPhiMap[phiDst->getRef().getId()] = latchVal;
                headerPhiDefs.insert(phiDst->getRef().getId());
            }
            else
            {
                if (!isSafeToDuplicateInHeader(inst))
                {
                    unsafeHeader = true;
                    break;
                }
                if (inst->getOperandCount() > 0 && inst->getOperand(0) &&
                    inst->getOperand(0)->getType() == MirOperandType::Register)
                {
                    headerDefs.insert(inst->getOperand(0)->get<MirRegister>()->getRef().getId());
                }
                headerCondInsts.push_back(inst);
            }
        }
        if (unsafeHeader || headerCondInsts.size() > 12)
            continue;

        // Ensure no non-PHI header def is used outside header, and no header PHI is used outside the loop
        // (since after rotation preheader may bypass header directly to exitBlk).
        bool usedOutsideHeader = false;
        if (!headerDefs.empty() || !headerPhiDefs.empty())
        {
            for (MirBlock *blk : func->getBlocks())
            {
                if (!blk || blk == header)
                    continue;
                const bool outsideLoop = (loopBlockIds.count(blk->getId()) == 0);
                for (MirInstruction *inst : blk->getInstructions())
                {
                    if (!inst || inst->isErased())
                        continue;
                    for (size_t i = 0; i < inst->getOperandCount(); ++i)
                    {
                        MirOperand *op = inst->getOperand(i);
                        if (op && op->getType() == MirOperandType::Register)
                        {
                            const MirId rid = op->get<MirRegister>()->getRef().getId();
                            if (headerDefs.count(rid) > 0 || (outsideLoop && headerPhiDefs.count(rid) > 0))
                            {
                                usedOutsideHeader = true;
                                break;
                            }
                        }
                    }
                    if (usedOutsideHeader)
                        break;
                }
                if (usedOutsideHeader)
                    break;
            }
        }
        if (usedOutsideHeader)
            continue;

        MirBlock *trueTarget = tInLoop ? header : exitBlk;
        MirBlock *falseTarget = tInLoop ? exitBlk : header;
        MirOperand *origCondOp = headerTerm->getOperand(0);

        cloneHeaderConditionInto(m_ctx, preheader, preTerm, headerCondInsts, prePhiMap,
                                 origCondOp, trueTarget, falseTarget);
        cloneHeaderConditionInto(m_ctx, latch, latchTerm, headerCondInsts, latchPhiMap,
                                 origCondOp, trueTarget, falseTarget);

        // Replace header's BR_COND with unconditional JMP bodyBlk and erase dead cond insts.
        MirOperandBuilder ob(m_ctx);
        MirInstructionBuilder hib(m_ctx, headerTerm, InsertionType::InsertBefore);
        hib.JMP(ob.buildRef(bodyBlk));
        headerTerm->eraseFromOwner();
        for (MirInstruction *deadInst : headerCondInsts)
        {
            deadInst->eraseFromOwner();
        }

        ++m_rotatedCount;
        anyModified = true;
    }

    return { .m_modifiedMir = anyModified, .m_executed = true, .m_succeeded = true };
}
