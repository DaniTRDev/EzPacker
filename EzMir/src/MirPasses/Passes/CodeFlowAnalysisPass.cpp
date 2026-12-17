#include "Block/MirBlock.h"
#include "Builder/MirBuilderContext.h"
#include "Diagnostics/DiagnosticCollector.h"
#include "Function/MirFunction.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionSet.h"
#include "Instruction/MirTargetInstructionDesc.h"
#include "MirPasses/MirPassManager.h"
#include "MirPasses/Passes/CodeFlowAnalysisPass.h"
#include "Operand/MirOperands.h"
#include "Printer/MirPrinter.h"
#include <algorithm>
#include <utility>

namespace
{

/**
 * Inserts id into a sorted MirId list, keeping the list unique. Adjacency lists are tiny, so a
 * lower_bound + insert is cheaper than the ordered set it replaces.
 */
void insertSortedUnique(std::pmr::vector<MirId> &list, MirId id)
{
    auto it = std::lower_bound(list.begin(), list.end(), id);
    if (it == list.end() || *it != id)
    {
        list.insert(it, id);
    }
}

} // namespace

/**
 * Initializes the result storage using the supplied arena.
 */
CodeFlowResult::CodeFlowResult(std::pmr::memory_resource *arena) :
    m_arena(arena),
    m_blockIds(arena),
    m_successors(arena),
    m_predecessors(arena),
    m_slotById(arena),
    m_idom(arena),
    m_domTreeChildren(arena),
    m_funcRpoOrder(arena),
    m_funcLoops(arena),
    m_blockLoopDepth(arena)
{
}

/**
 * Assigns a compact slot to blockId on first sight and returns it.
 */
size_t CodeFlowResult::ensureBlock(MirId blockId)
{
    auto [it, inserted] = m_slotById.try_emplace(blockId, m_blockIds.size());
    if (inserted)
    {
        m_blockIds.push_back(blockId);
        m_successors.push_back(std::pmr::vector<MirId>(m_arena));
        m_predecessors.push_back(std::pmr::vector<MirId>(m_arena));
    }
    return it->second;
}

/**
 * Records an edge in both directions, de-duplicating and preserving MirId ordering.
 */
void CodeFlowResult::addEdge(MirId from, MirId to)
{
    const size_t fromSlot = ensureBlock(from);
    const size_t toSlot = ensureBlock(to);
    insertSortedUnique(m_successors[fromSlot], to);
    insertSortedUnique(m_predecessors[toSlot], from);
}

/**
 * Returns true when blockId has an assigned slot.
 */
bool CodeFlowResult::contains(MirId blockId) const { return m_slotById.find(blockId) != m_slotById.end(); }

/**
 * Returns the number of tracked blocks.
 */
size_t CodeFlowResult::getBlockCount() const { return m_blockIds.size(); }

/**
 * Returns the slot for blockId or InvalidSlot when absent.
 */
size_t CodeFlowResult::slotOf(MirId blockId) const
{
    auto it = m_slotById.find(blockId);
    return it != m_slotById.end() ? it->second : InvalidSlot;
}

/**
 * Returns the successor list of blockId, or an empty span when the block is unknown.
 */
std::span<const MirId> CodeFlowResult::getSuccessors(MirId blockId) const
{
    const size_t slot = slotOf(blockId);
    return slot == InvalidSlot ? std::span<const MirId>{} : std::span<const MirId>{ m_successors[slot] };
}

/**
 * Returns the predecessor list of blockId, or an empty span when the block is unknown.
 */
std::span<const MirId> CodeFlowResult::getPredecessors(MirId blockId) const
{
    const size_t slot = slotOf(blockId);
    return slot == InvalidSlot ? std::span<const MirId>{} : std::span<const MirId>{ m_predecessors[slot] };
}

/**
 * Returns the block IDs in slot order.
 */
const std::pmr::vector<MirId> &CodeFlowResult::getBlockIds() const { return m_blockIds; }

bool CodeFlowResult::isReachable(MirId blockId) const { return m_idom.find(blockId) != m_idom.end(); }

MirId CodeFlowResult::getIdom(MirId blockId) const
{
    auto it = m_idom.find(blockId);
    return it != m_idom.end() ? it->second : MIRID_INVALID;
}

bool CodeFlowResult::dominates(MirId a, MirId b) const
{
    if (!isReachable(a) || !isReachable(b))
    {
        return false;
    }
    if (a == b)
    {
        return true;
    }

    MirId cur = b;
    while (cur != a)
    {
        auto it = m_idom.find(cur);
        if (it == m_idom.end())
        {
            return false;
        }
        MirId parent = it->second;
        if (parent == cur)
        {
            return false;
        }
        cur = parent;
    }
    return true;
}

std::span<const MirId> CodeFlowResult::getDomTreeChildren(MirId blockId) const
{
    auto it = m_domTreeChildren.find(blockId);
    return it != m_domTreeChildren.end() ? std::span<const MirId>{ it->second } : std::span<const MirId>{};
}

std::span<const MirId> CodeFlowResult::getReversePostOrder(MirId funcId) const
{
    auto it = m_funcRpoOrder.find(funcId);
    return it != m_funcRpoOrder.end() ? std::span<const MirId>{ it->second } : std::span<const MirId>{};
}

std::span<const NaturalLoop> CodeFlowResult::getLoops(MirId funcId) const
{
    auto it = m_funcLoops.find(funcId);
    return it != m_funcLoops.end() ? std::span<const NaturalLoop>{ it->second } : std::span<const NaturalLoop>{};
}

size_t CodeFlowResult::getLoopDepth(MirId blockId) const
{
    auto it = m_blockLoopDepth.find(blockId);
    return it != m_blockLoopDepth.end() ? it->second : 0;
}

/**
 * Clears every block slot and edge so the graph can be rebuilt for another module.
 */
void CodeFlowResult::reset()
{
    m_blockIds.clear();
    m_successors.clear();
    m_predecessors.clear();
    m_slotById.clear();
    m_idom.clear();
    m_domTreeChildren.clear();
    m_funcRpoOrder.clear();
    m_funcLoops.clear();
    m_blockLoopDepth.clear();
}

/**
 * Initializes the CFG pass and its result storage using the context's global arena.
 */
CodeFlowAnalysisPass::CodeFlowAnalysisPass(MirBuilderContext *ctx) :
    m_localPool(), m_result(&m_localPool), m_ctx(ctx), m_arena(&m_localPool)
{
}

/**
 * Returns the pass identifier.
 */
const char *CodeFlowAnalysisPass::getName() const { return "CodeFlowAnalysisPass"; }

/**
 * Returns the computed CFG adjacency mappings.
 */
CodeFlowResult *CodeFlowAnalysisPass::getResult() { return &m_result; }

/**
 * Runs once per function.
 */
MirPassIterationPlace CodeFlowAnalysisPass::getIterationPlace() const { return MirPassIterationPlace::Function; }

/**
 * Builds the CFG for the target function: initializes a slot per block, adds edges for branch-target
 * operands, and adds the implicit fallthrough edge when a block neither ends in an unconditional
 * branch nor a return.
 */
MirPassResult CodeFlowAnalysisPass::run(IntrusiveLinkedList<MirFunction>::const_iterator it,
                                        class MirPassManager *passManager)
{
    MirFunction *func = *it;
    auto diag = passManager->getDiagCollector();

    // Direct lazy formatting without eager allocations
    diag->trace(getName(), "Computing Control Flow Graph (CFG) topology for: '{}'", func->getName());

    const auto &blockList = func->getBlocks();

    // Clear any prior CFG, dominance, and loop entries for this function if run() is invoked again without reset().
    m_result.m_funcRpoOrder.erase(func->getId());
    m_result.m_funcLoops.erase(func->getId());
    for (const MirBlock *blk : blockList)
    {
        const MirId bid = blk->getId();
        const size_t slot = m_result.slotOf(bid);
        if (slot != CodeFlowResult::InvalidSlot)
        {
            m_result.m_successors[slot].clear();
            m_result.m_predecessors[slot].clear();
        }
        m_result.m_idom.erase(bid);
        m_result.m_domTreeChildren.erase(bid);
        m_result.m_blockLoopDepth.erase(bid);
    }

    for (auto blockIt = blockList.begin(); blockIt != blockList.end(); ++blockIt)
    {
        const MirBlock *currentBlock = *blockIt;

        // Ensure a slot exists for every block, even terminal ones with zero edges.
        m_result.ensureBlock(currentBlock->getId());

        // Identify fallback path coordinates (the next sequential block in code layout)
        auto nextIt = blockIt;
        ++nextIt;
        MirBlock *nextBlock = (nextIt != blockList.end()) ? (*nextIt) : nullptr;

        const auto &instructions = currentBlock->getInstructions();
        bool hasUnconditionalJump = false;
        bool isReturnBlock = false;

        // Scan through all instructions to process multiple branches inside the same basic block
        for (const MirInstruction *inst : instructions)
        {
            MirInstructionFlags flags = inst->getFlags();
            if (inst->getTargetDesc())
            {
                flags = flags | inst->getTargetDesc()->getTargetFlags();
            }
            if (flags & MirInstructionFlags::IsBranch)
            {
                bool foundAnyTarget = false;

                for (const MirOperand *op : inst->getOperands())
                {
                    if (op && op->getType() == MirOperandType::Reference)
                    {
                        if (const MirReference *ref = op->get<MirReference>())
                        {
                            // If the reference is a function (e.g., in a CALL), getBlock gracefully returns nullptr
                            MirBlock *jumpTarget = func->getBlock(ref->getRefId());
                            if (jumpTarget)
                            {
                                addEdge(currentBlock, jumpTarget);
                                foundAnyTarget = true;
                            }
                        }
                    }
                }

                if (!foundAnyTarget)
                {
                    auto log = diag->builder(DiagnosticMessageType::Diag_Warning, getName());
                    log << "Branch instruction lacks a valid Target Basic Block reference layout frame.";
                }

                // If it's an unconditional branch (neither IsConditionalBranch nor ReadsCPUFlags),
                // no subsequent instructions in this block can execute.
                // Note: BR_COND explicitly maps BOTH true and false blocks as operands, so it
                // satisfies the CFG topology exclusively via its operands and does not need fallthrough.
                const bool isConditional =
                        (flags & MirInstructionFlags::IsConditionalBranch) ||
                        (flags & MirInstructionFlags::ReadsCPUFlags);
                const bool isExplicitTwoWayBranch = (inst->getOpCode() == MirInstructionOpCode::BR_COND);
                if (!isConditional || isExplicitTwoWayBranch)
                {
                    hasUnconditionalJump = true;
                    break;
                }
            }
            else if (flags & MirInstructionFlags::IsReturn)
            {
                isReturnBlock = true;

                diag->trace(getName(), "Found leaf node function exit terminal at Block ID: {}", currentBlock->getId())
                        << inst->getSourceRef();

                break; // Return statements instantly terminate block evaluation
            }
            else if (flags & MirInstructionFlags::IsTerminator)
            {
                hasUnconditionalJump = true;
                break; // Block terminator with no intra-block fallthrough (e.g. THROW, HALT)
            }
        }

        // Natural code fallthrough logic:
        // If the block didn't end with an unconditional jump or a return statement,
        // it falls through to the next sequential block in memory layout.
        if (!hasUnconditionalJump && !isReturnBlock)
        {
            if (nextBlock)
            {
                addEdge(currentBlock, nextBlock);
            }
        }
    }

    // Publish the ordered predecessor lists as explicit block metadata. Later stages (notably PHI
    // selection) consume the same ordering NonSsaToSsaPass uses to fill incoming operands, so they
    // never have to reconstruct the CFG by scanning instruction operands themselves.
    for (MirBlock *block : func->getBlocks())
    {
        std::pmr::vector<MirBlock *> preds(m_ctx->getGlobalAllocator());
        const std::span<const MirId> predIds = m_result.getPredecessors(block->getId());
        preds.reserve(predIds.size());
        for (MirId predId : predIds)
        {
            if (MirBlock *predBlock = func->getBlock(predId))
            {
                preds.push_back(predBlock);
            }
        }
        block->setPredecessors(std::move(preds));
    }

    // --- Dominator Tree & Natural Loop Analysis ---
    MirBlock *entryBlock = func->getEntryPoint();
    if (!entryBlock && !blockList.empty())
    {
        entryBlock = blockList.front();
    }

    if (entryBlock)
    {
        const MirId entryId = entryBlock->getId();

        // 1. Iterative DFS from entry to compute Reverse Post-Order (RPO) without recursion.
        struct DfsFrame
        {
            MirId blockId;
            size_t nextSuccIdx;
        };

        std::pmr::unordered_set<MirId> visited(m_arena);
        std::pmr::vector<DfsFrame> dfsStack(m_arena);
        std::pmr::vector<MirId> postOrder(m_arena);
        visited.reserve(blockList.size());
        dfsStack.reserve(blockList.size());
        postOrder.reserve(blockList.size());

        visited.insert(entryId);
        dfsStack.push_back({ entryId, 0 });

        while (!dfsStack.empty())
        {
            DfsFrame &top = dfsStack.back();
            const std::span<const MirId> succs = m_result.getSuccessors(top.blockId);
            if (top.nextSuccIdx < succs.size())
            {
                const MirId succId = succs[top.nextSuccIdx++];
                if (visited.insert(succId).second)
                {
                    dfsStack.push_back({ succId, 0 });
                }
            }
            else
            {
                postOrder.push_back(top.blockId);
                dfsStack.pop_back();
            }
        }

        std::pmr::vector<MirId> &rpoOrder =
                m_result.m_funcRpoOrder.try_emplace(func->getId(), std::pmr::vector<MirId>(m_arena)).first->second;
        rpoOrder.assign(postOrder.rbegin(), postOrder.rend());

        const size_t numReachable = rpoOrder.size();
        std::pmr::unordered_map<MirId, int32_t> rpoIndexById(m_arena);
        rpoIndexById.reserve(numReachable);
        for (size_t i = 0; i < numReachable; ++i)
        {
            rpoIndexById.emplace(rpoOrder[i], static_cast<int32_t>(i));
        }

        // 2. Cooper-Harvey-Kennedy immediate dominator fixed point over RPO indices [0, numReachable).
        std::pmr::vector<int32_t> idomRpo(numReachable, -1, m_arena);
        idomRpo[0] = 0;

        auto intersect = [&idomRpo](int32_t b1, int32_t b2) -> int32_t
        {
            int32_t f1 = b1;
            int32_t f2 = b2;
            while (f1 != f2)
            {
                while (f1 > f2)
                {
                    f1 = idomRpo[static_cast<size_t>(f1)];
                }
                while (f2 > f1)
                {
                    f2 = idomRpo[static_cast<size_t>(f2)];
                }
            }
            return f1;
        };

        bool idomChanged = true;
        while (idomChanged)
        {
            idomChanged = false;
            for (size_t i = 1; i < numReachable; ++i)
            {
                const MirId bId = rpoOrder[i];
                int32_t newIdom = -1;
                for (MirId predId : m_result.getPredecessors(bId))
                {
                    auto rpoIt = rpoIndexById.find(predId);
                    if (rpoIt == rpoIndexById.end())
                    {
                        continue; // Unreachable predecessor.
                    }
                    const int32_t predRpo = rpoIt->second;
                    if (idomRpo[static_cast<size_t>(predRpo)] < 0)
                    {
                        continue; // Not yet processed.
                    }
                    newIdom = (newIdom < 0) ? predRpo : intersect(predRpo, newIdom);
                }

                if (newIdom >= 0 && idomRpo[i] != newIdom)
                {
                    idomRpo[i] = newIdom;
                    idomChanged = true;
                }
            }
        }

        // 3. Populate m_idom and sorted m_domTreeChildren.
        for (size_t i = 0; i < numReachable; ++i)
        {
            const MirId bId = rpoOrder[i];
            const MirId parentId = rpoOrder[static_cast<size_t>(idomRpo[i])];
            m_result.m_idom[bId] = parentId;
            m_result.m_domTreeChildren.try_emplace(bId, std::pmr::vector<MirId>(m_arena));
        }

        for (size_t i = 1; i < numReachable; ++i)
        {
            const MirId bId = rpoOrder[i];
            const MirId parentId = rpoOrder[static_cast<size_t>(idomRpo[i])];
            insertSortedUnique(m_result.m_domTreeChildren[parentId], bId);
        }

        // 4. Identify back-edges (L -> H) where H dominates L, merge multi-latch loops sharing H.
        std::pmr::unordered_map<MirId, std::pmr::vector<MirId>> latchesByHeader(m_arena);
        std::pmr::vector<MirId> headerOrder(m_arena);

        for (MirId latchId : rpoOrder)
        {
            for (MirId succId : m_result.getSuccessors(latchId))
            {
                if (m_result.dominates(succId, latchId))
                {
                    auto [it, inserted] =
                            latchesByHeader.try_emplace(succId, std::pmr::vector<MirId>(m_arena));
                    if (inserted)
                    {
                        headerOrder.push_back(succId);
                    }
                    insertSortedUnique(it->second, latchId);
                }
            }
        }

        std::pmr::vector<NaturalLoop> &loops =
                m_result.m_funcLoops.try_emplace(func->getId(), std::pmr::vector<NaturalLoop>(m_arena)).first->second;
        loops.reserve(headerOrder.size());

        std::pmr::vector<MirId> walkStack(m_arena);
        std::pmr::unordered_set<MirId> bodySet(m_arena);

        for (MirId headerId : headerOrder)
        {
            NaturalLoop loop(m_arena);
            loop.m_header = headerId;
            loop.m_latches = std::move(latchesByHeader[headerId]);

            bodySet.clear();
            walkStack.clear();
            bodySet.insert(headerId);

            for (MirId latchId : loop.m_latches)
            {
                if (bodySet.insert(latchId).second)
                {
                    walkStack.push_back(latchId);
                }
            }

            while (!walkStack.empty())
            {
                const MirId cur = walkStack.back();
                walkStack.pop_back();
                for (MirId predId : m_result.getPredecessors(cur))
                {
                    if (m_result.isReachable(predId) && bodySet.insert(predId).second)
                    {
                        walkStack.push_back(predId);
                    }
                }
            }

            loop.m_blocks.assign(bodySet.begin(), bodySet.end());
            std::sort(loop.m_blocks.begin(), loop.m_blocks.end());

            for (MirId bId : loop.m_blocks)
            {
                for (MirId succId : m_result.getSuccessors(bId))
                {
                    if (!loop.contains(succId))
                    {
                        insertSortedUnique(loop.m_exits, succId);
                    }
                }
            }

            loops.push_back(std::move(loop));
        }

        // 5. Compute nesting depth, sort innermost-first (descending m_depth, tie-broken by m_header),
        //    and resolve immediate enclosing m_parentLoopIdx.
        const size_t numLoops = loops.size();
        for (size_t i = 0; i < numLoops; ++i)
        {
            size_t depth = 1;
            for (size_t j = 0; j < numLoops; ++j)
            {
                if (i == j)
                {
                    continue;
                }
                if (loops[j].m_blocks.size() > loops[i].m_blocks.size() && loops[j].contains(loops[i].m_header))
                {
                    ++depth;
                }
            }
            loops[i].m_depth = depth;
        }

        std::sort(loops.begin(),
                  loops.end(),
                  [](const NaturalLoop &a, const NaturalLoop &b)
                  {
                      if (a.m_depth != b.m_depth)
                      {
                          return a.m_depth > b.m_depth;
                      }
                      return a.m_header < b.m_header;
                  });

        for (size_t i = 0; i < numLoops; ++i)
        {
            int32_t parentIdx = -1;
            size_t bestSize = SIZE_MAX;
            for (size_t j = 0; j < numLoops; ++j)
            {
                if (i == j)
                {
                    continue;
                }
                if (loops[j].m_blocks.size() > loops[i].m_blocks.size() && loops[j].contains(loops[i].m_header))
                {
                    if (loops[j].m_blocks.size() < bestSize)
                    {
                        bestSize = loops[j].m_blocks.size();
                        parentIdx = static_cast<int32_t>(j);
                    }
                }
            }
            loops[i].m_parentLoopIdx = parentIdx;
        }

        // 6. Populate m_blockLoopDepth (loops is sorted descending by depth, so first match is deepest).
        for (MirId bId : rpoOrder)
        {
            size_t depth = 0;
            for (const NaturalLoop &loop : loops)
            {
                if (loop.contains(bId))
                {
                    depth = loop.m_depth;
                    break;
                }
            }
            m_result.m_blockLoopDepth[bId] = depth;
        }
    }

    // Analysis passes never mutate bytecode layouts
    return { .m_modifiedMir = false, .m_executed = true, .m_succeeded = true };
}

/**
 * Traces the successor and predecessor list of every block; skips all work when trace diagnostics
 * are disabled.
 */
void CodeFlowAnalysisPass::printResult()
{
    auto diag = m_ctx->getDiagCollector();

    // Guard the heavy string constructions and print loops entirely
    if (!diag->isDiagEnabledForType(DiagnosticMessageType::Diag_Trace))
        return;

    auto result = getResult();

    auto resolveBlock = [this](MirId id) -> MirBlock *
    {
        if (MirFunction *activeFunc = MirBuilderContext::getActiveFunction())
        {
            if (MirBlock *b = activeFunc->getBlock(id))
                return b;
        }
        return m_ctx->getBlockById(id);
    };

    {
        auto log = diag->trace(getName(), "CodeFlowAnalysisPass SUCCESSOR list:");

        for (MirId blockId : result->getBlockIds())
        {
            std::string succeededBy =
                    MirPrinter::printToString(resolveBlock(blockId), MirPrinterDetail::General);

            for (MirId successor : result->getSuccessors(blockId))
            {
                succeededBy += MirPrinter::printToString(resolveBlock(successor), MirPrinterDetail::General);
            }

            if (result->getSuccessors(blockId).empty())
            {
                succeededBy += "empty\n";
            }

            log.appendNote("{}", succeededBy);
        }
    }

    {
        auto log = diag->trace(getName(), "CodeFlowAnalysisPass PREDECESSOR list:");

        for (MirId blockId : result->getBlockIds())
        {
            std::string precededBy = MirPrinter::printToString(resolveBlock(blockId), MirPrinterDetail::General);
            for (MirId predecessor : result->getPredecessors(blockId))
            {
                precededBy += MirPrinter::printToString(resolveBlock(predecessor), MirPrinterDetail::General);
            }

            if (result->getPredecessors(blockId).empty())
            {
                precededBy += "empty\n";
            }

            log.appendNote("{}", precededBy);
        }
    }
}

/**
 * Clears the previous successor/predecessor mappings so the pass can run on another function.
 */
void CodeFlowAnalysisPass::reset() { m_result.reset(); }

/**
 * Records a directed edge from -> to, ignoring null blocks.
 */
void CodeFlowAnalysisPass::addEdge(const MirBlock *from, const MirBlock *to)
{
    if (!from || !to)
        return;

    m_result.addEdge(from->getId(), to->getId());
}
