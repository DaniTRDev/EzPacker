#include "MirPasses/Passes/LivenessAnalysisPass.h"
#include "Operand/MirRegisterClass.h"
#include "Block/MirBlock.h"
#include "Builder/MirBuilderContext.h"
#include "Diagnostics/DiagnosticCollector.h"
#include "Function/MirFunction.h"
#include "Function/MirFunctionRegisterInfo.h"
#include "Instruction/MirInstruction.h"
#include "MirPasses/MirPassManager.h"
#include "MirPasses/Passes/CodeFlowAnalysisPass.h"
#include "Printer/MirPrinter.h"

#include <array>
#include <cstddef>
#include <vector>

/**
 * Formats a block-ID -> register-set map as indented text, listing "empty" for blocks with no
 * registers. Used only by diagnostic output.
 */
std::string printMirRegMap(MirBuilderContext *ctx,
                           const std::pmr::unordered_map<MirId, std::pmr::unordered_set<MirRegisterRef>> &map)
{
    std::string res;
    for (const auto &[blockId, defs] : map)
    {
        MirBlock *block = nullptr;
        if (MirFunction *activeFunc = MirBuilderContext::getActiveFunction())
        {
            block = activeFunc->getBlock(blockId);
        }
        if (!block)
        {
            block = ctx->getBlockById(blockId);
        }
        res += MirPrinter::printToString(block, MirPrinterDetail::General);

        if (defs.empty())
        {
            res += "\tempty\n";
        }
        else
        {
            for (const auto &def : defs)
            {
                res += "\t" + MirPrinter::printToString(def) + "\n";
            }
        }
    }

    return res;
}

/**
 * Initializes the liveness pass and its result storage using the context's global arena.
 */
LivenessAnalysisPass::LivenessAnalysisPass(MirBuilderContext *ctx) :
    m_localPool(), m_result(&m_localPool), m_ctx(ctx), m_arena(&m_localPool)
{
}

/**
 * Returns the pass identifier.
 */
const char *LivenessAnalysisPass::getName() const { return "LivenessAnalysisPass"; }

/**
 * Returns the computed liveness sets.
 */
LivenessResult *LivenessAnalysisPass::getResult() { return &m_result; }

/**
 * Runs once per function.
 */
MirPassIterationPlace LivenessAnalysisPass::getIterationPlace() const { return MirPassIterationPlace::Function; }

/**
 * Clears all def/use/live-in/live-out sets. Invoked by the manager once before it iterates the
 * function list; results for every visited function are accumulated afterwards, keyed by the
 * globally unique block ID, exactly like CodeFlowAnalysisPass.
 */
void LivenessAnalysisPass::reset()
{
    m_result.m_def.clear();
    m_result.m_use.clear();
    m_result.m_liveIn.clear();
    m_result.m_liveOut.clear();
    m_result.m_functionData.clear();
    m_result.m_blockToFuncId.clear();
}

/**
 * Obtains (or computes) the CFG analysis and runs the global liveness solver over the target
 * function. Results are accumulated (not reset) across functions so the cached analysis holds
 * valid live sets for every function; the manager's single reset() sets the contract.
 */
MirPassResult LivenessAnalysisPass::run(IntrusiveLinkedList<MirFunction>::const_iterator it,
                                        MirPassManager *passManager)
{
    MirFunction *func = *it;

    auto *cfgPass = passManager->getAnalysis<CodeFlowAnalysisPass>(m_ctx);
    auto *cfg = cfgPass->getResult();

    computeGlobalLiveness(func, cfg);

    return { .m_modifiedMir = false, .m_executed = true, .m_succeeded = true };
}

/**
 * Recomputes liveness for a single function in-place using an already-valid CFG.
 */
bool LivenessAnalysisPass::recomputeForFunction(MirFunction *func, CodeFlowResult *cfg)
{
    return computeGlobalLiveness(func, cfg);
}

/**
 * Solves the backward liveness dataflow equations: clears any prior entries for func, assigns
 * dense indices to blocks, computes block-local def/use (upward-exposed uses), builds a global
 * register universe, runs a fixed-point iteration over the CFG using DenseBitSets, then
 * materializes the resulting live-in/live-out sets via forEachSetBit.
 */
bool LivenessAnalysisPass::computeGlobalLiveness(MirFunction *func, CodeFlowResult *cfg)
{
    if (!func || !cfg)
        return false;

    const MirId funcId = func->getId();
    const auto &blocks = func->getBlocks();
    const size_t numBlocks = blocks.size();

    // Clear any prior compact or legacy entries for this function before any early return
    // so recomputeForFunction across spill iterations never leaks stale bits.
    if (auto prevIt = m_result.m_functionData.find(funcId); prevIt != m_result.m_functionData.end())
    {
        for (const auto &[oldBlockId, oldIdx] : prevIt->second.m_blockIdToIdx)
        {
            m_result.m_blockToFuncId.erase(oldBlockId);
            if (!m_result.m_def.empty())
                m_result.m_def.erase(oldBlockId);
            if (!m_result.m_use.empty())
                m_result.m_use.erase(oldBlockId);
            if (!m_result.m_liveIn.empty())
                m_result.m_liveIn.erase(oldBlockId);
            if (!m_result.m_liveOut.empty())
                m_result.m_liveOut.erase(oldBlockId);
        }
        m_result.m_functionData.erase(prevIt);
    }

    if (numBlocks == 0)
        return true;

    // Function-scoped scratch arena for all ephemeral bitsets, maps, and CFG indices;
    // FunctionLivenessData remains in m_arena.
    std::array<std::byte, 32 * 1024> scratchBuf;
    std::pmr::monotonic_buffer_resource scratchArena(
            scratchBuf.data(), scratchBuf.size(), std::pmr::new_delete_resource());

    // -------------------------------------------------------------------------
    // 1. Assign Contiguous [0, numBlocks) Indices to Basic Blocks
    // -------------------------------------------------------------------------
    std::pmr::vector<const MirBlock *> blockList(&scratchArena);
    blockList.reserve(numBlocks);

    std::pmr::unordered_map<MirId, uint32_t> blockIdToDenseIdx(numBlocks * 2, &scratchArena);

    uint32_t bIdx = 0;
    for (const MirBlock *block : blocks)
    {
        blockList.push_back(block);
        MirId bId = block->getId();
        blockIdToDenseIdx.emplace(bId, bIdx++);
        m_result.m_blockToFuncId[bId] = funcId;

        if (!m_result.m_def.empty())
            m_result.m_def.erase(bId);
        if (!m_result.m_use.empty())
            m_result.m_use.erase(bId);
        if (!m_result.m_liveIn.empty())
            m_result.m_liveIn.erase(bId);
        if (!m_result.m_liveOut.empty())
            m_result.m_liveOut.erase(bId);
    }

    // -------------------------------------------------------------------------
    // 2. Index All Registers in Function into Scratch Universe
    // -------------------------------------------------------------------------
    std::pmr::vector<MirRegisterRef> tempRegUniverse(&scratchArena);
    std::pmr::unordered_map<MirRegisterRef, uint32_t> tempRegToIdx(&scratchArena);
    std::pmr::vector<MirRegisterRef> readRegs(&scratchArena);
    std::pmr::vector<MirRegisterRef> writtenRegs(&scratchArena);

    auto getOrAddTempReg = [&](const MirRegisterRef &reg) -> uint32_t
    {
        auto [it, inserted] = tempRegToIdx.emplace(reg, static_cast<uint32_t>(tempRegUniverse.size()));
        if (inserted)
            tempRegUniverse.push_back(reg);
        return it->second;
    };

    for (size_t i = 0; i < numBlocks; ++i)
    {
        for (const MirInstruction *instr : blockList[i]->getInstructions())
        {
            instr->getUsedRegisters(readRegs);
            for (const auto &reg : readRegs)
                getOrAddTempReg(reg);

            instr->getDefinedRegisters(writtenRegs);
            for (const auto &reg : writtenRegs)
                getOrAddTempReg(reg);
        }
    }

    const size_t totalRegs = tempRegUniverse.size();

    // 2b. Build physical sub-register / super-register alias lists (zero-cost when no physical regs exist).
    // If physical register P contains sub-parts S (e.g. ARM32 D0 -> {S0, S1}, Q0 -> {D0, D1}):
    //   - Defining P defines P and all its sub-parts S present in tempRegUniverse.
    //   - Using S marks S and all enclosing super-registers P present in tempRegUniverse as used.
    //   - Using P marks P and all its sub-parts S present in tempRegUniverse as used.
    std::pmr::vector<std::pmr::vector<uint32_t>> physDefAliases(&scratchArena);
    std::pmr::vector<std::pmr::vector<uint32_t>> physUseAliases(&scratchArena);
    bool hasAnyPhysAliases = false;

    for (uint32_t idx = 0; idx < totalRegs; ++idx)
    {
        const MirRegisterRef &reg = tempRegUniverse[idx];
        if (reg.isVirtual() || !reg.getClass())
            continue;

        const MirRegisterDescriptor *desc = nullptr;
        for (const auto &[name, d] : reg.getClass()->getRegs())
        {
            if (d && d->m_id == reg.getId())
            {
                desc = d;
                break;
            }
        }
        if (!desc || desc->m_subParts.empty())
            continue;

        // Recursively collect all sub-part descriptors present in tempRegUniverse.
        std::pmr::vector<const MirRegisterDescriptor *> stack(&scratchArena);
        for (const MirRegisterDescriptor *sub : desc->m_subParts)
        {
            if (sub)
                stack.push_back(sub);
        }
        while (!stack.empty())
        {
            const MirRegisterDescriptor *cur = stack.back();
            stack.pop_back();
            if (cur->m_owner)
            {
                const MirRegisterRef subRef(cur->m_owner, cur->m_id);
                if (auto it = tempRegToIdx.find(subRef); it != tempRegToIdx.end() && it->second != idx)
                {
                    if (!hasAnyPhysAliases)
                    {
                        physDefAliases.resize(totalRegs, std::pmr::vector<uint32_t>(&scratchArena));
                        physUseAliases.resize(totalRegs, std::pmr::vector<uint32_t>(&scratchArena));
                        hasAnyPhysAliases = true;
                    }
                    const uint32_t subIdx = it->second;
                    physDefAliases[idx].push_back(subIdx);
                    physUseAliases[idx].push_back(subIdx);
                    physUseAliases[subIdx].push_back(idx);
                }
            }
            for (const MirRegisterDescriptor *sub : cur->m_subParts)
            {
                if (sub)
                    stack.push_back(sub);
            }
        }
    }

    // -------------------------------------------------------------------------
    // 3. Compute Block-Local Def / Upward-Exposed Use BitSets (No unordered_set)
    // -------------------------------------------------------------------------
    std::pmr::vector<DenseBitSet> tempDefBits(&scratchArena);
    std::pmr::vector<DenseBitSet> tempUseBits(&scratchArena);
    tempDefBits.reserve(numBlocks);
    tempUseBits.reserve(numBlocks);
    for (size_t i = 0; i < numBlocks; ++i)
    {
        tempDefBits.emplace_back(totalRegs);
        tempUseBits.emplace_back(totalRegs);
    }

    DenseBitSet isCrossBlock(totalRegs, &scratchArena);
    for (size_t i = 0; i < numBlocks; ++i)
    {
        auto &defBits = tempDefBits[i];
        auto &useBits = tempUseBits[i];

        for (const MirInstruction *instr : blockList[i]->getInstructions())
        {
            instr->getUsedRegisters(readRegs);
            for (const auto &reg : readRegs)
            {
                const uint32_t rIdx = tempRegToIdx.at(reg);
                if (!defBits.test(rIdx))
                {
                    useBits.set(rIdx);
                    isCrossBlock.set(rIdx);
                }
                if (hasAnyPhysAliases)
                {
                    for (uint32_t aliasIdx : physUseAliases[rIdx])
                    {
                        if (!defBits.test(aliasIdx))
                        {
                            useBits.set(aliasIdx);
                            isCrossBlock.set(aliasIdx);
                        }
                    }
                }
            }

            instr->getDefinedRegisters(writtenRegs);
            for (const auto &reg : writtenRegs)
            {
                const uint32_t rIdx = tempRegToIdx.at(reg);
                defBits.set(rIdx);
                if (hasAnyPhysAliases)
                {
                    for (uint32_t subIdx : physDefAliases[rIdx])
                    {
                        defBits.set(subIdx);
                    }
                }
            }
        }
    }

    // Identify defs that are physical or used outside their defining block.
    const auto *regInfo = func->getRegisterInfo();
    if (regInfo)
    {
        for (size_t i = 0; i < numBlocks; ++i)
        {
            tempDefBits[i].forEachSetBit(
                    [&](size_t rIdx)
                    {
                        if (isCrossBlock.test(rIdx))
                            return;
                        const MirRegisterRef &reg = tempRegUniverse[rIdx];
                        if (!reg.isVirtual())
                        {
                            isCrossBlock.set(rIdx);
                            return;
                        }
                        auto usesOpt = regInfo->getUses(reg.getId());
                        if (usesOpt && !usesOpt->empty())
                        {
                            for (const auto &use : *usesOpt)
                            {
                                if (use.m_userInst && use.m_userInst->getOwner() != blockList[i])
                                {
                                    isCrossBlock.set(rIdx);
                                    return;
                                }
                            }
                        }
                    });
        }
    }

    // -------------------------------------------------------------------------
    // 4. Partition Register Universe: [0, numGlobalRegs) Global, [numGlobalRegs, totalRegs) Local
    // -------------------------------------------------------------------------
    auto [fnIt, _] = m_result.m_functionData.try_emplace(funcId, m_arena);
    FunctionLivenessData &fnData = fnIt->second;
    fnData.m_funcId = funcId;
    fnData.m_regUniverse.reserve(totalRegs);
    fnData.m_regToIdx.reserve(totalRegs * 2);
    fnData.m_blockIdToIdx.reserve(numBlocks * 2);
    for (size_t i = 0; i < numBlocks; ++i)
    {
        fnData.m_blockIdToIdx.emplace(blockList[i]->getId(), static_cast<uint32_t>(i));
    }

    std::pmr::vector<uint32_t> tempToFinalIdx(totalRegs, 0, &scratchArena);
    for (size_t rIdx = 0; rIdx < totalRegs; ++rIdx)
    {
        if (isCrossBlock.test(rIdx))
        {
            const uint32_t finalIdx = static_cast<uint32_t>(fnData.m_regUniverse.size());
            tempToFinalIdx[rIdx] = finalIdx;
            fnData.m_regUniverse.push_back(tempRegUniverse[rIdx]);
            fnData.m_regToIdx.emplace(tempRegUniverse[rIdx], finalIdx);
        }
    }
    const size_t numGlobalRegs = fnData.m_regUniverse.size();
    fnData.m_numGlobalRegs = numGlobalRegs;

    for (size_t rIdx = 0; rIdx < totalRegs; ++rIdx)
    {
        if (!isCrossBlock.test(rIdx))
        {
            const uint32_t finalIdx = static_cast<uint32_t>(fnData.m_regUniverse.size());
            tempToFinalIdx[rIdx] = finalIdx;
            fnData.m_regUniverse.push_back(tempRegUniverse[rIdx]);
            fnData.m_regToIdx.emplace(tempRegUniverse[rIdx], finalIdx);
        }
    }

    fnData.m_defBits.reserve(numBlocks);
    fnData.m_useBits.reserve(numBlocks);
    fnData.m_liveInBits.reserve(numBlocks);
    fnData.m_liveOutBits.reserve(numBlocks);

    std::pmr::vector<DenseBitSet> globalDefBits(&scratchArena);
    std::pmr::vector<DenseBitSet> globalUseBits(&scratchArena);
    globalDefBits.reserve(numBlocks);
    globalUseBits.reserve(numBlocks);

    for (size_t i = 0; i < numBlocks; ++i)
    {
        fnData.m_defBits.emplace_back(totalRegs);
        fnData.m_useBits.emplace_back(totalRegs);
        fnData.m_liveInBits.emplace_back(numGlobalRegs);
        fnData.m_liveOutBits.emplace_back(numGlobalRegs);

        globalDefBits.emplace_back(numGlobalRegs);
        globalUseBits.emplace_back(numGlobalRegs);

        tempDefBits[i].forEachSetBit(
                [&](size_t tempIdx)
                {
                    const uint32_t finalIdx = tempToFinalIdx[tempIdx];
                    fnData.m_defBits[i].set(finalIdx);
                    if (finalIdx < numGlobalRegs)
                        globalDefBits[i].set(finalIdx);
                });

        tempUseBits[i].forEachSetBit(
                [&](size_t tempIdx)
                {
                    const uint32_t finalIdx = tempToFinalIdx[tempIdx];
                    fnData.m_useBits[i].set(finalIdx);
                    if (finalIdx < numGlobalRegs)
                        globalUseBits[i].set(finalIdx);
                });
    }

    if (numGlobalRegs == 0)
        return true;

    // -------------------------------------------------------------------------
    // 5. Build Dense CFG Successors & Predecessors
    // -------------------------------------------------------------------------
    std::pmr::vector<std::pmr::vector<uint32_t>> denseSuccessors(numBlocks, &scratchArena);
    std::pmr::vector<std::pmr::vector<uint32_t>> densePredecessors(numBlocks, &scratchArena);
    for (size_t i = 0; i < numBlocks; ++i)
    {
        MirId blockId = blockList[i]->getId();
        const std::span<const MirId> successors = cfg->getSuccessors(blockId);
        denseSuccessors[i].reserve(successors.size());
        for (MirId succId : successors)
        {
            auto succIt = blockIdToDenseIdx.find(succId);
            if (succIt != blockIdToDenseIdx.end())
            {
                const uint32_t sIdx = succIt->second;
                denseSuccessors[i].push_back(sIdx);
                densePredecessors[sIdx].push_back(static_cast<uint32_t>(i));
            }
        }
    }

    // -------------------------------------------------------------------------
    // 6. Backward Worklist Solver
    // -------------------------------------------------------------------------
    std::pmr::vector<uint32_t> worklist(&scratchArena);
    worklist.reserve(numBlocks * 2);
    DenseBitSet inWorklist(numBlocks, &scratchArena);
    for (uint32_t i = 0; i < static_cast<uint32_t>(numBlocks); ++i)
    {
        worklist.push_back(i);
        inWorklist.set(i);
    }

    while (!worklist.empty())
    {
        const uint32_t b = worklist.back();
        worklist.pop_back();
        inWorklist.clearBit(b);

        auto &liveOut = fnData.m_liveOutBits[b];
        auto &liveIn = fnData.m_liveInBits[b];

        // LiveOut[B] = Union of LiveIn[S] for all Successors S
        for (uint32_t succIdx : denseSuccessors[b])
        {
            liveOut.unionWith(fnData.m_liveInBits[succIdx]);
        }

        // LiveIn[B] = Use[B] | (LiveOut[B] & ~Def[B])
        if (liveIn.computeLiveIn(globalUseBits[b], liveOut, globalDefBits[b]))
        {
            for (uint32_t predIdx : densePredecessors[b])
            {
                if (!inWorklist.test(predIdx))
                {
                    inWorklist.set(predIdx);
                    worklist.push_back(predIdx);
                }
            }
        }
    }

    return true;
}

/**
 * Traces the final def, use, live-in and live-out sets; skips all work when trace diagnostics are
 * disabled.
 */
void LivenessAnalysisPass::printResult()
{
    auto *diag = m_ctx->getDiagCollector();
    if (!diag->isDiagEnabledForType(DiagnosticMessageType::Diag_Trace))
        return;

    const auto *res = getResult();
    auto log = diag->trace(getName(), "Final Liveness Analysis");

    if (res->m_functionData.empty())
    {
        log.appendNote("Def\n{}", printMirRegMap(m_ctx, res->m_def));
        log.appendNote("Use\n{}", printMirRegMap(m_ctx, res->m_use));
        log.appendNote("LiveIn\n{}", printMirRegMap(m_ctx, res->m_liveIn));
        log.appendNote("LiveOut\n{}", printMirRegMap(m_ctx, res->m_liveOut));
        return;
    }

    auto formatKind = [&](const char *title, auto fn)
    {
        std::string out;
        for (const auto &[funcId, fnData] : res->m_functionData)
        {
            for (const auto &[blockId, bIdx] : fnData.m_blockIdToIdx)
            {
                MirBlock *block = m_ctx->getBlockById(blockId);
                out += MirPrinter::printToString(block, MirPrinterDetail::General);
                bool any = false;
                fn(blockId,
                   [&](const MirRegisterRef &reg)
                   {
                       any = true;
                       out += "\t" + MirPrinter::printToString(reg) + "\n";
                   });
                if (!any)
                    out += "\tempty\n";
            }
        }
        log.appendNote("{}\n{}", title, out);
    };

    formatKind("Def", [&](MirId bId, auto &&cb) { res->forEachDef(bId, cb); });
    formatKind("Use", [&](MirId bId, auto &&cb) { res->forEachUse(bId, cb); });
    formatKind("LiveIn", [&](MirId bId, auto &&cb) { res->forEachLiveIn(bId, cb); });
    formatKind("LiveOut", [&](MirId bId, auto &&cb) { res->forEachLiveOut(bId, cb); });
}