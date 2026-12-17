#include "MirPasses/Passes/MirLicmPass.h"
#include "Target/IMirTargetTransformInfo.h"
#include "Block/MirBlock.h"
#include "Block/MirBlockBuilder.h"
#include "Builder/MirBuilderContext.h"
#include "Diagnostics/DiagnosticCollector.h"
#include "Function/MirFunction.h"
#include "Function/MirFunctionRegisterInfo.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionBuilder.h"
#include "Instruction/MirTargetInstructionDesc.h"
#include "MirPasses/MirPassManager.h"
#include "MirPasses/Passes/CodeFlowAnalysisPass.h"
#include "MirPasses/Passes/MirAliasAnalysisPass.h"
#include "Operand/MirOperandBuilder.h"
#include "Operand/MirOperands.h"
#include "Type/MirType.h"
#include <algorithm>
#include <unordered_set>
#include <vector>

namespace
{

uint64_t typeSizeBytes(const MirType *type)
{
    if (!type)
        return 0;
    const size_t bits = type->getTotalSizeInBits();
    return bits == 0 ? 0 : static_cast<uint64_t>((bits + 7) / 8);
}

bool hasEhInstruction(const MirBlock *block)
{
    if (!block)
        return false;
    for (const MirInstruction *inst : block->getInstructions())
    {
        const MirInstructionOpCode op = inst->getOpCode();
        if (op == MirInstructionOpCode::TRY || op == MirInstructionOpCode::CATCH || op == MirInstructionOpCode::THROW)
            return true;
    }
    return false;
}

MirInstructionFlags effectiveFlags(const MirInstruction *inst)
{
    MirInstructionFlags flags = inst->getFlags();
    if (inst->getTargetDesc())
        flags = flags | inst->getTargetDesc()->getTargetFlags();
    return flags;
}

bool isConditionalFallthroughBranch(const MirInstruction *inst, MirInstructionFlags flags)
{
    if (!(flags & MirInstructionFlags::IsBranch))
        return false;
    if (inst->getOpCode() == MirInstructionOpCode::BR_COND)
        return false;
    return (flags & MirInstructionFlags::IsConditionalBranch) || (flags & MirInstructionFlags::ReadsCPUFlags);
}

MirInstruction *getTerminatorInst(MirBlock *block)
{
    if (!block)
        return nullptr;
    for (MirInstruction *inst : block->getInstructions())
    {
        const MirInstructionFlags flags = effectiveFlags(inst);
        if ((flags & MirInstructionFlags::IsReturn) ||
            ((flags & MirInstructionFlags::IsBranch) && !isConditionalFallthroughBranch(inst, flags)) ||
            ((flags & MirInstructionFlags::IsTerminator) && !(flags & MirInstructionFlags::IsBranch)))
        {
            return inst;
        }
    }
    return nullptr;
}

bool isNeverHoistableOpcode(MirInstructionOpCode op)
{
    switch (op)
    {
        case MirInstructionOpCode::PHI:
        case MirInstructionOpCode::ALLOC:
        case MirInstructionOpCode::DALLOC:
        case MirInstructionOpCode::CATCH:
        case MirInstructionOpCode::PUSH:
        case MirInstructionOpCode::POP:
        case MirInstructionOpCode::PUSH_ARG:
        case MirInstructionOpCode::PUSH_RET:
        case MirInstructionOpCode::POP_ARG:
        case MirInstructionOpCode::POP_RET:
        case MirInstructionOpCode::END_ARG:
        case MirInstructionOpCode::PUSH_REGS:
        case MirInstructionOpCode::POP_REGS:
        case MirInstructionOpCode::CALL:
        case MirInstructionOpCode::STORE:
        case MirInstructionOpCode::VSTORE:
        case MirInstructionOpCode::SYSCALL:
        case MirInstructionOpCode::THROW:
        case MirInstructionOpCode::TARGET_INST:
        case MirInstructionOpCode::NOP:
        case MirInstructionOpCode::HALT:
            return true;
        default:
            return false;
    }
}

bool areOperandsEqual(const MirOperand *a, const MirOperand *b)
{
    if (a == b)
        return true;
    if (!a || !b || a->getType() != b->getType())
        return false;
    if (a->getType() == MirOperandType::Register)
    {
        const auto *ra = a->get<MirRegister>();
        const auto *rb = b->get<MirRegister>();
        if (ra->isVirtual() != rb->isVirtual())
            return false;
        return ra->isVirtual() ? (ra->getRegId() == rb->getRegId())
                               : (ra->getRegId() == rb->getRegId() && ra->getMirType() == rb->getMirType());
    }
    if (a->getType() == MirOperandType::Integer)
    {
        const auto *ia = a->get<MirInteger>();
        const auto *ib = b->get<MirInteger>();
        return ia->getMirType() == ib->getMirType() && ia->getValue() == ib->getValue();
    }
    return false;
}

void rewritePhiWithPredMap(MirInstructionBuilder &instBuilder,
                           MirInstruction *phi,
                           const std::vector<std::pair<MirBlock *, MirOperand *>> &sortedEntries)
{
    MirOperand *dst = phi->getOperand(0);
    std::vector<MirOperand *> newOps;
    newOps.reserve(1 + sortedEntries.size());
    newOps.push_back(dst);
    for (const auto &entry : sortedEntries)
    {
        newOps.push_back(entry.second);
    }

    instBuilder.clearOperands(phi);
    for (MirOperand *op : newOps)
    {
        instBuilder.addOperand(phi, op);
    }
}

} // namespace

MirLicmPass::MirLicmPass(MirBuilderContext *ctx) : m_ctx(ctx) {}

const char *MirLicmPass::getName() const { return "MirLicmPass"; }

MirPassIterationPlace MirLicmPass::getIterationPlace() const { return MirPassIterationPlace::Function; }

void MirLicmPass::reset() { m_result.reset(); }

void MirLicmPass::printResult()
{
    auto diag = m_ctx->getDiagCollector();
    diag->trace(getName(),
                "LICM: {} loops processed, {} preheaders created, {} instructions hoisted",
                m_result.m_loopsProcessed,
                m_result.m_preheadersCreated,
                m_result.m_instructionsHoisted);
}

MirPassResult MirLicmPass::run(IntrusiveLinkedList<MirFunction>::const_iterator it, MirPassManager *passManager)
{
    MirFunction *func = *it;
    if (!func || func->getBlocks().empty() || !func->getEntryPoint())
    {
        return { .m_modifiedMir = false, .m_executed = true, .m_succeeded = true };
    }

    CodeFlowAnalysisPass *cfgPass = passManager ? passManager->getAnalysis<CodeFlowAnalysisPass>(m_ctx) : nullptr;
    MirAliasAnalysisPass *aaPass =
            (passManager && passManager->hasPass<MirAliasAnalysisPass>())
            ? passManager->getAnalysis<MirAliasAnalysisPass>(m_ctx)
            : nullptr;

    if (!cfgPass)
    {
        return { .m_modifiedMir = false, .m_executed = true, .m_succeeded = true };
    }

    const CodeFlowResult *cfg = cfgPass->getResult();
    const std::span<const NaturalLoop> loopsSpan = cfg->getLoops(func->getId());
    if (loopsSpan.empty())
    {
        return { .m_modifiedMir = false, .m_executed = true, .m_succeeded = true };
    }

    // Snapshot loops & RPO so we can safely create preheaders during iteration.
    std::vector<MirId> rpoOrder(cfg->getReversePostOrder(func->getId()).begin(),
                                cfg->getReversePostOrder(func->getId()).end());

    MirFunctionRegisterInfo *regInfo = func->getRegisterInfo();
    MirOperandBuilder opBuilder(m_ctx);
    MirBlockBuilder blockBuilder(m_ctx, func);
    bool modified = false;

    // Track preheaders created for inner loops so enclosing outer loops include them in membership & RPO.
    std::vector<std::unordered_set<MirId>> extraLoopBlocks(loopsSpan.size());
    auto loopContainsBlock = [&](size_t lIdx, MirId bId) -> bool
    {
        return loopsSpan[lIdx].contains(bId) || extraLoopBlocks[lIdx].find(bId) != extraLoopBlocks[lIdx].end();
    };

    for (size_t loopIdx = 0; loopIdx < loopsSpan.size(); ++loopIdx)
    {
        const NaturalLoop &loop = loopsSpan[loopIdx];
        MirBlock *header = func->getBlock(loop.m_header);
        if (!header)
            continue;

        // Collect outside predecessors of the loop header.
        std::vector<MirBlock *> outsidePreds;
        std::vector<MirBlock *> insidePreds;
        for (MirBlock *pred : header->getPredecessors())
        {
            if (loopContainsBlock(loopIdx, pred->getId()))
                insidePreds.push_back(pred);
            else
                outsidePreds.push_back(pred);
        }

        if (outsidePreds.empty())
            continue;

        // Skip loops containing exception-handling instructions.
        bool hasEh = false;
        std::vector<MirBlock *> loopBlocksInRpo;
        loopBlocksInRpo.reserve(loop.m_blocks.size() + extraLoopBlocks[loopIdx].size());
        for (MirId bId : rpoOrder)
        {
            if (!loopContainsBlock(loopIdx, bId))
                continue;
            MirBlock *blk = func->getBlock(bId);
            if (!blk)
                continue;
            if (hasEhInstruction(blk))
            {
                hasEh = true;
                break;
            }
            loopBlocksInRpo.push_back(blk);
        }
        if (hasEh)
            continue;

        ++m_result.m_loopsProcessed;

        // Fixed-point identification of loop-invariant & trap-safe hoistable instructions.
        std::unordered_set<MirInstruction *> invariantSet;
        std::vector<MirInstruction *> orderedToHoist;

        bool changed = true;
        while (changed)
        {
            changed = false;
            for (MirBlock *blk : loopBlocksInRpo)
            {
                for (MirInstruction *inst : blk->getInstructions())
                {
                    if (invariantSet.find(inst) != invariantSet.end())
                        continue;

                    const MirInstructionOpCode op = inst->getOpCode();
                    if (isNeverHoistableOpcode(op))
                        continue;

                    const MirInstructionFlags flags = effectiveFlags(inst);
                    if (flags & (MirInstructionFlags::WritesMemory | MirInstructionFlags::IsTerminator |
                                 MirInstructionFlags::IsBranch | MirInstructionFlags::IsCall |
                                 MirInstructionFlags::IsReturn | MirInstructionFlags::HasSideEffect))
                    {
                        continue;
                    }

                    // Check all operands: no physical registers, all read vregs defined outside loop or already invariant.
                    bool operandsOk = true;
                    for (size_t i = 0; i < inst->getOperandCount(); ++i)
                    {
                        MirOperand *opnd = inst->getOperand(i);
                        if (!opnd)
                            continue;

                        const MirOperandFlag opFlag = inst->getOperandFlag(i);
                        MirInstruction::visitOperandRegisters(
                                opnd,
                                opFlag,
                                [&](MirRegister *reg, MirOperandFlag effFlag)
                                {
                                    if (!operandsOk || !reg)
                                        return;
                                    if (!reg->isVirtual())
                                    {
                                        operandsOk = false;
                                        return;
                                    }
                                    if (effFlag & MirOperandFlag::Read)
                                    {
                                        MirInstruction *def = regInfo->getDef(reg->getRegId());
                                        if (def && def->getOwner() && loopContainsBlock(loopIdx, def->getOwner()->getId()))
                                        {
                                            if (invariantSet.find(def) == invariantSet.end())
                                            {
                                                operandsOk = false;
                                            }
                                        }
                                    }
                                });
                        if (!operandsOk)
                            break;
                    }
                    if (!operandsOk)
                        continue;
                    // Check whether this instruction may trap or fault.
                    // Pure, non-trapping instructions can be safely hoisted from any block in the loop;
                    // trapping instructions (LOAD/VLOAD/DIV/REM/FDIV/VDIV) require must-execute safety
                    // (in header, with no preceding CALL/HasSideEffect/MayTrap in header).
                    const bool instMayTrap =
                            (flags & (MirInstructionFlags::MayTrap | MirInstructionFlags::ReadsMemory)) ||
                            op == MirInstructionOpCode::FDIV || op == MirInstructionOpCode::VDIV;
                    bool precededByCallOrTrap = false;
                    if (instMayTrap && blk == header)
                    {
                        for (const MirInstruction *prev : header->getInstructions())
                        {
                            if (prev == inst)
                                break;
                            if (!prev || prev->isErased())
                                continue;
                            const MirInstructionFlags prevFlags = effectiveFlags(prev);
                            if (prevFlags & (MirInstructionFlags::IsCall | MirInstructionFlags::HasSideEffect |
                                             MirInstructionFlags::MayTrap))
                            {
                                precededByCallOrTrap = true;
                                break;
                            }
                        }
                    }

                    // Strict trap & speculation safety.
                    const IMirTargetTransformInfo *tti = m_ctx->getTargetTransformInfo();
                    if (op == MirInstructionOpCode::DIV || op == MirInstructionOpCode::IDIV ||
                        op == MirInstructionOpCode::SDIV || op == MirInstructionOpCode::UDIV ||
                        op == MirInstructionOpCode::REM)
                    {
                        bool safeDiv = (!tti->doesIntDivTrap()) || (blk == header && !precededByCallOrTrap);
                        if (!safeDiv && inst->getOperandCount() >= 3 && inst->getOperand(2) &&
                            inst->getOperand(2)->getType() == MirOperandType::Integer)
                        {
                            const auto *divImm = inst->getOperand(2)->get<MirInteger>();
                            const size_t bits = divImm->getValue().getBitSize();
                            if (!divImm->getValue().isZero())
                            {
                                const bool isSignedDiv = (flags & MirInstructionFlags::TreatAsSigned);
                                if (!isSignedDiv)
                                {
                                    safeDiv = true;
                                }
                                else if (bits > 0 && bits <= 64)
                                {
                                    FlexInt s = divImm->getValue();
                                    s.extend(bits, true);
                                    if (s.getI64() != -1)
                                    {
                                        safeDiv = true;
                                    }
                                }
                            }
                        }
                        if (!safeDiv)
                            continue;
                    }
                    else if (op == MirInstructionOpCode::FDIV || op == MirInstructionOpCode::VDIV)
                    {
                        if (blk != header || precededByCallOrTrap)
                            continue;
                    }
                    else if (op == MirInstructionOpCode::LOAD || op == MirInstructionOpCode::VLOAD)
                    {
                        if (blk != header || precededByCallOrTrap || !aaPass || inst->getOperandCount() < 2)
                            continue;

                        const MirOperand *dstOp = inst->getOperand(0);
                        const uint64_t sz = dstOp ? typeSizeBytes(dstOp->getMirType()) : 0;
                        const MemoryLocation loadLoc = aaPass->getLocation(func, inst->getOperand(1), sz);

                        bool loopModifies = false;
                        for (MirBlock *lb : loopBlocksInRpo)
                        {
                            for (const MirInstruction *li : lb->getInstructions())
                            {
                                const ModRefInfo mr = aaPass->getModRefInfo(func, li, loadLoc);
                                if (mr == ModRefInfo::Mod || mr == ModRefInfo::ModRef)
                                {
                                    loopModifies = true;
                                    break;
                                }
                            }
                            if (loopModifies)
                                break;
                        }
                        if (loopModifies)
                            continue;
                    }

                    invariantSet.insert(inst);
                    orderedToHoist.push_back(inst);
                    changed = true;
                }
            }
        }

        // Prune cheap rematerializable integer-constant MOVs unless consumed by another hoisted instruction:
        // hoisting a small immediate extends its live range across the loop, increasing register pressure /
        // stack spills and preventing immediate-operand folding during instruction selection.
        auto isCheapRematImmMov = [](const MirInstruction *inst) -> bool
        {
            if (!inst || inst->getOpCode() != MirInstructionOpCode::MOV || inst->getOperandCount() != 2)
                return false;
            const MirOperand *src = inst->getOperand(1);
            if (!src || src->getType() != MirOperandType::Integer)
                return false;
            const auto *imm = src->get<MirInteger>();
            if (!imm)
                return false;
            const size_t bits = imm->getValue().getBitSize();
            if (bits <= 32)
                return true;
            if (bits == 64)
            {
                const int64_t v = imm->getValue().getI64();
                return v >= std::numeric_limits<int32_t>::min() && v <= std::numeric_limits<int32_t>::max();
            }
            return false;
        };

        if (!orderedToHoist.empty())
        {
            std::unordered_set<MirId> usedByHoisted;
            for (const MirInstruction *inst : orderedToHoist)
            {
                if (isCheapRematImmMov(inst))
                    continue;
                for (size_t i = 0; i < inst->getOperandCount(); ++i)
                {
                    MirOperand *opnd = inst->getOperand(i);
                    if (!opnd)
                        continue;
                    MirInstruction::visitOperandRegisters(
                            opnd,
                            inst->getOperandFlag(i),
                            [&](MirRegister *reg, MirOperandFlag effFlag)
                            {
                                if (reg && reg->isVirtual() && (effFlag & MirOperandFlag::Read))
                                {
                                    usedByHoisted.insert(reg->getRegId());
                                }
                            });
                }
            }

            std::vector<MirInstruction *> filtered;
            filtered.reserve(orderedToHoist.size());
            for (MirInstruction *inst : orderedToHoist)
            {
                if (isCheapRematImmMov(inst))
                {
                    const MirOperand *dst = inst->getOperand(0);
                    const MirRegister *dstReg = (dst && dst->getType() == MirOperandType::Register)
                                                        ? dst->get<MirRegister>()
                                                        : nullptr;
                    if (!dstReg || usedByHoisted.find(dstReg->getRegId()) == usedByHoisted.end())
                    {
                        invariantSet.erase(inst);
                        continue;
                    }
                }
                filtered.push_back(inst);
            }
            orderedToHoist = std::move(filtered);
        }

        if (orderedToHoist.empty())
            continue;

        // Lazy preheader reuse or creation.
        MirBlock *preheader = nullptr;
        if (outsidePreds.size() == 1 && cfg->getSuccessors(outsidePreds[0]->getId()).size() == 1 &&
            !hasEhInstruction(outsidePreds[0]))
        {
            preheader = outsidePreds[0];
        }
        else
        {
            preheader = blockBuilder.build(header->getSourceRef(), "loop_preheader");
            MirInstructionBuilder phBuilder(m_ctx, preheader, InsertionType::Append);
            phBuilder.JMP(header->getSourceRef(), opBuilder.buildRef(header, header->getSourceRef()));
            ++m_result.m_preheadersCreated;

            // Redirect every outsidePred from header -> preheader.
            for (MirBlock *pred : outsidePreds)
            {
                MirInstructionBuilder pBuilder(m_ctx, pred, InsertionType::Append);
                bool hasUnconditionalTerm = false;
                for (MirInstruction *pInst : pred->getInstructions())
                {
                    const MirInstructionFlags pFlags = effectiveFlags(pInst);
                    if (!(pFlags & (MirInstructionFlags::IsBranch | MirInstructionFlags::IsTerminator |
                                    MirInstructionFlags::IsReturn)))
                    {
                        continue;
                    }
                    if ((pFlags & MirInstructionFlags::IsReturn) ||
                        ((pFlags & MirInstructionFlags::IsBranch) && !isConditionalFallthroughBranch(pInst, pFlags)) ||
                        ((pFlags & MirInstructionFlags::IsTerminator) && !(pFlags & MirInstructionFlags::IsBranch)))
                    {
                        hasUnconditionalTerm = true;
                    }
                    for (size_t opIdx = 0; opIdx < pInst->getOperandCount(); ++opIdx)
                    {
                        MirOperand *opnd = pInst->getOperand(opIdx);
                        if (opnd && opnd->getType() == MirOperandType::Reference)
                        {
                            if (const auto *ref = opnd->get<MirReference>();
                                ref && ref->getRefId() == header->getId())
                            {
                                pBuilder.setOperand(
                                        pInst, opIdx, opBuilder.buildRef(preheader, opnd->getSourceRef()));
                            }
                        }
                    }
                }
                if (!hasUnconditionalTerm && pred->getNext() == header)
                {
                    pBuilder.JMP(pred->getSourceRef(), opBuilder.buildRef(preheader, pred->getSourceRef()));
                }
            }

            // Set preheader's predecessors.
            std::pmr::vector<MirBlock *> phPreds(m_ctx->getGlobalAllocator());
            phPreds.assign(outsidePreds.begin(), outsidePreds.end());
            std::sort(phPreds.begin(),
                      phPreds.end(),
                      [](const MirBlock *a, const MirBlock *b) { return a->getId() < b->getId(); });
            preheader->setPredecessors(std::move(phPreds));

            // Update header's PHIs and predecessors (splitting multi-outside-pred PHIs into preheader).
            const auto &oldHeaderPreds = header->getPredecessors();
            MirInstructionBuilder hdrBuilder(m_ctx, header, InsertionType::Append);
            MirInstruction *phTerm = getTerminatorInst(preheader);

            for (MirInstruction *inst : header->getInstructions())
            {
                if (inst->getOpCode() != MirInstructionOpCode::PHI)
                    continue;
                if (inst->getOperandCount() != 1 + oldHeaderPreds.size())
                    continue;

                auto *dstReg = inst->getOperand(0) ? inst->getOperand(0)->get<MirRegister>() : nullptr;
                if (!dstReg)
                    continue;

                std::vector<std::pair<MirBlock *, MirOperand *>> outEntries;
                std::vector<std::pair<MirBlock *, MirOperand *>> inEntries;
                for (size_t i = 0; i < oldHeaderPreds.size(); ++i)
                {
                    MirBlock *p = oldHeaderPreds[i];
                    MirOperand *v = inst->getOperand(1 + i);
                    if (loopContainsBlock(loopIdx, p->getId()))
                        inEntries.emplace_back(p, v);
                    else
                        outEntries.emplace_back(p, v);
                }

                MirOperand *phIncomingVal = nullptr;
                if (outEntries.size() == 1)
                {
                    phIncomingVal = outEntries[0].second;
                }
                else
                {
                    bool allSame = true;
                    for (size_t i = 1; i < outEntries.size(); ++i)
                    {
                        if (!areOperandsEqual(outEntries[0].second, outEntries[i].second))
                        {
                            allSame = false;
                            break;
                        }
                    }
                    if (allSame)
                    {
                        phIncomingVal = outEntries[0].second;
                    }
                    else
                    {
                        std::sort(outEntries.begin(),
                                  outEntries.end(),
                                  [](const auto &a, const auto &b) { return a.first->getId() < b.first->getId(); });
                        MirRegister *phVReg = opBuilder.buildVReg(
                                dstReg->getMirType(), "", inst->getSourceRef());
                        std::vector<MirOperand *> phPhiOps;
                        phPhiOps.reserve(1 + outEntries.size());
                        phPhiOps.push_back(phVReg);
                        for (const auto &e : outEntries)
                            phPhiOps.push_back(e.second);

                        MirInstructionBuilder phPhiBuilder(m_ctx, phTerm, InsertionType::InsertBefore);
                        phPhiBuilder.build(MirInstructionOpCode::PHI, inst->getSourceRef(), phPhiOps);
                        phIncomingVal = phVReg;
                    }
                }

                inEntries.emplace_back(preheader, phIncomingVal);
                std::sort(inEntries.begin(),
                          inEntries.end(),
                          [](const auto &a, const auto &b) { return a.first->getId() < b.first->getId(); });
                rewritePhiWithPredMap(hdrBuilder, inst, inEntries);
            }

            std::pmr::vector<MirBlock *> newHeaderPreds(m_ctx->getGlobalAllocator());
            newHeaderPreds.reserve(insidePreds.size() + 1);
            for (MirBlock *p : insidePreds)
                newHeaderPreds.push_back(p);
            newHeaderPreds.push_back(preheader);
            std::sort(newHeaderPreds.begin(),
                      newHeaderPreds.end(),
                      [](const MirBlock *a, const MirBlock *b) { return a->getId() < b->getId(); });
            header->setPredecessors(std::move(newHeaderPreds));

            // Propagate the new preheader into enclosing outer loops and RPO order.
            int32_t parentIdx = loop.m_parentLoopIdx;
            while (parentIdx >= 0 && static_cast<size_t>(parentIdx) < loopsSpan.size())
            {
                extraLoopBlocks[static_cast<size_t>(parentIdx)].insert(preheader->getId());
                parentIdx = loopsSpan[static_cast<size_t>(parentIdx)].m_parentLoopIdx;
            }
            auto hdrRpoIt = std::find(rpoOrder.begin(), rpoOrder.end(), header->getId());
            rpoOrder.insert(hdrRpoIt, preheader->getId());
        }

        // Move hoistable instructions into preheader before its terminator (or at end if fallthrough).
        MirInstruction *phTerm = getTerminatorInst(preheader);
        MirInstructionBuilder moveBuilder(m_ctx, preheader, InsertionType::Append);
        for (MirInstruction *inst : orderedToHoist)
        {
            if (phTerm)
                moveBuilder.moveBefore(inst, phTerm);
            else
                moveBuilder.moveToBlockEnd(inst, preheader);
            ++m_result.m_instructionsHoisted;
            modified = true;
        }
    }

    if (modified && passManager)
    {
        passManager->invalidateAnalysis();
        if (passManager->hasPass<CodeFlowAnalysisPass>())
        {
            passManager->getAnalysis<CodeFlowAnalysisPass>(m_ctx);
        }
    }

    return { .m_modifiedMir = modified, .m_executed = true, .m_succeeded = true };
}
