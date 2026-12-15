#include "RegisterAllocator/RegisterAllocationStrategy.h"
#include "Block/MirBlock.h"
#include "Builder/MirBuilderContext.h"
#include "Descriptors/TargetDesc.h"
#include "Diagnostics/DiagnosticCollector.h"
#include "Function/CallingConvDesc.h"
#include "Function/MirFunction.h"
#include "Function/MirFunctionBuilder.h"
#include "Function/MirFunctionStackFrame.h"
#include "HelperClasses/DenseBitSet.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionBuilder.h"
#include "Instruction/MirTargetInstructionDesc.h"
#include "MirPasses/MirPassManager.h"
#include "MirPasses/Passes/CodeFlowAnalysisPass.h"
#include "MirPasses/Passes/LivenessAnalysisPass.h"
#include "Operand/MirOperandBuilder.h"
#include "Operand/MirOperands.h"
#include "Operand/MirRegisterBank.h"
#include "Operand/MirRegisterClass.h"
#include "RegisterAllocator/MirRegisterAllocator.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <memory_resource>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace
{

constexpr uint32_t kInvalidIdx = std::numeric_limits<uint32_t>::max();

struct LiveInterval
{
    MirRegisterRef reg;
    uint32_t denseId{ 0 };
    uint32_t start{ kInvalidIdx };
    uint32_t end{ 0 };
    double spillCost{ 0.0 };
    bool crossesCall{ false };
    bool spilled{ false };
    MirRegisterRef assignedPhys;
    StackFrameObject *spillSlot{ nullptr };
};

bool isSameBankAndId(const MirRegisterRef &a, const MirRegisterRef &b)
{
    if (a.getId() != b.getId())
        return false;
    MirRegisterBank *bankA = a.getClass() ? a.getClass()->getBank() : nullptr;
    MirRegisterBank *bankB = b.getClass() ? b.getClass()->getBank() : nullptr;
    return bankA == bankB;
}

} // namespace

std::unique_ptr<IRegisterAllocationStrategy> createRegisterAllocationStrategy(RegAllocStrategyKind kind)
{
    switch (kind)
    {
        case RegAllocStrategyKind::LinearScan:
            return std::make_unique<LinearScanStrategy>();
        case RegAllocStrategyKind::GraphColoring:
        default:
            return std::make_unique<GraphColoringStrategy>();
    }
}

bool GraphColoringStrategy::allocate(MirFunction *func,
                                     MirBuilderContext *ctx,
                                     TargetDesc *targetDesc,
                                     MirRegisterAllocator *regAllocator,
                                     MirPassManager *passManager,
                                     RegisterAllocatorCtx *raCtx)
{
    // Mega-function fast-path: functions with huge CFGs (e.g., bytecode interpreters like
    // sqlite3VdbeExec) exhibit O(V^2) interference graph density across spill iterations.
    // Delegate extreme outliers to LinearScanStrategy while keeping full Chaitin-Briggs
    // graph coloring for all normal functions.
    constexpr size_t kGraphColoringMaxBlocks = 400;
    if (func && func->getBlockCount() > kGraphColoringMaxBlocks)
    {
        LinearScanStrategy fallback;
        return fallback.allocate(func, ctx, targetDesc, regAllocator, passManager, raCtx);
    }

    (void)targetDesc;
    bool allocationComplete = false;
    size_t iterationCount = 0;
    constexpr size_t maxIterations = 100;

    LivenessAnalysisPass *livenessAnalysis = passManager->getAnalysis<LivenessAnalysisPass>(ctx);
    CodeFlowAnalysisPass *cfgPass = passManager->getCachedAnalysis<CodeFlowAnalysisPass>();
    if (!cfgPass)
    {
        cfgPass = passManager->getAnalysis<CodeFlowAnalysisPass>(ctx);
    }

    while (!allocationComplete && iterationCount < maxIterations)
    {
        iterationCount++;

        if (iterationCount > 1)
        {
            // Spill rewriting only inserts/updates instructions within existing blocks; CFG edges are
            // invariant, so recompute liveness for this function only without module-wide invalidation.
            CodeFlowResult *cfgResult = cfgPass ? cfgPass->getResult() : nullptr;
            if (!livenessAnalysis || !livenessAnalysis->recomputeForFunction(func, cfgResult))
            {
                passManager->invalidateAnalysis();
                livenessAnalysis = passManager->getAnalysis<LivenessAnalysisPass>(ctx);
                cfgPass = passManager->getCachedAnalysis<CodeFlowAnalysisPass>();
            }
        }

        // Iteration-scoped scratch arena: 100% of graph/coalescing/simplification memory
        // is reclaimed at the end of every spill iteration.
        std::array<std::byte, 64 * 1024> stackBuf;
        std::pmr::monotonic_buffer_resource iterScratch(
                stackBuf.data(), stackBuf.size(), std::pmr::new_delete_resource());
        raCtx->beginIteration(&iterScratch);

        LivenessResult *result = livenessAnalysis ? livenessAnalysis->getResult() : nullptr;
        if (!result)
        {
            raCtx->endIteration();
            return false;
        }

        raCtx->m_cfg = cfgPass ? cfgPass->getResult() : nullptr;

        if (!regAllocator->buildInterferenceGraph(result, raCtx))
        {
            raCtx->endIteration();
            ctx->getDiagCollector()->builder(Diag_Error, "RegisterAllocatorPass")
                    << "Failed to build interference graph for function " << func->getName();
            return false;
        }

        if (raCtx->m_coalescingEnabled)
        {
            regAllocator->coalesce(raCtx);
        }

        regAllocator->evaluateInterferenceGraphDegree(raCtx);

        if (!regAllocator->simplify(raCtx))
        {
            raCtx->endIteration();
            ctx->getDiagCollector()->builder(Diag_Error, "RegisterAllocatorPass")
                    << "Simplification failed for function " << func->getName();
            return false;
        }

        allocationComplete = regAllocator->selectColors(raCtx);
        if (allocationComplete)
        {
            regAllocator->rewriteColors(raCtx);
        }
        raCtx->endIteration();
    }

    if (!allocationComplete)
    {
        ctx->getDiagCollector()->builder(Diag_Error, "RegisterAllocatorPass")
                << "Register allocation exceeded maximum iteration limit without converging for " << func->getName();
        return false;
    }

    return true;
}

bool LinearScanStrategy::allocate(MirFunction *func,
                                  MirBuilderContext *ctx,
                                  TargetDesc *targetDesc,
                                  MirRegisterAllocator *regAllocator,
                                  MirPassManager *passManager,
                                  RegisterAllocatorCtx *raCtx)
{
    (void)targetDesc;
    std::array<std::byte, 64 * 1024> stackBuf;
    std::pmr::monotonic_buffer_resource scratch(stackBuf.data(), stackBuf.size(), std::pmr::new_delete_resource());
    raCtx->beginIteration(&scratch);
    struct IterationGuard
    {
        RegisterAllocatorCtx *ctx;
        ~IterationGuard() { ctx->endIteration(); }
    } iterGuard{ raCtx };

    CallingConvDesc *cc = func->getCallingConv();
    MirFunctionAnalysisData *analysisData = func->getAnalysisData();
    MirFunctionStackFrame *stackFrame = func->getStackFrame();
    MirFunctionBuilder fBuilder(ctx);

    // 1. Reserve FP/SP registers across all classes in their bank.
    std::pmr::unordered_set<MirRegisterRef> reservedRegs(&scratch);
    if (cc)
    {
        auto reserveBankReg = [&](MirRegisterRef reg)
        {
            reservedRegs.insert(reg);
            if (auto *cls = reg.getClass())
            {
                if (auto *bank = cls->getBank())
                {
                    for (const auto &[name, otherClass] : bank->getClasses())
                    {
                        for (const auto &[regName, regDesc] : otherClass->getRegs())
                        {
                            if (regDesc->m_id == reg.getId())
                            {
                                reservedRegs.insert(MirRegisterRef::preg(regDesc));
                            }
                        }
                    }
                }
            }
        };

        MirRegisterRef fpReg = cc->getFramePointerReg();
        if (fpReg.isPhysical())
        {
            reserveBankReg(fpReg);
        }
        MirRegisterRef spReg = cc->getStackPointerReg();
        if (spReg.isPhysical())
        {
            reserveBankReg(spReg);
        }
    }

    if (regAllocator)
    {
        regAllocator->collectTargetReservedRegs(targetDesc, reservedRegs);
    }

    // 2. Gather blocks and number instructions linearly.
    const auto &blocks = func->getBlocks();
    const size_t numBlocks = blocks.size();
    if (numBlocks == 0)
    {
        return true;
    }

    std::pmr::vector<MirBlock *> blockList(&scratch);
    blockList.reserve(numBlocks);
    std::pmr::unordered_map<MirId, uint32_t> blockToIdx(&scratch);
    blockToIdx.reserve(numBlocks);

    struct BlockRange
    {
        uint32_t start{ 0 };
        uint32_t end{ 0 };
    };
    std::pmr::vector<BlockRange> blockRanges(numBlocks, &scratch);
    std::pmr::vector<uint32_t> callPositions(&scratch);
    std::pmr::vector<uint32_t> dallocPositions(&scratch);

    uint32_t totalInsts = 0;
    for (MirBlock *block : blocks)
    {
        const uint32_t bIdx = static_cast<uint32_t>(blockList.size());
        blockToIdx[block->getId()] = bIdx;
        blockList.push_back(block);

        blockRanges[bIdx].start = totalInsts;
        for (MirInstruction *inst : block->getInstructions())
        {
            if (regAllocator->isInstructionDAlloc(inst))
            {
                analysisData->m_hasDynamicAllocs = true;
                dallocPositions.push_back(totalInsts);
            }
            const bool isCall = (inst->getOpCode() == MirInstructionOpCode::CALL) ||
                                (inst->getTargetDesc() &&
                                 (inst->getTargetDesc()->getTargetFlags() & MirInstructionFlags::IsCall));
            if (isCall)
            {
                analysisData->m_hasCalls = true;
                callPositions.push_back(totalInsts);
            }
            ++totalInsts;
        }
        blockRanges[bIdx].end = totalInsts > blockRanges[bIdx].start ? totalInsts - 1 : blockRanges[bIdx].start;
    }

    // 3. Index all registers (virtual + physical) and compute block-local Def/Use bitsets.
    std::pmr::vector<MirRegisterRef> regUniverse(&scratch);
    std::pmr::unordered_map<MirRegisterRef, uint32_t> regToIdx(&scratch);
    std::pmr::unordered_map<MirRegisterRef, MirInstruction *> definingInstMap(&scratch);
    std::pmr::unordered_map<MirRegisterRef, size_t> defCount(&scratch);

    auto getOrAddReg = [&](const MirRegisterRef &ref) -> uint32_t
    {
        auto [it, inserted] = regToIdx.emplace(ref, static_cast<uint32_t>(regUniverse.size()));
        if (inserted)
        {
            regUniverse.push_back(ref);
        }
        return it->second;
    };

    // Pre-scan to size the register universe.
    std::pmr::vector<MirRegisterRef> defs(&scratch);
    std::pmr::vector<MirRegisterRef> uses(&scratch);
    for (MirBlock *block : blockList)
    {
        for (MirInstruction *inst : block->getInstructions())
        {
            inst->getDefinedRegisters(defs);
            for (const auto &d : defs)
            {
                getOrAddReg(d);
                if (d.isVirtual())
                {
                    defCount[d]++;
                    definingInstMap[d] = inst;
                }
            }
            inst->getUsedRegisters(uses);
            for (const auto &u : uses)
            {
                getOrAddReg(u);
            }
        }
    }

    const size_t numRegs = regUniverse.size();
    if (numRegs == 0)
    {
        return true;
    }

    std::pmr::vector<DenseBitSet> defBits(&scratch);
    std::pmr::vector<DenseBitSet> useBits(&scratch);
    std::pmr::vector<DenseBitSet> liveInBits(&scratch);
    std::pmr::vector<DenseBitSet> liveOutBits(&scratch);
    defBits.reserve(numBlocks);
    useBits.reserve(numBlocks);
    liveInBits.reserve(numBlocks);
    liveOutBits.reserve(numBlocks);
    for (size_t i = 0; i < numBlocks; ++i)
    {
        defBits.emplace_back(numRegs);
        useBits.emplace_back(numRegs);
        liveInBits.emplace_back(numRegs);
        liveOutBits.emplace_back(numRegs);
    }

    for (size_t bIdx = 0; bIdx < numBlocks; ++bIdx)
    {
        for (MirInstruction *inst : blockList[bIdx]->getInstructions())
        {
            inst->getUsedRegisters(uses);
            for (const auto &u : uses)
            {
                const uint32_t id = regToIdx[u];
                if (!defBits[bIdx].test(id))
                {
                    useBits[bIdx].set(id);
                }
            }
            inst->getDefinedRegisters(defs);
            for (const auto &d : defs)
            {
                defBits[bIdx].set(regToIdx[d]);
            }
        }
    }

    // 4. Backward dataflow liveness using CFG successors.
    CodeFlowAnalysisPass *cfgPass = passManager->getCachedAnalysis<CodeFlowAnalysisPass>();
    if (!cfgPass)
    {
        cfgPass = passManager->getAnalysis<CodeFlowAnalysisPass>(ctx);
    }
    CodeFlowResult *cfg = cfgPass ? cfgPass->getResult() : nullptr;

    std::pmr::vector<std::pmr::vector<uint32_t>> denseSuccs(numBlocks, &scratch);
    std::pmr::vector<std::pmr::vector<uint32_t>> densePreds(numBlocks, &scratch);
    if (cfg)
    {
        for (size_t bIdx = 0; bIdx < numBlocks; ++bIdx)
        {
            const auto succs = cfg->getSuccessors(blockList[bIdx]->getId());
            denseSuccs[bIdx].reserve(succs.size());
            for (MirId sId : succs)
            {
                auto it = blockToIdx.find(sId);
                if (it != blockToIdx.end())
                {
                    const uint32_t sIdx = it->second;
                    denseSuccs[bIdx].push_back(sIdx);
                    densePreds[sIdx].push_back(static_cast<uint32_t>(bIdx));
                }
            }
        }
    }

    std::pmr::vector<uint32_t> worklist(&scratch);
    worklist.reserve(numBlocks * 2);
    DenseBitSet inWorklist(numBlocks, &scratch);
    for (uint32_t bIdx = 0; bIdx < static_cast<uint32_t>(numBlocks); ++bIdx)
    {
        worklist.push_back(bIdx);
        inWorklist.set(bIdx);
    }

    while (!worklist.empty())
    {
        const uint32_t b = worklist.back();
        worklist.pop_back();
        inWorklist.clearBit(b);

        auto &liveOut = liveOutBits[b];
        auto &liveIn = liveInBits[b];

        for (uint32_t succIdx : denseSuccs[b])
        {
            liveOut.unionWith(liveInBits[succIdx]);
        }

        if (liveIn.computeLiveIn(useBits[b], liveOut, defBits[b]))
        {
            for (uint32_t predIdx : densePreds[b])
            {
                if (!inWorklist.test(predIdx))
                {
                    inWorklist.set(predIdx);
                    worklist.push_back(predIdx);
                }
            }
        }
    }

    // 5. Build compact live intervals [start, end] for all virtual and physical registers.
    std::pmr::vector<LiveInterval> intervals(numRegs, &scratch);
    for (uint32_t r = 0; r < numRegs; ++r)
    {
        intervals[r].reg = regUniverse[r];
        intervals[r].denseId = r;
    }

    auto extendRange = [&](uint32_t r, uint32_t pos)
    {
        if (pos < intervals[r].start)
        {
            intervals[r].start = pos;
        }
        if (pos > intervals[r].end)
        {
            intervals[r].end = pos;
        }
    };

    uint32_t instPos = 0;
    for (size_t bIdx = 0; bIdx < numBlocks; ++bIdx)
    {
        const uint32_t bStart = blockRanges[bIdx].start;
        const uint32_t bEnd = blockRanges[bIdx].end;
        const bool hasInsts = !blockList[bIdx]->getInstructions().empty();
        const size_t depth = cfg ? cfg->getLoopDepth(blockList[bIdx]->getId()) : 0;
        const double weight = std::pow(10.0, static_cast<double>(std::min<size_t>(depth, 4)));

        if (hasInsts)
        {
            liveInBits[bIdx].forEachSetBit([&](size_t bit) { extendRange(static_cast<uint32_t>(bit), bStart); });
            liveOutBits[bIdx].forEachSetBit([&](size_t bit) { extendRange(static_cast<uint32_t>(bit), bEnd); });
        }

        for (MirInstruction *inst : blockList[bIdx]->getInstructions())
        {
            inst->getUsedRegisters(uses);
            for (const auto &u : uses)
            {
                const uint32_t idx = regToIdx[u];
                extendRange(idx, instPos);
                intervals[idx].spillCost += weight;
            }
            inst->getDefinedRegisters(defs);
            for (const auto &d : defs)
            {
                const uint32_t idx = regToIdx[d];
                extendRange(idx, instPos);
                intervals[idx].spillCost += weight;
            }
            ++instPos;
        }
    }

    auto isSoundRematerializable = [&](const MirRegisterRef &regRef, MirRegister *vreg) -> bool
    {
        if (!vreg)
            return false;
        auto countIt = defCount.find(regRef);
        if (countIt == defCount.end() || countIt->second != 1)
            return false;

        auto defIt = definingInstMap.find(regRef);
        MirInstruction *defInst = (defIt != definingInstMap.end()) ? defIt->second : nullptr;
        if (!defInst || !regAllocator->isRematerializable(vreg, defInst))
            return false;

        defInst->getUsedRegisters(uses);
        for (const auto &u : uses)
        {
            if (u.isVirtual())
                return false;
        }
        return true;
    };

    for (const auto &[regRef, count] : defCount)
    {
        if (count != 1)
            continue;
        MirRegister *vreg = func->getRegisterInfo() ? func->getRegisterInfo()->getRegister(regRef.getId()) : nullptr;
        if (!vreg)
            vreg = ctx->getRegisterById(regRef.getId());
        if (isSoundRematerializable(regRef, vreg))
        {
            intervals[regToIdx[regRef]].spillCost *= 0.5;
        }
    }

    // Collect fixed physical intervals per bank and virtual intervals to allocate.
    struct FixedRange
    {
        size_t physId;
        uint32_t start;
        uint32_t end;
    };
    std::pmr::unordered_map<MirRegisterBank *, std::pmr::vector<FixedRange>> fixedPhysByBank(&scratch);
    std::pmr::vector<LiveInterval *> vregIntervals(&scratch);

    for (uint32_t r = 0; r < numRegs; ++r)
    {
        LiveInterval &iv = intervals[r];
        if (iv.start == kInvalidIdx)
        {
            continue;
        }
        if (iv.reg.isPhysical())
        {
            MirRegisterBank *bank = iv.reg.getClass() ? iv.reg.getClass()->getBank() : nullptr;
            auto [it, _] = fixedPhysByBank.try_emplace(bank);
            it->second.push_back({ iv.reg.getId(), iv.start, iv.end });
        }
        else
        {
            // Check whether this interval spans across any CALL instruction.
            auto callIt = std::upper_bound(callPositions.begin(), callPositions.end(), iv.start);
            if (callIt != callPositions.end() && *callIt < iv.end)
            {
                iv.crossesCall = true;
            }
            vregIntervals.push_back(&iv);
        }
    }

    if (!dallocPositions.empty() && cc)
    {
        if (auto scratchId = regAllocator->getDAllocScratchRegId(); scratchId.has_value())
        {
            MirRegisterRef fpReg = cc->getFramePointerReg();
            MirRegisterBank *gprBank = fpReg.getClass() ? fpReg.getClass()->getBank() : nullptr;
            auto [it, _] = fixedPhysByBank.try_emplace(gprBank);
            for (uint32_t pos : dallocPositions)
            {
                it->second.push_back({ *scratchId, pos, pos });
            }
        }
    }

    std::sort(vregIntervals.begin(),
              vregIntervals.end(),
              [](const LiveInterval *a, const LiveInterval *b)
              {
                  if (a->start != b->start)
                      return a->start < b->start;
                  if (a->end != b->end)
                      return a->end < b->end;
                  return a->denseId < b->denseId;
              });

    // Build caller-saved lookup per bank for O(1) check.
    std::pmr::unordered_map<MirRegisterBank *, std::pmr::unordered_set<size_t>> callerSavedByBank(&scratch);
    if (cc)
    {
        for (const auto &csReg : cc->getAllCallerSavedRegs())
        {
            MirRegisterBank *bank = csReg.getClass() ? csReg.getClass()->getBank() : nullptr;
            auto [it, _] = callerSavedByBank.try_emplace(bank);
            it->second.insert(csReg.getId());
        }
    }

    // 6. Linear-scan allocation.
    // Sort register-class descriptors by m_id so iteration never depends on unordered_map bucket order.
    std::pmr::unordered_map<MirRegisterClass *, std::pmr::vector<MirRegisterDescriptor *>> sortedRegsCache(&scratch);
    auto getSortedClassRegs = [&](MirRegisterClass *cls) -> const std::pmr::vector<MirRegisterDescriptor *> &
    {
        auto it = sortedRegsCache.find(cls);
        if (it != sortedRegsCache.end())
            return it->second;

        auto &vec = sortedRegsCache.try_emplace(cls).first->second;
        const auto &regs = cls->getRegs();
        vec.reserve(regs.size());
        for (const auto &[name, desc] : regs)
        {
            vec.push_back(desc);
        }
        std::sort(vec.begin(),
                  vec.end(),
                  [](const MirRegisterDescriptor *a, const MirRegisterDescriptor *b) { return a->m_name < b->m_name; });
        return vec;
    };

    // Reserve up to 3 non-reserved, non-fixed registers per bank as spill/reload scratch registers
    // so step 8 always has collision-free scratch registers even for 3-operand instructions.
    std::pmr::unordered_map<MirRegisterBank *, std::pmr::unordered_set<size_t>> scratchPhysByBank(&scratch);
    for (LiveInterval *iv : vregIntervals)
    {
        MirRegisterClass *cls = iv->reg.getClass();
        if (!cls)
            continue;
        MirRegisterBank *bank = cls->getBank();
        if (scratchPhysByBank.contains(bank))
            continue;

        auto &scratchSet = scratchPhysByBank.try_emplace(bank).first->second;
        const auto &sortedRegs = getSortedClassRegs(cls);
        std::pmr::vector<MirRegisterDescriptor *> cands(&scratch);
        cands.reserve(sortedRegs.size());
        for (MirRegisterDescriptor *desc : sortedRegs)
        {
            if (reservedRegs.contains(MirRegisterRef::preg(desc)))
                continue;
            bool inFixed = false;
            if (auto fIt = fixedPhysByBank.find(bank); fIt != fixedPhysByBank.end())
            {
                for (const auto &fr : fIt->second)
                {
                    if (fr.physId == desc->m_id)
                    {
                        inFixed = true;
                        break;
                    }
                }
            }
            if (!inFixed)
            {
                cands.push_back(desc);
            }
        }
        // Keep at least 4 allocatable registers; reserve up to 3 from the tail as scratch.
        for (size_t k = 0; k < 3 && cands.size() > 4 + k; ++k)
        {
            scratchSet.insert(cands[cands.size() - 1 - k]->m_id);
        }
    }

    std::pmr::vector<LiveInterval *> active(&scratch);
    std::pmr::unordered_map<MirRegisterRef, MirRegisterRef> allocatedVRegs(&scratch);
    std::pmr::unordered_map<MirRegisterRef, StackFrameObject *> spilledVRegs(&scratch);

    auto isFixedConflict = [&](MirRegisterBank *bank, size_t physId, uint32_t start, uint32_t end) -> bool
    {
        auto it = fixedPhysByBank.find(bank);
        if (it == fixedPhysByBank.end())
            return false;
        for (const auto &fr : it->second)
        {
            if (fr.physId == physId && !(fr.end < start || fr.start > end))
                return true;
        }
        return false;
    };

    auto isCallerSaved = [&](MirRegisterBank *bank, size_t physId) -> bool
    {
        auto it = callerSavedByBank.find(bank);
        return it != callerSavedByBank.end() && it->second.contains(physId);
    };

    for (LiveInterval *cur : vregIntervals)
    {
        // Expire intervals that ended before cur->start.
        active.erase(std::remove_if(active.begin(),
                                    active.end(),
                                    [cur](const LiveInterval *a) { return a->end < cur->start; }),
                     active.end());

        MirRegisterClass *regClass = cur->reg.getClass();
        if (!regClass)
        {
            ctx->getDiagCollector()->error("LinearScanStrategy", "Virtual register missing register class");
            return false;
        }
        MirRegisterBank *bank = regClass->getBank();

        // Collect physical IDs currently occupied by active intervals in the same bank.
        std::pmr::unordered_set<size_t> activePhysIds(&scratch);
        for (const LiveInterval *a : active)
        {
            MirRegisterBank *aBank = a->assignedPhys.getClass() ? a->assignedPhys.getClass()->getBank() : nullptr;
            if (aBank == bank)
            {
                activePhysIds.insert(a->assignedPhys.getId());
            }
        }

        MirRegisterRef chosenPhys;
        const auto &sortedRegs = getSortedClassRegs(regClass);
        for (MirRegisterDescriptor *regDesc : sortedRegs)
        {
            MirRegisterRef cand = MirRegisterRef::preg(regDesc);
            if (reservedRegs.contains(cand))
                continue;
            if (auto sIt = scratchPhysByBank.find(bank);
                sIt != scratchPhysByBank.end() && sIt->second.contains(regDesc->m_id))
                continue;
            if (activePhysIds.contains(regDesc->m_id))
                continue;
            if (cur->crossesCall && isCallerSaved(bank, regDesc->m_id))
                continue;
            if (isFixedConflict(bank, regDesc->m_id, cur->start, cur->end))
                continue;

            chosenPhys = cand;
            break;
        }

        if (chosenPhys.isPhysical())
        {
            cur->assignedPhys = chosenPhys;
            active.push_back(cur);
            allocatedVRegs[cur->reg] = chosenPhys;
            continue;
        }

        // Spill: prefer spilling lower-weight (outer) intervals over deeply nested loop intervals,
        // breaking ties by choosing the active interval that ends latest.
        auto spillDensity = [](const LiveInterval *iv) -> double
        {
            const double len = static_cast<double>(iv->end >= iv->start ? (iv->end - iv->start + 1) : 1);
            return iv->spillCost / len;
        };

        LiveInterval *spillCandidate = nullptr;
        for (LiveInterval *a : active)
        {
            MirRegisterBank *aBank = a->assignedPhys.getClass() ? a->assignedPhys.getClass()->getBank() : nullptr;
            if (aBank != bank)
                continue;
            if (a->assignedPhys.getClass() != regClass)
                continue;
            if (cur->crossesCall && isCallerSaved(bank, a->assignedPhys.getId()))
                continue;
            if (isFixedConflict(bank, a->assignedPhys.getId(), cur->start, cur->end))
                continue;
            if (!spillCandidate ||
                spillDensity(a) < spillDensity(spillCandidate) ||
                (spillDensity(a) == spillDensity(spillCandidate) && a->end > spillCandidate->end))
            {
                spillCandidate = a;
            }
        }

        if (spillCandidate &&
            (spillDensity(spillCandidate) < spillDensity(cur) ||
             (spillDensity(spillCandidate) == spillDensity(cur) && spillCandidate->end > cur->end)))
        {
            cur->assignedPhys = spillCandidate->assignedPhys;
            allocatedVRegs[cur->reg] = cur->assignedPhys;

            spillCandidate->spilled = true;
            allocatedVRegs.erase(spillCandidate->reg);
            spilledVRegs[spillCandidate->reg] = nullptr;

            active.erase(std::remove(active.begin(), active.end(), spillCandidate), active.end());
            active.push_back(cur);
        }
        else
        {
            cur->spilled = true;
            spilledVRegs[cur->reg] = nullptr;
        }
    }

    // 7. Record callee-saved registers used and rewrite non-spilled virtual registers.
    if (cc)
    {
        for (const auto &[vreg, physRef] : allocatedVRegs)
        {
            const auto &calleeSaved = cc->getCalleeSavedRegs(vreg.getClass());
            for (const auto &csReg : calleeSaved)
            {
                if (isSameBankAndId(csReg, physRef))
                {
                    fBuilder.addPhysRegUse(func, csReg);
                    break;
                }
            }
        }
    }

    for (MirBlock *block : blockList)
    {
        for (MirInstruction *inst : block->getInstructions())
        {
            auto &operands = inst->getOperands();
            for (size_t i = 0; i < operands.size(); ++i)
            {
                auto rewriteReg = [&](MirRegister *reg)
                {
                    if (!reg)
                        return;
                    MirRegisterRef ref = reg->getRef();
                    if (!ref.isVirtual())
                        return;

                    auto it = allocatedVRegs.find(ref);
                    if (it != allocatedVRegs.end())
                    {
                        const MirRegisterRef &physRef = it->second;
                        bool isFpr = false;
                        if (physRef.getClass() && physRef.getClass()->getBank())
                        {
                            isFpr = (physRef.getClass()->getBank()->getKind() == MirRegisterBankKind::FPR);
                        }
                        analysisData->m_vregToLocation[ref.getId()] = {
                            .isSpill = false,
                            .physRegId = static_cast<uint32_t>(physRef.getId()),
                            .isFpr = isFpr,
                            .spillSlotId = 0
                        };
                        reg->setRef(physRef);
                    }
                };

                if (operands[i]->isOfType<MirRegister>())
                {
                    rewriteReg(operands[i]->get<MirRegister>());
                }
                else if (auto *mem = operands[i]->get<MirMemory>())
                {
                    rewriteReg(mem->getBase());
                    rewriteReg(mem->getIndex());
                }
            }
        }
    }

    // 8. Allocate spill slots and rewrite spilled virtual registers with free scratch physical registers.
    if (!spilledVRegs.empty())
    {
        MirOperandBuilder opBuilder(ctx);
        std::pmr::unordered_set<MirRegisterRef> rematSpilled(&scratch);
        // Linear-scan stack-slot coloring: reuse spill slots across disjoint spilled
        // live intervals of matching (byteSize, alignment) to shrink stack frames and
        // maximize compact disp8(%rbp) encodings.
        struct SpilledItem
        {
            MirRegisterRef ref;
            MirRegister *vreg;
            uint32_t start;
            uint32_t end;
            uint64_t slotKey;
        };
        std::vector<SpilledItem> spillItems;
        spillItems.reserve(spilledVRegs.size());

        for (auto &[spillRef, slotPtr] : spilledVRegs)
        {
            MirRegister *vreg = func->getRegisterInfo() ? func->getRegisterInfo()->getRegister(spillRef.getId()) : nullptr;
            if (!vreg)
            {
                vreg = ctx->getRegisterById(spillRef.getId());
            }

            if (isSoundRematerializable(spillRef, vreg))
            {
                rematSpilled.insert(spillRef);
            }
            else if (vreg)
            {
                const uint32_t vIdx = regToIdx[spillRef];
                const LiveInterval &iv = intervals[vIdx];
                MirType *ty = vreg->getMirType();
                const uint64_t bytes = ty ? (ty->getTotalSizeInBits() + 7) / 8 : 8;
                const uint64_t align = ty ? (ty->getMaxAlignmentInBits() + 7) / 8 : 8;
                spillItems.push_back({ spillRef, vreg, iv.start, iv.end, (bytes << 32) | align });
            }
        }
        std::sort(spillItems.begin(),
                  spillItems.end(),
                  [](const SpilledItem &a, const SpilledItem &b)
                  { return a.start != b.start ? a.start < b.start : a.end < b.end; });

        struct ActiveSlot
        {
            uint32_t end;
            uint64_t slotKey;
            StackFrameObject *slot;
        };
        std::pmr::vector<ActiveSlot> activeSlots(&scratch);
        std::pmr::unordered_map<uint64_t, std::pmr::vector<StackFrameObject *>> freeSlotsByKey(&scratch);

        for (const auto &item : spillItems)
        {
            for (size_t i = 0; i < activeSlots.size();)
            {
                if (activeSlots[i].end < item.start)
                {
                    freeSlotsByKey[activeSlots[i].slotKey].push_back(activeSlots[i].slot);
                    activeSlots[i] = activeSlots.back();
                    activeSlots.pop_back();
                }
                else
                {
                    ++i;
                }
            }

            StackFrameObject *slotPtr = nullptr;
            auto freeIt = freeSlotsByKey.find(item.slotKey);
            if (freeIt != freeSlotsByKey.end() && !freeIt->second.empty())
            {
                slotPtr = freeIt->second.back();
                freeIt->second.pop_back();
            }
            else
            {
                slotPtr = stackFrame->createStackSpill(item.vreg->getMirType());
            }

            spilledVRegs[item.ref] = slotPtr;
            activeSlots.push_back({ item.end, item.slotKey, slotPtr });
            analysisData->m_vregToLocation[item.ref.getId()] = {
                .isSpill = true,
                .physRegId = 0,
                .isFpr = false,
                .spillSlotId = slotPtr->m_id
            };
        }

        struct ActivePhysRange
        {
            uint32_t start;
            uint32_t end;
            MirRegisterBank *bank;
            size_t physId;
        };

        std::vector<ActivePhysRange> sortedAllocRanges;
        sortedAllocRanges.reserve(allocatedVRegs.size());
        for (const auto &[vreg, physRef] : allocatedVRegs)
        {
            const uint32_t vIdx = regToIdx[vreg];
            const LiveInterval &iv = intervals[vIdx];
            sortedAllocRanges.push_back({ iv.start,
                                          iv.end,
                                          physRef.getClass() ? physRef.getClass()->getBank() : nullptr,
                                          physRef.getId() });
        }
        std::sort(sortedAllocRanges.begin(),
                  sortedAllocRanges.end(),
                  [](const ActivePhysRange &a, const ActivePhysRange &b) { return a.start < b.start; });

        std::vector<ActivePhysRange> sortedFixedRanges;
        for (const auto &[bank, fixedList] : fixedPhysByBank)
        {
            for (const auto &fr : fixedList)
            {
                sortedFixedRanges.push_back({ fr.start, fr.end, bank, fr.physId });
            }
        }
        std::sort(sortedFixedRanges.begin(),
                  sortedFixedRanges.end(),
                  [](const ActivePhysRange &a, const ActivePhysRange &b) { return a.start < b.start; });

        std::vector<ActivePhysRange> activeAlloc;
        std::vector<ActivePhysRange> activeFixed;
        size_t allocCursor = 0;
        size_t fixedCursor = 0;

        // Reused per-instruction scratch containers (bitmask per bank, zero heap allocations per instruction).
        std::pmr::vector<std::pair<MirRegisterBank *, uint64_t>> busyPhysByBank(&scratch);
        busyPhysByBank.reserve(4);
        auto markBusy = [&](MirRegisterBank *bank, size_t physId)
        {
            if (physId >= 64)
                return;
            for (auto &[b, mask] : busyPhysByBank)
            {
                if (b == bank)
                {
                    mask |= (uint64_t{ 1 } << physId);
                    return;
                }
            }
            busyPhysByBank.emplace_back(bank, uint64_t{ 1 } << physId);
        };
        auto isBusy = [&](MirRegisterBank *bank, size_t physId) -> bool
        {
            if (physId >= 64)
                return false;
            for (const auto &[b, mask] : busyPhysByBank)
            {
                if (b == bank)
                    return (mask & (uint64_t{ 1 } << physId)) != 0;
            }
            return false;
        };

        uint32_t curInstPos = 0;
        for (MirBlock *block : blockList)
        {
            MirInstructionBuilder iBuilder(ctx, block, InsertionType::Append);
            for (auto it = block->begin(); it != block->end(); ++curInstPos)
            {
                auto nextIt = std::next(it);
                MirInstruction *inst = *it;

                // Advance sweep-line active intervals to curInstPos in amortized O(1)
                while (allocCursor < sortedAllocRanges.size() && sortedAllocRanges[allocCursor].start <= curInstPos)
                {
                    if (sortedAllocRanges[allocCursor].end >= curInstPos)
                        activeAlloc.push_back(sortedAllocRanges[allocCursor]);
                    ++allocCursor;
                }
                for (size_t i = 0; i < activeAlloc.size();)
                {
                    if (activeAlloc[i].end < curInstPos)
                    {
                        activeAlloc[i] = activeAlloc.back();
                        activeAlloc.pop_back();
                    }
                    else
                    {
                        ++i;
                    }
                }
                while (fixedCursor < sortedFixedRanges.size() && sortedFixedRanges[fixedCursor].start <= curInstPos)
                {
                    if (sortedFixedRanges[fixedCursor].end >= curInstPos)
                        activeFixed.push_back(sortedFixedRanges[fixedCursor]);
                    ++fixedCursor;
                }
                for (size_t i = 0; i < activeFixed.size();)
                {
                    if (activeFixed[i].end < curInstPos)
                    {
                        activeFixed[i] = activeFixed.back();
                        activeFixed.pop_back();
                    }
                    else
                    {
                        ++i;
                    }
                }

                inst->getDefinedRegisters(defs);
                if (defs.size() == 1 && defs[0].isVirtual() && rematSpilled.contains(defs[0]))
                {
                    auto defIt = definingInstMap.find(defs[0]);
                    if (defIt != definingInstMap.end() && defIt->second == inst)
                    {
                        inst->eraseFromOwner();
                        it = nextIt;
                        continue;
                    }
                }
                SourceReference *srcRef = inst->getSourceRef();
                auto &operands = inst->getOperands();

                // Fast path: skip instructions that reference no spilled virtual registers
                bool touchesSpilled = false;
                for (MirOperand *op : operands)
                {
                    if (!op)
                        continue;
                    if (op->isOfType<MirRegister>())
                    {
                        MirRegisterRef r = op->get<MirRegister>()->getRef();
                        if (r.isVirtual() && spilledVRegs.contains(r))
                        {
                            touchesSpilled = true;
                            break;
                        }
                    }
                    else if (op->isOfType<MirMemory>())
                    {
                        auto *mem = op->get<MirMemory>();
                        if (mem->getBase() && mem->getBase()->getRef().isVirtual() &&
                            spilledVRegs.contains(mem->getBase()->getRef()))
                        {
                            touchesSpilled = true;
                            break;
                        }
                        if (mem->getIndex() && mem->getIndex()->getRef().isVirtual() &&
                            spilledVRegs.contains(mem->getIndex()->getRef()))
                        {
                            touchesSpilled = true;
                            break;
                        }
                    }
                }
                if (!touchesSpilled)
                {
                    it = nextIt;
                    continue;
                }

                // Collect physical register IDs used by this instruction OR live across curInstPos.
                for (auto &[_, mask] : busyPhysByBank)
                    mask = 0;

                inst->getUsedRegisters(uses);
                for (const auto &u : uses)
                {
                    if (u.isPhysical())
                        markBusy(u.getClass() ? u.getClass()->getBank() : nullptr, u.getId());
                }
                for (const auto &d : defs)
                {
                    if (d.isPhysical())
                        markBusy(d.getClass() ? d.getClass()->getBank() : nullptr, d.getId());
                }
                for (const auto &ar : activeAlloc)
                {
                    markBusy(ar.bank, ar.physId);
                }
                for (const auto &fr : activeFixed)
                {
                    markBusy(fr.bank, fr.physId);
                }

                struct DeferredSpill
                {
                    MirRegister *scratchReg;
                    StackFrameObject *slot;
                };
                struct SpillTempState
                {
                    MirRegister *scratchReg{ nullptr };
                    bool reloaded{ false };
                    bool spilled{ false };
                };
                std::pmr::vector<DeferredSpill> postSpills(&scratch);
                std::pmr::vector<std::pair<MirRegisterRef, SpillTempState>> reloadedTemps(&scratch);
                bool spillFailed = false;

                auto pickScratchPhys = [&](MirRegister *origReg, bool isRead, bool isWrite) -> MirRegister *
                {
                    if (!origReg || !origReg->getRef().isVirtual())
                        return nullptr;
                    MirRegisterRef ref = origReg->getRef();
                    if (!spilledVRegs.contains(ref))
                        return nullptr;
                    if (!isRead && !isWrite)
                        return nullptr;

                    auto cached = std::find_if(reloadedTemps.begin(),
                                               reloadedTemps.end(),
                                               [&ref](const auto &kv) { return kv.first == ref; });
                    if (cached == reloadedTemps.end())
                    {
                        MirRegisterClass *cls = ref.getClass();
                        if (!cls)
                        {
                            spillFailed = true;
                            return nullptr;
                        }
                        MirRegisterBank *bank = cls->getBank();

                        MirRegisterDescriptor *chosenDesc = nullptr;
                        for (MirRegisterDescriptor *regDesc : getSortedClassRegs(cls))
                        {
                            MirRegisterRef cand = MirRegisterRef::preg(regDesc);
                            if (reservedRegs.contains(cand))
                                continue;
                            if (isBusy(bank, regDesc->m_id))
                                continue;
                            chosenDesc = regDesc;
                            markBusy(bank, regDesc->m_id);
                            break;
                        }
                        if (!chosenDesc)
                        {
                            ctx->getDiagCollector()->error("LinearScanStrategy",
                                                           "No scratch physical register available for spill reload");
                            spillFailed = true;
                            return nullptr;
                        }

                        if (cc)
                        {
                            const auto &calleeSaved = cc->getCalleeSavedRegs(cls);
                            for (const auto &csReg : calleeSaved)
                            {
                                if (csReg.getId() == chosenDesc->m_id)
                                {
                                    fBuilder.addPhysRegUse(func, csReg);
                                    break;
                                }
                            }
                        }

                        MirRegister *scratchReg = opBuilder.buildPhysReg(
                                origReg->getMirType(), chosenDesc->m_id, chosenDesc->m_name, cls, srcRef);
                        reloadedTemps.emplace_back(ref, SpillTempState{ scratchReg, false, false });
                        cached = std::prev(reloadedTemps.end());
                    }

                    SpillTempState &state = cached->second;
                    auto defIt = definingInstMap.find(ref);
                    MirInstruction *defInst = (defIt != definingInstMap.end()) ? defIt->second : nullptr;
                    bool remat = rematSpilled.contains(ref);
                    StackFrameObject *slot = spilledVRegs[ref];

                    if (isRead && !state.reloaded)
                    {
                        if (remat)
                        {
                            regAllocator->reMaterialize(raCtx, block, it, srcRef, state.scratchReg, defInst);
                        }
                        else if (slot)
                        {
                            regAllocator->emitReload(raCtx, block, it, srcRef, state.scratchReg, slot);
                        }
                        state.reloaded = true;
                    }
                    if (isWrite && !state.spilled)
                    {
                        if (!remat && slot)
                        {
                            postSpills.push_back({ state.scratchReg, slot });
                        }
                        state.spilled = true;
                    }
                    return state.scratchReg;
                };

                // Fast-path folding for register-to-register MOV instructions involving spilled vregs:
                // eliminates the redundant middle `mov r1, r2` (17B -> 14B or 0B when slots match).
                MirInstructionFlags instFlags = inst->getFlags();
                if (inst->getTargetDesc())
                {
                    instFlags = inst->getTargetDesc()->getTargetFlags();
                }
                const bool isMoveInst = bool(instFlags & MirInstructionFlags::IsMove) &&
                                        operands.size() == 2 &&
                                        operands[0] && operands[0]->isOfType<MirRegister>() &&
                                        operands[1] && operands[1]->isOfType<MirRegister>();
                if (isMoveInst)
                {
                    MirRegister *dstReg = operands[0]->get<MirRegister>();
                    MirRegister *srcReg = operands[1]->get<MirRegister>();
                    const bool dstSpilled = dstReg->getRef().isVirtual() && spilledVRegs.contains(dstReg->getRef());
                    const bool srcSpilled = srcReg->getRef().isVirtual() && spilledVRegs.contains(srcReg->getRef());
                    const bool dstRemat = dstSpilled && rematSpilled.contains(dstReg->getRef());
                    const bool srcRemat = srcSpilled && rematSpilled.contains(srcReg->getRef());
                    const size_t dstBits = dstReg->getMirType() ? dstReg->getMirType()->getTotalSizeInBits() : 0;
                    const size_t srcBits = srcReg->getMirType() ? srcReg->getMirType()->getTotalSizeInBits() : 0;
                    const bool sameClassWidth = (dstBits == srcBits) && (dstBits == 32 || dstBits == 64);

                    if (sameClassWidth && !dstRemat && !srcRemat)
                    {
                        if (dstSpilled && srcSpilled)
                        {
                            StackFrameObject *dstSlot = spilledVRegs[dstReg->getRef()];
                            StackFrameObject *srcSlot = spilledVRegs[srcReg->getRef()];
                            if (dstSlot && srcSlot)
                            {
                                if (dstSlot == srcSlot)
                                {
                                    inst->eraseFromOwner();
                                    it = nextIt;
                                    continue;
                                }
                                // Single-scratch reload + store (no intermediate MOV reg, reg)
                                MirRegister *tmpReg = pickScratchPhys(srcReg, true, false);
                                if (!spillFailed && tmpReg)
                                {
                                    regAllocator->emitSpill(raCtx, block, it, srcRef, dstSlot, tmpReg);
                                    inst->eraseFromOwner();
                                    it = nextIt;
                                    continue;
                                }
                            }
                        }
                        else if (dstSpilled && !srcSpilled && srcReg->getRef().isPhysical())
                        {
                            StackFrameObject *dstSlot = spilledVRegs[dstReg->getRef()];
                            if (dstSlot && dstReg->getRegClass() && srcReg->getRegClass() &&
                                dstReg->getRegClass()->getBank() == srcReg->getRegClass()->getBank())
                            {
                                regAllocator->emitSpill(raCtx, block, it, srcRef, dstSlot, srcReg);
                                inst->eraseFromOwner();
                                it = nextIt;
                                continue;
                            }
                        }
                        else if (srcSpilled && !dstSpilled && dstReg->getRef().isPhysical())
                        {
                            StackFrameObject *srcSlot = spilledVRegs[srcReg->getRef()];
                            if (srcSlot && dstReg->getRegClass() && srcReg->getRegClass() &&
                                dstReg->getRegClass()->getBank() == srcReg->getRegClass()->getBank())
                            {
                                regAllocator->emitReload(raCtx, block, it, srcRef, dstReg, srcSlot);
                                inst->eraseFromOwner();
                                it = nextIt;
                                continue;
                            }
                        }
                    }
                }

                for (size_t i = 0; i < operands.size(); ++i)
                {
                    if (operands[i]->isOfType<MirRegister>())
                    {
                        MirRegister *regOp = operands[i]->get<MirRegister>();
                        MirOperandFlag flags = inst->getOperandFlag(i);
                        bool isRead = (flags & MirOperandFlag::Read);
                        bool isWrite = (flags & MirOperandFlag::Write);
                        if (MirRegister *scratchReg = pickScratchPhys(regOp, isRead, isWrite))
                        {
                            iBuilder.swapOperand(inst, scratchReg, i);
                        }
                    }
                    else if (auto *mem = operands[i]->get<MirMemory>())
                    {
                        if (mem->hasBaseReg())
                        {
                            if (MirRegister *scratchBase = pickScratchPhys(mem->getBase(), true, false))
                            {
                                mem->setBase(scratchBase);
                            }
                        }
                        if (mem->hasIndexReg())
                        {
                            if (MirRegister *scratchIdx = pickScratchPhys(mem->getIndex(), true, false))
                            {
                                mem->setIndex(scratchIdx);
                            }
                        }
                    }
                }

                for (const auto &spill : postSpills)
                {
                    regAllocator->emitSpill(raCtx, block, it, srcRef, spill.slot, spill.scratchReg);
                }
                if (spillFailed)
                {
                    return false;
                }
                it = nextIt;
            }
        }
    }

    regAllocator->eliminateRedundantCopies(raCtx);
    return true;
}
