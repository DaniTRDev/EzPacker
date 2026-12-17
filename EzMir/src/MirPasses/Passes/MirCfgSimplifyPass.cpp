#include "MirPasses/Passes/MirCfgSimplifyPass.h"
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
#include "Operand/MirOperandBuilder.h"
#include "Operand/MirOperands.h"
#include <algorithm>
#include <unordered_set>
#include <vector>

namespace
{

constexpr size_t MaxSimplifyRounds = 6;

bool hasEhInstruction(const MirBlock *block)
{
    if (!block)
        return false;
    for (const MirInstruction *inst : block->getInstructions())
    {
        const MirInstructionOpCode op = inst->getOpCode();
        if (op == MirInstructionOpCode::TRY || op == MirInstructionOpCode::CATCH || op == MirInstructionOpCode::THROW)
        {
            return true;
        }
    }
    return false;
}

MirInstructionFlags effectiveFlags(const MirInstruction *inst)
{
    MirInstructionFlags flags = inst->getFlags();
    if (inst->getTargetDesc())
    {
        flags = flags | inst->getTargetDesc()->getTargetFlags();
    }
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

bool isBlockTerminatorInst(const MirInstruction *inst)
{
    const MirInstructionFlags flags = effectiveFlags(inst);
    if (flags & MirInstructionFlags::IsReturn)
        return true;
    if (flags & MirInstructionFlags::IsBranch)
        return !isConditionalFallthroughBranch(inst, flags);
    if (flags & MirInstructionFlags::IsTerminator)
        return true;
    return false;
}

bool blockHasExplicitTerminator(const MirBlock *block)
{
    if (!block)
        return false;
    for (const MirInstruction *inst : block->getInstructions())
    {
        if (isBlockTerminatorInst(inst))
            return true;
    }
    return false;
}

MirInstruction *getTerminatorInst(MirBlock *block)
{
    if (!block)
        return nullptr;
    for (MirInstruction *inst : block->getInstructions())
    {
        if (isBlockTerminatorInst(inst))
            return inst;
    }
    return nullptr;
}

void collectBlockSuccessors(MirFunction *func, const MirBlock *block, std::vector<MirBlock *> &outSuccs)
{
    outSuccs.clear();
    if (!func || !block)
        return;

    auto addUnique = [&outSuccs](MirBlock *b)
    {
        if (!b)
            return;
        if (std::find(outSuccs.begin(), outSuccs.end(), b) == outSuccs.end())
        {
            outSuccs.push_back(b);
        }
    };

    bool hasUnconditional = false;
    bool hasReturn = false;

    for (const MirInstruction *inst : block->getInstructions())
    {
        const MirInstructionFlags flags = effectiveFlags(inst);
        if (flags & MirInstructionFlags::IsBranch)
        {
            for (const MirOperand *op : inst->getOperands())
            {
                if (op && op->getType() == MirOperandType::Reference)
                {
                    if (const auto *ref = op->get<MirReference>())
                    {
                        if (MirBlock *target = func->getBlock(ref->getRefId()))
                        {
                            addUnique(target);
                        }
                    }
                }
            }
            if (!isConditionalFallthroughBranch(inst, flags))
            {
                hasUnconditional = true;
                break;
            }
        }
        else if (flags & MirInstructionFlags::IsReturn)
        {
            hasReturn = true;
            break;
        }
        else if (flags & MirInstructionFlags::IsTerminator)
        {
            hasUnconditional = true;
            break;
        }
    }

    if (!hasUnconditional && !hasReturn)
    {
        if (MirBlock *next = block->getNext())
        {
            addUnique(next);
        }
    }
}

bool blockHasPhis(const MirBlock *block)
{
    if (!block)
        return false;
    for (const MirInstruction *inst : block->getInstructions())
    {
        if (inst->getOpCode() == MirInstructionOpCode::PHI)
            return true;
        break;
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

void removePredecessorAndFixPhis(MirBuilderContext *ctx, MirBlock *succ, MirBlock *removedPred)
{
    if (!succ || !removedPred)
        return;

    const auto &oldPreds = succ->getPredecessors();
    std::vector<size_t> keepIndices;
    std::pmr::vector<MirBlock *> newPreds(ctx->getGlobalAllocator());
    keepIndices.reserve(oldPreds.size());
    newPreds.reserve(oldPreds.size());

    for (size_t i = 0; i < oldPreds.size(); ++i)
    {
        if (oldPreds[i] != removedPred)
        {
            keepIndices.push_back(i);
            newPreds.push_back(oldPreds[i]);
        }
    }

    if (keepIndices.size() == oldPreds.size())
    {
        return;
    }

    MirInstructionBuilder instBuilder(ctx, succ, InsertionType::Append);
    for (MirInstruction *inst : succ->getInstructions())
    {
        if (inst->getOpCode() != MirInstructionOpCode::PHI)
            continue;

        const auto &ops = inst->getOperands();
        if (ops.size() == 1 + oldPreds.size())
        {
            std::vector<std::pair<MirBlock *, MirOperand *>> entries;
            entries.reserve(keepIndices.size());
            for (size_t idx : keepIndices)
            {
                entries.emplace_back(oldPreds[idx], ops[1 + idx]);
            }
            rewritePhiWithPredMap(instBuilder, inst, entries);
        }
    }

    succ->setPredecessors(std::move(newPreds));
}

void replacePredecessorAndFixPhis(MirBuilderContext *ctx, MirBlock *succ, MirBlock *oldPred, MirBlock *newPred)
{
    if (!succ || !oldPred || !newPred || oldPred == newPred)
        return;

    const auto &oldPreds = succ->getPredecessors();
    bool foundOld = false;
    for (MirBlock *p : oldPreds)
    {
        if (p == oldPred)
        {
            foundOld = true;
            break;
        }
    }
    if (!foundOld)
        return;

    MirInstructionBuilder instBuilder(ctx, succ, InsertionType::Append);
    for (MirInstruction *inst : succ->getInstructions())
    {
        if (inst->getOpCode() != MirInstructionOpCode::PHI)
            continue;

        const auto &ops = inst->getOperands();
        if (ops.size() == 1 + oldPreds.size())
        {
            std::vector<std::pair<MirBlock *, MirOperand *>> entries;
            entries.reserve(oldPreds.size());
            for (size_t i = 0; i < oldPreds.size(); ++i)
            {
                MirBlock *p = (oldPreds[i] == oldPred) ? newPred : oldPreds[i];
                entries.emplace_back(p, ops[1 + i]);
            }
            std::sort(entries.begin(),
                      entries.end(),
                      [](const auto &a, const auto &b) { return a.first->getId() < b.first->getId(); });
            rewritePhiWithPredMap(instBuilder, inst, entries);
        }
    }

    std::pmr::vector<MirBlock *> newPreds(ctx->getGlobalAllocator());
    newPreds.reserve(oldPreds.size());
    for (MirBlock *p : oldPreds)
    {
        newPreds.push_back(p == oldPred ? newPred : p);
    }
    std::sort(newPreds.begin(),
              newPreds.end(),
              [](const MirBlock *a, const MirBlock *b) { return a->getId() < b->getId(); });
    newPreds.erase(std::unique(newPreds.begin(), newPreds.end()), newPreds.end());
    succ->setPredecessors(std::move(newPreds));
}

void addPredecessorAndFixPhis(MirBuilderContext *ctx, MirBlock *succ, MirBlock *newPred, MirBlock *copyFromPred)
{
    if (!succ || !newPred || !copyFromPred)
        return;

    const auto &oldPreds = succ->getPredecessors();
    if (std::find(oldPreds.begin(), oldPreds.end(), newPred) != oldPreds.end())
        return;

    size_t copyIdx = SIZE_MAX;
    for (size_t i = 0; i < oldPreds.size(); ++i)
    {
        if (oldPreds[i] == copyFromPred)
        {
            copyIdx = i;
            break;
        }
    }
    if (copyIdx == SIZE_MAX)
        return;

    MirInstructionBuilder instBuilder(ctx, succ, InsertionType::Append);
    for (MirInstruction *inst : succ->getInstructions())
    {
        if (inst->getOpCode() != MirInstructionOpCode::PHI)
            continue;

        const auto &ops = inst->getOperands();
        if (ops.size() == 1 + oldPreds.size())
        {
            std::vector<std::pair<MirBlock *, MirOperand *>> entries;
            entries.reserve(oldPreds.size() + 1);
            for (size_t i = 0; i < oldPreds.size(); ++i)
            {
                entries.emplace_back(oldPreds[i], ops[1 + i]);
            }
            entries.emplace_back(newPred, ops[1 + copyIdx]);
            std::sort(entries.begin(),
                      entries.end(),
                      [](const auto &a, const auto &b) { return a.first->getId() < b.first->getId(); });
            rewritePhiWithPredMap(instBuilder, inst, entries);
        }
    }

    std::pmr::vector<MirBlock *> newPreds(ctx->getGlobalAllocator());
    newPreds.reserve(oldPreds.size() + 1);
    for (MirBlock *p : oldPreds)
    {
        newPreds.push_back(p);
    }
    newPreds.push_back(newPred);
    std::sort(newPreds.begin(),
              newPreds.end(),
              [](const MirBlock *a, const MirBlock *b) { return a->getId() < b->getId(); });
    succ->setPredecessors(std::move(newPreds));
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
        if (ra->isVirtual())
            return ra->getRegId() == rb->getRegId();
        return ra->getRegId() == rb->getRegId() && ra->getMirType() == rb->getMirType();
    }
    if (a->getType() == MirOperandType::Integer)
    {
        const auto *ia = a->get<MirInteger>();
        const auto *ib = b->get<MirInteger>();
        return ia->getMirType() == ib->getMirType() && ia->getValue() == ib->getValue();
    }
    return false;
}

void replaceAllVRegUses(MirBuilderContext *ctx, MirFunction *func, MirRegister *oldReg, MirRegister *newReg)
{
    MirFunctionRegisterInfo *regInfo = func->getRegisterInfo();
    const auto *usesPtr = regInfo->getUses(oldReg->getRegId());
    if (!usesPtr || usesPtr->empty())
        return;

    std::vector<MirVRegUse> usesSnapshot(usesPtr->begin(), usesPtr->end());
    MirInstructionBuilder instBuilder(ctx, static_cast<MirBlock *>(nullptr), InsertionType::Append);
    MirOperandBuilder opBuilder(ctx);

    for (const MirVRegUse &use : usesSnapshot)
    {
        MirInstruction *userInst = use.m_userInst;
        const size_t opIdx = use.m_operandIndex;
        if (!userInst || opIdx >= userInst->getOperandCount())
            continue;

        MirOperand *curOp = userInst->getOperand(opIdx);
        if (!curOp)
            continue;

        if (curOp->getType() == MirOperandType::Register)
        {
            const auto *r = curOp->get<MirRegister>();
            if (r->isVirtual() && r->getRegId() == oldReg->getRegId())
            {
                instBuilder.setOperand(userInst, opIdx, newReg);
            }
        }
        else if (curOp->getType() == MirOperandType::Memory)
        {
            const auto *mem = curOp->get<MirMemory>();
            MirRegister *base = mem->getBase();
            MirRegister *index = mem->getIndex();
            bool changed = false;
            if (base && base->isVirtual() && base->getRegId() == oldReg->getRegId())
            {
                base = newReg;
                changed = true;
            }
            if (index && index->isVirtual() && index->getRegId() == oldReg->getRegId())
            {
                index = newReg;
                changed = true;
            }
            if (changed)
            {
                MirMemory *newMem = opBuilder.buildMem(
                        mem->getMirType(), base, mem->getDisplacement(), index, mem->getScale(), mem->getSourceRef());
                instBuilder.setOperand(userInst, opIdx, newMem);
            }
        }
    }
}

void refreshCfg(MirBuilderContext *ctx, MirFunction *func, MirPassManager *passManager)
{
    if (passManager)
    {
        passManager->invalidateAnalysis();
        if (passManager->hasPass<CodeFlowAnalysisPass>())
        {
            passManager->getAnalysis<CodeFlowAnalysisPass>(ctx);
            return;
        }
    }
    CodeFlowAnalysisPass localCfg(ctx);
    MirPassManager localMgr(ctx->getDiagCollector(), ctx->getGlobalAllocator());
    localMgr.setTestMode();
    localMgr.setActiveFunction(func);
    const auto &funcs = ctx->getFunctions();
    for (auto it = funcs.begin(); it != funcs.end(); ++it)
    {
        if (*it == func)
        {
            localCfg.run(it, &localMgr);
            break;
        }
    }
}

} // namespace

MirCfgSimplifyPass::MirCfgSimplifyPass(MirBuilderContext *ctx) : m_ctx(ctx) {}

const char *MirCfgSimplifyPass::getName() const { return "MirCfgSimplifyPass"; }

MirPassIterationPlace MirCfgSimplifyPass::getIterationPlace() const { return MirPassIterationPlace::Function; }

void MirCfgSimplifyPass::reset() { m_result.reset(); }

void MirCfgSimplifyPass::printResult()
{
    auto diag = m_ctx->getDiagCollector();
    diag->trace(getName(),
                "CFG Simplify: {} const-branches, {} trivial-phis, {} unreachable-blocks, {} jump-threads, {} "
                "merged-blocks",
                m_result.m_constBranchesFolded,
                m_result.m_trivialPhisFolded,
                m_result.m_unreachableBlocksErased,
                m_result.m_jumpsThreaded,
                m_result.m_blocksMerged);
}

MirPassResult MirCfgSimplifyPass::run(IntrusiveLinkedList<MirFunction>::const_iterator it,
                                      MirPassManager *passManager)
{
    MirFunction *func = *it;
    if (!func || func->getBlocks().empty())
    {
        return { .m_modifiedMir = false, .m_executed = true, .m_succeeded = true };
    }

    // Ensure predecessors are fresh before starting.
    if (passManager && passManager->hasPass<CodeFlowAnalysisPass>())
    {
        passManager->getAnalysis<CodeFlowAnalysisPass>(m_ctx);
    }

    bool anyModified = false;
    MirFunctionRegisterInfo *regInfo = func->getRegisterInfo();
    MirOperandBuilder opBuilder(m_ctx);
    MirBlockBuilder blockBuilder(m_ctx, func);
    std::vector<MirBlock *> succsScratch;

    bool funcHasEh = false;
    for (const MirBlock *b : func->getBlocks())
    {
        if (hasEhInstruction(b))
        {
            funcHasEh = true;
            break;
        }
    }
    auto blockHasEh = [funcHasEh](const MirBlock *b) -> bool
    {
        return funcHasEh && hasEhInstruction(b);
    };

    for (size_t round = 0; round < MaxSimplifyRounds; ++round)
    {
        bool roundModified = false;

        // 1. Constant BR_COND folding.
        for (MirBlock *block : func->getBlocks())
        {
            if (blockHasEh(block))
                continue;

            MirInstruction *term = getTerminatorInst(block);
            if (!term || term->getOpCode() != MirInstructionOpCode::BR_COND || term->getOperandCount() < 3)
                continue;

            MirOperand *condOp = term->getOperand(0);
            const auto *trueRef = term->getOperand(1) ? term->getOperand(1)->get<MirReference>() : nullptr;
            const auto *falseRef = term->getOperand(2) ? term->getOperand(2)->get<MirReference>() : nullptr;
            if (!trueRef || !falseRef)
                continue;

            MirBlock *trueBlock = func->getBlock(trueRef->getRefId());
            MirBlock *falseBlock = func->getBlock(falseRef->getRefId());
            if (!trueBlock || !falseBlock)
                continue;

            MirBlock *takenBlock = nullptr;
            MirBlock *droppedBlock = nullptr;

            if (trueBlock == falseBlock)
            {
                takenBlock = trueBlock;
            }
            else if (condOp && condOp->getType() == MirOperandType::Register)
            {
                const auto *condReg = condOp->get<MirRegister>();
                if (condReg->isVirtual())
                {
                    if (MirInstruction *defInst = regInfo->getDef(condReg->getRegId()))
                    {
                        if (defInst->getOpCode() == MirInstructionOpCode::MOV && defInst->getOperandCount() >= 2 &&
                            defInst->getOperand(1)->getType() == MirOperandType::Integer)
                        {
                            const auto *imm = defInst->getOperand(1)->get<MirInteger>();
                            const bool isTrue = !imm->getValue().isZero();
                            takenBlock = isTrue ? trueBlock : falseBlock;
                            droppedBlock = isTrue ? falseBlock : trueBlock;
                        }
                    }
                }
            }

            if (takenBlock)
            {
                SourceReference *srcRef = term->getSourceRef();
                MirInstructionBuilder instBuilder(m_ctx, block, InsertionType::Append);
                instBuilder.erase(term);
                instBuilder.JMP(srcRef, opBuilder.buildRef(takenBlock, srcRef));

                if (droppedBlock && droppedBlock != takenBlock)
                {
                    removePredecessorAndFixPhis(m_ctx, droppedBlock, block);
                }

                ++m_result.m_constBranchesFolded;
                roundModified = true;
                anyModified = true;
            }
        }

        // 2. Trivial PHI folding.
        for (MirBlock *block : func->getBlocks())
        {
            if (blockHasEh(block))
                continue;

            std::vector<MirInstruction *> phis;
            MirInstruction *firstNonPhi = nullptr;
            for (MirInstruction *inst : block->getInstructions())
            {
                if (inst->getOpCode() == MirInstructionOpCode::PHI)
                    phis.push_back(inst);
                else
                {
                    firstNonPhi = inst;
                    break;
                }
            }

            for (MirInstruction *phi : phis)
            {
                if (phi->getOperandCount() < 2)
                    continue;

                auto *dstReg = phi->getOperand(0)->get<MirRegister>();
                if (!dstReg || !dstReg->isVirtual())
                    continue;

                MirOperand *uniqueVal = nullptr;
                bool isTrivial = true;
                for (size_t i = 1; i < phi->getOperandCount(); ++i)
                {
                    MirOperand *inOp = phi->getOperand(i);
                    if (inOp && inOp->getType() == MirOperandType::Register)
                    {
                        const auto *inReg = inOp->get<MirRegister>();
                        if (inReg->isVirtual() && inReg->getRegId() == dstReg->getRegId())
                            continue; // Self-referential incoming edge.
                    }

                    if (!uniqueVal)
                    {
                        uniqueVal = inOp;
                    }
                    else if (!areOperandsEqual(uniqueVal, inOp))
                    {
                        isTrivial = false;
                        break;
                    }
                }

                if (!isTrivial || !uniqueVal)
                    continue;

                MirInstructionBuilder eraseBuilder(m_ctx, block, InsertionType::Append);
                if (uniqueVal->getType() == MirOperandType::Register)
                {
                    auto *valReg = uniqueVal->get<MirRegister>();
                    if (valReg->isVirtual() && valReg->getMirType() == dstReg->getMirType())
                    {
                        replaceAllVRegUses(m_ctx, func, dstReg, valReg);
                        eraseBuilder.erase(phi);
                        ++m_result.m_trivialPhisFolded;
                        roundModified = true;
                        anyModified = true;
                        continue;
                    }
                }

                // Fallback: emit MOV %dst, %uniqueVal right after all PHIs in this block.
                SourceReference *srcRef = phi->getSourceRef();
                eraseBuilder.erase(phi);
                if (firstNonPhi && firstNonPhi->getOwner() == block)
                {
                    MirInstructionBuilder movBuilder(m_ctx, firstNonPhi, InsertionType::InsertBefore);
                    movBuilder.MOV(srcRef, dstReg, uniqueVal);
                }
                else
                {
                    MirInstructionBuilder movBuilder(m_ctx, block, InsertionType::Append);
                    movBuilder.MOV(srcRef, dstReg, uniqueVal);
                }
                ++m_result.m_trivialPhisFolded;
                roundModified = true;
                anyModified = true;
            }
        }

        // 3. Dead / Unreachable block elimination.
        if (MirBlock *entry = func->getEntryPoint())
        {
            std::unordered_set<MirBlock *> reachable;
            std::vector<MirBlock *> dfsStack;
            reachable.insert(entry);
            dfsStack.push_back(entry);

            while (!dfsStack.empty())
            {
                MirBlock *cur = dfsStack.back();
                dfsStack.pop_back();
                collectBlockSuccessors(func, cur, succsScratch);
                for (MirBlock *s : succsScratch)
                {
                    if (reachable.insert(s).second)
                    {
                        dfsStack.push_back(s);
                    }
                }
            }

            std::vector<MirBlock *> unreachableBlocks;
            for (MirBlock *b : func->getBlocks())
            {
                if (b != entry && reachable.find(b) == reachable.end() && !blockHasEh(b))
                {
                    unreachableBlocks.push_back(b);
                }
            }

            for (MirBlock *u : unreachableBlocks)
            {
                collectBlockSuccessors(func, u, succsScratch);
                for (MirBlock *s : succsScratch)
                {
                    if (reachable.find(s) != reachable.end())
                    {
                        removePredecessorAndFixPhis(m_ctx, s, u);
                    }
                }

                std::vector<MirInstruction *> toErase;
                for (MirInstruction *inst : u->getInstructions())
                {
                    toErase.push_back(inst);
                }
                MirInstructionBuilder instBuilder(m_ctx, u, InsertionType::Append);
                for (MirInstruction *inst : toErase)
                {
                    instBuilder.erase(inst);
                }
                blockBuilder.erase(u);
                ++m_result.m_unreachableBlocksErased;
                roundModified = true;
                anyModified = true;
            }
        }

        // 4. Jump threading (empty trampoline blocks).
        MirBlock *entry = func->getEntryPoint();
        std::vector<MirBlock *> blockSnapshot;
        for (MirBlock *b : func->getBlocks())
        {
            blockSnapshot.push_back(b);
        }

        for (MirBlock *b : blockSnapshot)
        {
            if (b == entry || b->getOwner() != func || blockHasEh(b))
                continue;
            if (b->getInstrCount() != 1)
                continue;

            MirInstruction *onlyInst = b->front();
            if (!onlyInst || onlyInst->getOpCode() != MirInstructionOpCode::JMP || onlyInst->getOperandCount() < 1)
                continue;

            const auto *cRef = onlyInst->getOperand(0) ? onlyInst->getOperand(0)->get<MirReference>() : nullptr;
            if (!cRef)
                continue;

            MirBlock *c = func->getBlock(cRef->getRefId());
            if (!c || c == b || blockHasEh(c))
                continue;

            const bool cHasPhis = blockHasPhis(c);
            std::vector<MirBlock *> predsCopy(b->getPredecessors().begin(), b->getPredecessors().end());

            for (MirBlock *p : predsCopy)
            {
                if (!p || p == b || p->getOwner() != func || blockHasEh(p))
                    continue;

                // Avoid conflicting duplicate predecessor in a C-PHI.
                if (cHasPhis)
                {
                    const auto &cPreds = c->getPredecessors();
                    if (std::find(cPreds.begin(), cPreds.end(), p) != cPreds.end())
                        continue;
                }

                // Rewrite P's branch or implicit fallthrough from B to C.
                bool rewroteEdge = false;
                MirInstruction *pTerm = getTerminatorInst(p);
                if (pTerm)
                {
                    MirInstructionBuilder instBuilder(m_ctx, p, InsertionType::Append);
                    for (size_t opIdx = 0; opIdx < pTerm->getOperandCount(); ++opIdx)
                    {
                        MirOperand *op = pTerm->getOperand(opIdx);
                        if (op && op->getType() == MirOperandType::Reference)
                        {
                            if (const auto *ref = op->get<MirReference>(); ref && ref->getRefId() == b->getId())
                            {
                                instBuilder.setOperand(pTerm, opIdx, opBuilder.buildRef(c, op->getSourceRef()));
                                rewroteEdge = true;
                            }
                        }
                    }
                }
                else if (p->getNext() == b)
                {
                    MirInstructionBuilder instBuilder(m_ctx, p, InsertionType::Append);
                    instBuilder.JMP(p->getSourceRef(), opBuilder.buildRef(c, p->getSourceRef()));
                    rewroteEdge = true;
                }

                if (rewroteEdge)
                {
                    addPredecessorAndFixPhis(m_ctx, c, p, b);
                    removePredecessorAndFixPhis(m_ctx, b, p);
                    ++m_result.m_jumpsThreaded;
                    roundModified = true;
                    anyModified = true;
                }
            }
        }

        // 5. Linear block merging (A -> B).
        blockSnapshot.clear();
        for (MirBlock *b : func->getBlocks())
        {
            blockSnapshot.push_back(b);
        }

        for (MirBlock *a : blockSnapshot)
        {
            if (!a || a->getOwner() != func || blockHasEh(a))
                continue;

            collectBlockSuccessors(func, a, succsScratch);
            if (succsScratch.size() != 1)
                continue;

            MirBlock *b = succsScratch[0];
            if (!b || b == a || b == entry || b->getOwner() != func || blockHasEh(b))
                continue;

            if (b->getPredecessors().size() != 1 || b->getPredecessors()[0] != a)
                continue;

            if (blockHasPhis(b))
                continue;

            bool hasNonJmpBranch = false;
            for (const MirInstruction *inst : a->getInstructions())
            {
                if ((effectiveFlags(inst) & MirInstructionFlags::IsBranch) &&
                    inst->getOpCode() != MirInstructionOpCode::JMP)
                {
                    hasNonJmpBranch = true;
                    break;
                }
            }
            if (hasNonJmpBranch)
                continue;

            // Erase trailing JMP @B from A if present.
            if (MirInstruction *aTerm = getTerminatorInst(a))
            {
                if (aTerm->getOpCode() == MirInstructionOpCode::JMP)
                {
                    MirInstructionBuilder instBuilder(m_ctx, a, InsertionType::Append);
                    instBuilder.erase(aTerm);
                }
                else
                {
                    // Don't merge if A ends in something other than JMP/fallthrough.
                    continue;
                }
            }

            // Preserve B's implicit fallthrough if layout adjacency would change.
            if (!blockHasExplicitTerminator(b) && b->getNext() != nullptr && a->getNext() != b)
            {
                MirInstructionBuilder instBuilder(m_ctx, b, InsertionType::Append);
                instBuilder.JMP(b->getSourceRef(), opBuilder.buildRef(b->getNext(), b->getSourceRef()));
            }

            // Collect B's successors before moving instructions / erasing B.
            std::vector<MirBlock *> bSuccs;
            collectBlockSuccessors(func, b, bSuccs);

            std::vector<MirInstruction *> bInsts;
            for (MirInstruction *inst : b->getInstructions())
            {
                bInsts.push_back(inst);
            }
            MirInstructionBuilder moveBuilder(m_ctx, a, InsertionType::Append);
            for (MirInstruction *inst : bInsts)
            {
                moveBuilder.moveToBlockEnd(inst, a);
            }

            for (MirBlock *s : bSuccs)
            {
                replacePredecessorAndFixPhis(m_ctx, s, b, a);
            }

            blockBuilder.erase(b);
            ++m_result.m_blocksMerged;
            roundModified = true;
            anyModified = true;
        }

        if (!roundModified)
            break;
    }

    if (anyModified)
    {
        refreshCfg(m_ctx, func, passManager);
    }

    return { .m_modifiedMir = anyModified, .m_executed = true, .m_succeeded = true };
}
