#include "Passes/MirBlockLayoutPass.h"
#include "Block/MirBlock.h"
#include "Builder/MirBuilderContext.h"
#include "Function/MirFunction.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionSet.h"
#include "Instruction/MirTargetInstructionDesc.h"
#include "Operand/MirOperands.h"
#include <unordered_map>
#include <vector>

namespace
{

bool isUnconditionalJumpInst(const MirInstruction *inst)
{
    if (!inst || inst->isErased())
    {
        return false;
    }
    if (inst->getOpCode() == MirInstructionOpCode::JMP)
    {
        return true;
    }
    const MirTargetInstructionDesc *desc = inst->getTargetDesc();
    if (!desc)
    {
        return false;
    }
    const MirInstructionFlags flags = desc->getTargetFlags();
    if (!(flags & MirInstructionFlags::IsBranch) || (flags & MirInstructionFlags::ReadsCPUFlags))
    {
        return false;
    }
    if (inst->getOperandCount() == 1 && inst->getOperand(0) && inst->getOperand(0)->isOfType<MirReference>())
    {
        return true;
    }
    if (inst->getOperandCount() == 2)
    {
        const MirOperand *op0 = inst->getOperand(0);
        const MirOperand *op1 = inst->getOperand(1);
        if (op0 && op0->isOfType<MirRegister>() && op1 && op1->isOfType<MirReference>())
        {
            const auto *reg = op0->get<MirRegister>();
            if (reg->isPhysical() && reg->getRegId() == 0 && reg->getName() == "zero")
            {
                return true;
            }
        }
    }
    return false;
}

bool hasExplicitUnconditionalTerminator(const MirBlock *block)
{
    if (!block || block->getInstructions().empty())
    {
        return false;
    }
    const MirInstruction *last = block->getInstructions().back();
    if (!last || last->isErased())
    {
        return false;
    }
    if (last->getOpCode() == MirInstructionOpCode::RET || last->getOpCode() == MirInstructionOpCode::JMP)
    {
        return true;
    }
    if (const MirTargetInstructionDesc *desc = last->getTargetDesc())
    {
        if (desc->getTargetFlags() & MirInstructionFlags::IsReturn)
        {
            return true;
        }
    }
    return isUnconditionalJumpInst(last);
}

void collectBranchTargets(const MirBlock *block, MirFunction *func, std::vector<MirBlock *> &outTargets)
{
    if (!block || !func)
    {
        return;
    }
    const auto &insts = block->getInstructions();
    // Inspect trailing branch/terminator instructions (up to 2, e.g. Jcc + JMP).
    size_t checked = 0;
    for (auto it = insts.rbegin(); it != insts.rend() && checked < 2; ++it, ++checked)
    {
        const MirInstruction *inst = *it;
        if (!inst || inst->isErased())
        {
            continue;
        }
        const MirInstructionFlags flags =
                inst->getTargetDesc() ? inst->getTargetDesc()->getTargetFlags() : MirInstructionFlags::None;
        if (inst->getOpCode() != MirInstructionOpCode::JMP &&
            inst->getOpCode() != MirInstructionOpCode::BR_COND &&
            !(flags & MirInstructionFlags::IsBranch))
        {
            break;
        }
        for (size_t i = 0; i < inst->getOperandCount(); ++i)
        {
            const MirOperand *op = inst->getOperand(i);
            if (op && op->isOfType<MirReference>())
            {
                const MirReference *ref = op->get<MirReference>();
                if (ref && ref->isBlock())
                {
                    if (MirBlock *target = func->getBlock(ref->getRefId()))
                    {
                        outTargets.push_back(target);
                    }
                }
            }
        }
    }
}

} // namespace

MirBlockLayoutPass::MirBlockLayoutPass(MirBuilderContext *ctx) : m_ctx(ctx) {}

MirPassResult MirBlockLayoutPass::run(IntrusiveLinkedList<MirFunction>::const_iterator it,
                                      MirPassManager * /*passManager*/)
{
    MirFunction *func = *it;
    if (!func || func->isDeclaration() || func->getBlockCount() < 3)
    {
        return { .m_modifiedMir = false, .m_executed = true, .m_succeeded = true };
    }

    MirBlock *entry = func->getEntryPoint();
    if (!entry)
    {
        return { .m_modifiedMir = false, .m_executed = true, .m_succeeded = true };
    }

    // 1. Group blocks into atomic fallthrough chains so implicit fallthrough edges are never broken.
    std::vector<MirBlock *> origOrder;
    origOrder.reserve(func->getBlockCount());
    for (MirBlock *b : func->getBlocks())
    {
        if (b)
        {
            origOrder.push_back(b);
        }
    }

    std::vector<std::vector<MirBlock *>> chains;
    std::unordered_map<MirBlock *, size_t> blockToChain;
    blockToChain.reserve(origOrder.size());

    for (size_t i = 0; i < origOrder.size();)
    {
        const size_t chainIdx = chains.size();
        std::vector<MirBlock *> chain;
        while (i < origOrder.size())
        {
            MirBlock *b = origOrder[i];
            chain.push_back(b);
            blockToChain[b] = chainIdx;
            ++i;
            if (hasExplicitUnconditionalTerminator(b))
            {
                break;
            }
        }
        chains.push_back(std::move(chain));
    }

    if (chains.size() < 2)
    {
        return { .m_modifiedMir = false, .m_executed = true, .m_succeeded = true };
    }

    // 2. Greedy trace placement starting from the entry chain.
    std::vector<bool> visited(chains.size(), false);
    std::vector<size_t> placedChains;
    placedChains.reserve(chains.size());
    std::vector<size_t> worklist;
    std::vector<MirBlock *> targets;

    auto placeChain = [&](size_t cIdx)
    {
        while (cIdx < chains.size() && !visited[cIdx])
        {
            visited[cIdx] = true;
            placedChains.push_back(cIdx);
            MirBlock *tail = chains[cIdx].back();
            targets.clear();
            collectBranchTargets(tail, func, targets);

            size_t nextChain = chains.size();
            for (size_t t = 0; t < targets.size(); ++t)
            {
                auto itC = blockToChain.find(targets[t]);
                if (itC == blockToChain.end())
                {
                    continue;
                }
                const size_t targetChain = itC->second;
                if (!visited[targetChain] && chains[targetChain].front() == targets[t])
                {
                    if (nextChain == chains.size())
                    {
                        nextChain = targetChain;
                    }
                    else
                    {
                        worklist.push_back(targetChain);
                    }
                }
            }
            if (nextChain < chains.size())
            {
                cIdx = nextChain;
            }
            else
            {
                break;
            }
        }
    };

    placeChain(blockToChain[entry]);
    while (!worklist.empty())
    {
        const size_t cIdx = worklist.back();
        worklist.pop_back();
        if (!visited[cIdx])
        {
            placeChain(cIdx);
        }
    }
    for (size_t cIdx = 0; cIdx < chains.size(); ++cIdx)
    {
        if (!visited[cIdx])
        {
            placeChain(cIdx);
        }
    }

    std::vector<MirBlock *> newOrder;
    newOrder.reserve(origOrder.size());
    for (size_t cIdx : placedChains)
    {
        for (MirBlock *b : chains[cIdx])
        {
            newOrder.push_back(b);
        }
    }

    if (newOrder == origOrder)
    {
        return { .m_modifiedMir = false, .m_executed = true, .m_succeeded = true };
    }

    auto &blockList = const_cast<IntrusiveLinkedList<MirBlock> &>(func->getBlocks());
    for (MirBlock *b : newOrder)
    {
        blockList.erase(blockList.to_iterator(b));
        blockList.push_back(b);
    }

    return { .m_modifiedMir = true, .m_executed = true, .m_succeeded = true };
}
