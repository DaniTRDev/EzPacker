#include "Block/MirBlock.h"
#include "Builder/MirBuilderContext.h"
#include "Diagnostics/DiagnosticCollector.h"
#include "Function/CallingConvDesc.h"
#include "Function/MirFunction.h"
#include "Function/MirFunctionBuilder.h"
#include "Function/MirFunctionStackFrame.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionBuilder.h"
#include "Instruction/MirTargetInstructionDesc.h"
#include "MirPasses/Passes/CodeFlowAnalysisPass.h"
#include "MirPasses/Passes/LivenessAnalysisPass.h"
#include "Operand/MirOperandBuilder.h"
#include "Operand/MirOperands.h"
#include "Operand/MirRegisterClass.h"
#include "Operand/MirRegisterBank.h"
#include "Printer/MirPrinter.h"
#include "RegisterAllocator/MirRegisterAllocator.h"
#include <bitset>
#include <cmath>

namespace
{
bool isSamePhysReg(const MirRegisterRef &a, const MirRegisterRef &b)
{
    if (!a.isPhysical() || !b.isPhysical())
        return false;
    if (a.getId() != b.getId())
        return false;
    if (!a.getClass() || !b.getClass())
        return true;
    return a.getClass()->getBank() == b.getClass()->getBank();
}
} // namespace

/**
 * Builds the interference graph from backward liveness: live-out sets seed the nodes, each
 * definition interferes with every simultaneously-live value, calls clobber caller-saved
 * registers, and the frame/stack pointers are reserved.
 */
bool MirRegisterAllocator::buildInterferenceGraph(LivenessResult *liveness, RegisterAllocatorCtx *ctx)
{
    MirFunction *func = ctx->m_targetFunction;
    CallingConvDesc *cc = func->getCallingConv();
    const auto analysisData = func->getAnalysisData();
    const auto &blockList = func->getBlocks();

    auto &s = *ctx->m_scratch;

    // Instruction stream drives spill costs, so invalidate any cost cache built for a previous state.
    s.m_spillCostsValid = false;

    // Reserve the frame and stack pointer registers first so dense node insertion tracks m_reservedDense.
    // Pre-scan for DALLOC before querying hasFramePointer(func) so rbp/s0 is always reserved
    // when dynamic stack allocations are present.
    for (MirBlock *block : blockList)
    {
        for (MirInstruction *inst : block->getInstructions())
        {
            if (isInstructionDAlloc(inst))
            {
                analysisData->m_hasDynamicAllocs = true;
                break;
            }
        }
        if (analysisData->m_hasDynamicAllocs)
        {
            break;
        }
    }

    if (cc)
    {
        auto reserveBankReg = [&](MirRegisterRef reg)
        {
            ctx->m_reservedRegs.insert(reg);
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
                                ctx->m_reservedRegs.insert(MirRegisterRef::preg(regDesc));
                            }
                        }
                    }
                }
            }
        };

        if (cc->hasFramePointer(func))
        {
            MirRegisterRef fpReg = cc->getFramePointerReg();
            if (fpReg.isPhysical())
            {
                reserveBankReg(fpReg);
            }
        }

        MirRegisterRef spReg = cc->getStackPointerReg();
        if (spReg.isPhysical())
        {
            reserveBankReg(spReg);
        }
    }

    collectTargetReservedRegs(ctx->m_targetDesc, ctx->m_reservedRegs);

    DenseBitSet live(ctx->m_scratchAlloc);
    std::pmr::vector<MirRegisterRef> defs(ctx->m_scratchAlloc);
    std::pmr::vector<MirRegisterRef> uses(ctx->m_scratchAlloc);

    const FunctionLivenessData *fnLiveness = liveness ? liveness->getFunctionData(func->getId()) : nullptr;
    std::pmr::vector<uint32_t> livenessIdxToRaNode(ctx->m_scratchAlloc);
    if (fnLiveness)
    {
        const size_t callerSavedCount = cc ? cc->getAllCallerSavedRegs().size() : 0;
        ctx->ensureNodeCapacity(fnLiveness->m_regUniverse.size() + callerSavedCount + 16);
        livenessIdxToRaNode.resize(fnLiveness->m_regUniverse.size(), RegisterAllocatorCtx::InvalidNode);
        for (size_t idx = 0; idx < fnLiveness->m_regUniverse.size(); ++idx)
        {
            livenessIdxToRaNode[idx] = addNode(fnLiveness->m_regUniverse[idx], ctx);
        }
    }

    for (MirBlock *block : blockList)
    {
        size_t blockId = block->getId();

        live.reset();
        live.resize(s.m_adjCapacity);
        if (fnLiveness)
        {
            auto bIt = fnLiveness->m_blockIdToIdx.find(blockId);
            if (bIt != fnLiveness->m_blockIdToIdx.end())
            {
                fnLiveness->m_liveOutBits[bIt->second].forEachSetBit(
                        [&](size_t livenessBit)
                        {
                            const uint32_t raId = livenessIdxToRaNode[livenessBit];
                            if (raId != RegisterAllocatorCtx::InvalidNode)
                                live.set(raId);
                        });
            }
        }
        else if (liveness)
        {
            liveness->forEachLiveOut(blockId,
                                     [&](const MirRegisterRef &regRef)
                                     {
                                         uint32_t id = addNode(regRef, ctx);
                                         live.resize(s.m_adjCapacity);
                                         live.set(id);
                                     });
        }

        const auto &instructions = block->getInstructions();
        for (auto it = instructions.rbegin(); it != instructions.rend(); ++it)
        {
            MirInstruction *inst = *it;
            inst->getDefinedRegisters(defs);
            inst->getUsedRegisters(uses);

            if (isInstructionDAlloc(inst))
            {
                analysisData->m_hasDynamicAllocs = true;
                if (cc)
                {
                    if (auto scratchId = getDAllocScratchRegId(); scratchId.has_value())
                    {
                        auto addScratchInterference = [&](const MirRegisterRef &scratchReg)
                        {
                            auto *scratchBank = scratchReg.getClass() ? scratchReg.getClass()->getBank() : nullptr;
                            uint32_t scratchNodeId = addNode(scratchReg, ctx);
                            live.forEachSetBit(
                                    [&](size_t liveBit)
                                    {
                                        uint32_t liveId = static_cast<uint32_t>(liveBit);
                                        if (scratchNodeId == liveId)
                                            return;
                                        const MirRegisterRef &liveRegRef = s.m_idToReg[liveId];
                                        auto *liveBank =
                                                liveRegRef.getClass() ? liveRegRef.getClass()->getBank() : nullptr;
                                        if (!scratchBank || !liveBank || scratchBank == liveBank)
                                        {
                                            ctx->addEdge(scratchNodeId, liveId);
                                        }
                                    });
                        };

                        for (const auto &csReg : cc->getAllCallerSavedRegs())
                        {
                            if (csReg.getId() != *scratchId)
                                continue;
                            if (auto *cls = csReg.getClass())
                            {
                                if (auto *bank = cls->getBank())
                                {
                                    for (const auto &[name, otherClass] : bank->getClasses())
                                    {
                                        for (const auto &[regName, regDesc] : otherClass->getRegs())
                                        {
                                            if (regDesc->m_id == *scratchId)
                                            {
                                                addScratchInterference(MirRegisterRef::preg(regDesc));
                                            }
                                        }
                                    }
                                    break;
                                }
                            }
                            addScratchInterference(csReg);
                        }
                    }
                }
            }

            bool isCall = (inst->getOpCode() == MirInstructionOpCode::CALL) ||
                          (inst->getTargetDesc() &&
                           (inst->getTargetDesc()->getTargetFlags() & MirInstructionFlags::IsCall));
            if (isCall)
            {
                analysisData->m_hasCalls = true;
                if (cc)
                {
                    const auto &callerSaved = cc->getAllCallerSavedRegs();
                    for (const auto &csReg : callerSaved)
                    {
                        auto *csBank = csReg.getClass() ? csReg.getClass()->getBank() : nullptr;
                        uint32_t csId = addNode(csReg, ctx);
                        live.forEachSetBit(
                                [&](size_t liveBit)
                                {
                                    uint32_t liveId = static_cast<uint32_t>(liveBit);
                                    if (csId == liveId)
                                        return;
                                    const MirRegisterRef &liveRegRef = s.m_idToReg[liveId];
                                    auto *liveBank =
                                            liveRegRef.getClass() ? liveRegRef.getClass()->getBank() : nullptr;
                                    if (!csBank || !liveBank || csBank == liveBank)
                                    {
                                        ctx->addEdge(csId, liveId);
                                    }
                                });
                    }
                }
                if (cc && !uses.empty())
                {
                    std::string_view ccName(cc->getName());
                    if (ccName == "SysV_AMD64" || ccName == "Win64")
                    {
                        const auto &callerSaved = cc->getAllCallerSavedRegs();
                        for (const MirRegisterRef &useRegRef : uses)
                        {
                            if (!useRegRef.isVirtual())
                            {
                                continue;
                            }
                            auto *useBank = useRegRef.getClass() ? useRegRef.getClass()->getBank() : nullptr;
                            uint32_t useId = addNode(useRegRef, ctx);
                            for (const auto &csReg : callerSaved)
                            {
                                const size_t hwId = csReg.getId();
                                // Exclude x86-64 ABI argument/return registers (rax=0, rcx=1, rdx=2, rsi=6, rdi=7, r8=8, r9=9)
                                // so indirect calls (CALL *%reg) and their spill reloads use r10/r11 or callee-saved regs.
                                if (hwId != 0 && hwId != 1 && hwId != 2 && hwId != 6 && hwId != 7 && hwId != 8 && hwId != 9)
                                {
                                    continue;
                                }
                                auto *csBank = csReg.getClass() ? csReg.getClass()->getBank() : nullptr;
                                if (!useBank || !csBank || useBank == csBank)
                                {
                                    uint32_t csId = addNode(csReg, ctx);
                                    if (csId != useId)
                                    {
                                        ctx->addEdge(csId, useId);
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // Add nodes and interference edges for DEFs
            for (const MirRegisterRef &defRegRef : defs)
            {
                auto *defBank = defRegRef.getClass() ? defRegRef.getClass()->getBank() : nullptr;
                uint32_t defId = addNode(defRegRef, ctx);
                live.forEachSetBit(
                        [&](size_t liveBit)
                        {
                            uint32_t liveId = static_cast<uint32_t>(liveBit);
                            if (defId == liveId)
                                return;
                            const MirRegisterRef &liveRegRef = s.m_idToReg[liveId];
                            auto *liveBank = liveRegRef.getClass() ? liveRegRef.getClass()->getBank() : nullptr;
                            if (!defBank || !liveBank || defBank == liveBank)
                            {
                                ctx->addEdge(defId, liveId);
                            }
                        });
            }

            // In 2-address architectures (like x86-64), instructions dst = src1 OP src2 copy src1
            // into dst before the operation. If dst shares a physical register with src2 (operand index >= 2),
            // materializing the move would destroy src2 before it can be read.
            if (defs.size() == 1 && inst->getOperandCount() >= 3)
            {
                const MirRegisterRef &defReg = defs[0];
                uint32_t defId = addNode(defReg, ctx);
                for (size_t i = 2; i < inst->getOperandCount(); ++i)
                {
                    if (inst->getOperand(i) && inst->getOperand(i)->isOfType<MirRegister>())
                    {
                        MirRegisterRef srcReg = inst->getOperand(i)->get<MirRegister>()->getRef();
                        uint32_t srcId = addNode(srcReg, ctx);
                        ctx->addEdge(defId, srcId);
                    }
                    else if (inst->getOperand(i) && inst->getOperand(i)->isOfType<MirMemory>())
                    {
                        MirMemory *mem = inst->getOperand(i)->get<MirMemory>();
                        if (mem->hasBaseReg() && mem->getBase())
                        {
                            uint32_t baseId = addNode(mem->getBase()->getRef(), ctx);
                            ctx->addEdge(defId, baseId);
                        }
                        if (mem->hasIndexReg() && mem->getIndex())
                        {
                            uint32_t idxId = addNode(mem->getIndex()->getRef(), ctx);
                            ctx->addEdge(defId, idxId);
                        }
                    }
                }
            }

            // Erase DEFs from live set
            for (const MirRegisterRef &defRegRef : defs)
            {
                uint32_t defId = ctx->findNode(defRegRef);
                if (defId != RegisterAllocatorCtx::InvalidNode)
                {
                    live.clearBit(defId);
                }
            }

            // Add USEs to live set
            for (const MirRegisterRef &useRegRef : uses)
            {
                uint32_t useId = addNode(useRegRef, ctx);
                live.resize(s.m_adjCapacity);
                live.set(useId);
            }

            if (isCall && cc)
            {
                std::string_view ccName(cc->getName());
                if (ccName == "Win64" || ccName == "SysV_AMD64")
                {
                    const auto &callerSaved = cc->getAllCallerSavedRegs();
                    for (const auto &csReg : callerSaved)
                    {
                        const size_t hwId = csReg.getId();
                        const bool isGpr = csReg.getClass() &&
                                           std::string_view(csReg.getClass()->getName()).starts_with("GPR");
                        bool isArgReg = false;
                        if (ccName == "Win64")
                        {
                            isArgReg = isGpr ? (hwId == 1 || hwId == 2 || hwId == 8 || hwId == 9)
                                             : (hwId <= 3);
                        }
                        else // SysV_AMD64
                        {
                            isArgReg = isGpr ? (hwId == 0 || hwId == 1 || hwId == 2 ||
                                                hwId == 6 || hwId == 7 || hwId == 8 || hwId == 9)
                                             : (hwId <= 7);
                        }
                        if (!isArgReg)
                        {
                            continue;
                        }
                        uint32_t argId = addNode(csReg, ctx);
                        live.resize(s.m_adjCapacity);
                        live.set(argId);
                    }
                }
            }
        }
    }

    return true;
}

/**
 * Conservatively coalesces copy-related and two-address virtual/physical registers
 * using Briggs and George heuristics. Returns true if any registers were coalesced.
 */
bool MirRegisterAllocator::coalesce(RegisterAllocatorCtx *ctx)
{
    MirFunction *func = ctx->m_targetFunction;
    if (!func)
    {
        return false;
    }

    auto &s = *ctx->m_scratch;

    struct CoalesceCandidate
    {
        uint32_t dstId;
        uint32_t srcId;
        size_t loopDepth{ 0 };
    };

    std::pmr::vector<CoalesceCandidate> candidates(ctx->m_scratchAlloc);
    std::pmr::vector<MirRegisterRef> defs(ctx->m_scratchAlloc);

    for (MirBlock *block : func->getBlocks())
    {
        const size_t loopDepth = ctx->m_cfg ? ctx->m_cfg->getLoopDepth(block->getId()) : 0;
        for (MirInstruction *inst : block->getInstructions())
        {
            bool isMove = (inst->getOpCode() == MirInstructionOpCode::MOV) ||
                          (inst->getTargetDesc() &&
                           (inst->getTargetDesc()->getTargetFlags() & MirInstructionFlags::IsMove));

            if (isMove && inst->getOperandCount() >= 2)
            {
                MirOperand *op0 = inst->getOperand(0);
                MirOperand *op1 = inst->getOperand(1);
                if (op0 && op1 && op0->isOfType<MirRegister>() && op1->isOfType<MirRegister>())
                {
                    uint32_t dstId = ctx->findNode(op0->get<MirRegister>()->getRef());
                    uint32_t srcId = ctx->findNode(op1->get<MirRegister>()->getRef());
                    if (dstId != RegisterAllocatorCtx::InvalidNode &&
                        srcId != RegisterAllocatorCtx::InvalidNode && dstId != srcId)
                    {
                        candidates.push_back({ dstId, srcId, loopDepth });
                    }
                }
            }
            else if (inst->getOperandCount() >= 3)
            {
                inst->getDefinedRegisters(defs);
                if (defs.size() == 1)
                {
                    MirOperand *op0 = inst->getOperand(0);
                    MirOperand *op1 = inst->getOperand(1);
                    if (op0 && op1 && op0->isOfType<MirRegister>() && op1->isOfType<MirRegister>())
                    {
                        MirRegisterRef defRef = defs[0];
                        MirRegisterRef op0Ref = op0->get<MirRegister>()->getRef();
                        MirRegisterRef op1Ref = op1->get<MirRegister>()->getRef();
                        if (defRef == op0Ref && op0Ref != op1Ref)
                        {
                            uint32_t op0Id = ctx->findNode(op0Ref);
                            uint32_t op1Id = ctx->findNode(op1Ref);
                            if (op0Id != RegisterAllocatorCtx::InvalidNode &&
                                op1Id != RegisterAllocatorCtx::InvalidNode)
                            {
                                candidates.push_back({ op0Id, op1Id, loopDepth });
                            }
                        }
                    }
                }
            }
        }
    }

    if (candidates.empty())
    {
        return false;
    }

    std::stable_sort(candidates.begin(),
                     candidates.end(),
                     [](const CoalesceCandidate &a, const CoalesceCandidate &b)
                     { return a.loopDepth > b.loopDepth; });

    // Ensure color limits are precomputed for all nodes before candidate scanning.
    for (uint32_t id = 0; id < s.m_idToReg.size(); ++id)
    {
        (void)ctx->getColorLimit(s.m_idToReg[id].getClass());
    }

    DenseBitSet combinedNeighbors(s.m_sparseGraph ? 0 : s.m_adjCapacity, ctx->m_scratchAlloc);
    std::pmr::vector<uint32_t> visitedStamp(s.m_sparseGraph ? s.m_idToReg.size() : 0, 0, ctx->m_scratchAlloc);
    uint32_t stamp = 0;
    std::pmr::vector<uint32_t> neighborsOfV(ctx->m_scratchAlloc);

    bool anyCoalesced = false;
    bool changed = true;

    while (changed)
    {
        changed = false;

        for (const auto &cand : candidates)
        {
            uint32_t u = ctx->getLeaderId(cand.dstId);
            uint32_t v = ctx->getLeaderId(cand.srcId);

            if (u == v)
            {
                continue;
            }

            // Ensure physical register is always 'u' if there is one
            if (s.m_idToReg[u].isVirtual() && s.m_idToReg[v].isPhysical())
            {
                std::swap(u, v);
            }

            const MirRegisterRef uRef = s.m_idToReg[u];
            const MirRegisterRef vRef = s.m_idToReg[v];

            // Cannot coalesce two distinct physical registers
            if (uRef.isPhysical() && vRef.isPhysical())
            {
                continue;
            }

            // Cannot coalesce reserved physical registers
            if (s.m_reservedDense.test(u) || s.m_reservedDense.test(v))
            {
                continue;
            }

            // Registers must belong to the same register class
            if (uRef.getClass() != vRef.getClass())
            {
                continue;
            }

            // If they interfere, they cannot be coalesced
            if (ctx->hasEdgeNodes(u, v))
            {
                continue;
            }

            if (uRef.isPhysical())
            {
                bool aliasesInterferingPhys = false;
                for (uint32_t t : s.m_adjList[v])
                {
                    if (isSamePhysReg(s.m_idToReg[t], uRef))
                    {
                        aliasesInterferingPhys = true;
                        break;
                    }
                }
                if (aliasesInterferingPhys)
                {
                    continue;
                }
            }

            bool canCoalesce = false;

            if (uRef.isPhysical())
            {
                // George's criterion: for each neighbor t of v,
                // either t already interferes with u, or t is a low-degree virtual node (deg(t) < K_t)
                bool satisfiesGeorge = true;
                for (uint32_t t : s.m_adjList[v])
                {
                    if (t == u || ctx->hasEdgeNodes(u, t))
                    {
                        continue;
                    }

                    if (s.m_idToReg[t].isVirtual())
                    {
                        const size_t degT = s.m_adjList[t].size();
                        const size_t Kt = s.m_classColorLimits[s.m_nodeClassIdx[t]];
                        if (degT < Kt)
                        {
                            continue;
                        }
                    }

                    satisfiesGeorge = false;
                    break;
                }

                canCoalesce = satisfiesGeorge;
            }
            else
            {
                // Both are virtual: Briggs' criterion
                // Number of combined neighbors with significant degree (>= K_t) must be < K_u
                const size_t Ku = s.m_classColorLimits[s.m_nodeClassIdx[u]];
                size_t significantDegreeCount = 0;

                if (!s.m_sparseGraph)
                {
                    combinedNeighbors.copyOr(s.m_adjBits[u], s.m_adjBits[v]);
                    combinedNeighbors.clearBit(u);
                    combinedNeighbors.clearBit(v);

                    combinedNeighbors.forEachSetBit(
                            [&](size_t bit)
                            {
                                const uint32_t t = static_cast<uint32_t>(bit);
                                if (s.m_idToReg[t].isPhysical())
                                {
                                    significantDegreeCount++;
                                }
                                else
                                {
                                    const size_t degT = s.m_adjList[t].size();
                                    const size_t Kt = s.m_classColorLimits[s.m_nodeClassIdx[t]];
                                    if (degT >= Kt)
                                    {
                                        significantDegreeCount++;
                                    }
                                }
                            });
                }
                else
                {
                    if (++stamp == 0)
                    {
                        std::fill(visitedStamp.begin(), visitedStamp.end(), 0);
                        stamp = 1;
                    }
                    if (visitedStamp.size() < s.m_idToReg.size())
                        visitedStamp.resize(s.m_idToReg.size(), 0);

                    auto countNeighbor = [&](uint32_t t)
                    {
                        if (t == u || t == v || visitedStamp[t] == stamp)
                            return;
                        visitedStamp[t] = stamp;
                        if (s.m_idToReg[t].isPhysical())
                        {
                            significantDegreeCount++;
                        }
                        else
                        {
                            const size_t degT = s.m_adjList[t].size();
                            const size_t Kt = s.m_classColorLimits[s.m_nodeClassIdx[t]];
                            if (degT >= Kt)
                            {
                                significantDegreeCount++;
                            }
                        }
                    };
                    for (uint32_t t : s.m_adjList[u])
                        countNeighbor(t);
                    for (uint32_t t : s.m_adjList[v])
                        countNeighbor(t);
                }

                canCoalesce = (significantDegreeCount < Ku);
            }

            if (canCoalesce)
            {
                // Coalesce v into u
                s.m_leader[v] = u;
                s.m_coalescedAway.set(v);

                if (uRef.isPhysical() && ctx->m_targetFunction)
                {
                    if (CallingConvDesc *cc = ctx->m_targetFunction->getCallingConv())
                    {
                        const auto &calleeSaved = cc->getCalleeSavedRegs(uRef.getClass());
                        for (auto &reg : calleeSaved)
                        {
                            if (isSamePhysReg(reg, uRef))
                            {
                                MirFunctionBuilder fBuilder(ctx->m_ctx);
                                fBuilder.addPhysRegUse(ctx->m_targetFunction, reg);
                                break;
                            }
                        }
                    }
                }

                if (s.m_unspillableDense.test(v))
                {
                    s.m_unspillableDense.set(u);
                    s.m_unspillableDense.clearBit(v);
                    ctx->m_unspillableRegs.insert(uRef);
                    ctx->m_unspillableRegs.erase(vRef);
                }

                // Symmetrically merge active interference edges of v into u
                neighborsOfV.assign(s.m_adjList[v].begin(), s.m_adjList[v].end());
                for (uint32_t w : neighborsOfV)
                {
                    ctx->removeEdge(v, w);
                    if (w != u)
                    {
                        ctx->addEdge(u, w);
                    }
                }

                anyCoalesced = true;
                changed = true;
            }
            else
            {
                // Add affinity bias so selectColors prefers the same physical register
                auto &affU = s.m_affinity[u];
                if (std::find(affU.begin(), affU.end(), v) == affU.end())
                {
                    affU.push_back(v);
                }

                auto &affV = s.m_affinity[v];
                if (std::find(affV.begin(), affV.end(), u) == affV.end())
                {
                    affV.push_back(u);
                }
            }
        }
    }

    return anyCoalesced;
}

/**
 * Chaitin-Briggs simplification: repeatedly remove low-degree virtual nodes onto the select
 * stack; when none remain, optimistically spill the node with the best cost/degree ratio.
 */
bool MirRegisterAllocator::simplify(RegisterAllocatorCtx *ctx)
{
    auto &s = *ctx->m_scratch;
    const uint32_t numNodes = static_cast<uint32_t>(s.m_idToReg.size());
    size_t totalVirtualNodes = 0;

    for (uint32_t id = 0; id < numNodes; ++id)
    {
        if (s.m_coalescedAway.test(id))
            continue;

        const MirRegisterRef &node = s.m_idToReg[id];
        if (node.isVirtual())
        {
            totalVirtualNodes++;
            MirRegisterClass *cls = node.getClass();
            if (!cls)
            {
                auto diag = ctx->m_ctx->getDiagCollector()->builder(Diag_Error, "MirRegisterAllocator");
                diag << "Virtual register has no assigned register class (Instruction selection rule missing "
                        "constraint)";
                diag.appendNote("{}", MirPrinter::printToString(node));
                return false;
            }
            (void)ctx->getColorLimit(cls);
        }
    }

    std::pmr::vector<uint32_t> lowDegreeQueue(ctx->m_scratchAlloc);
    lowDegreeQueue.reserve(totalVirtualNodes);

    std::pmr::vector<uint32_t> spillCandidates(ctx->m_scratchAlloc);
    spillCandidates.reserve(totalVirtualNodes);

    std::pmr::vector<double> rawCostCache(ctx->m_scratchAlloc);
    bool rawCostCachePopulated = false;

    for (uint32_t id = 0; id < numNodes; ++id)
    {
        if (s.m_coalescedAway.test(id))
            continue;

        const MirRegisterRef &node = s.m_idToReg[id];
        if (!node.isVirtual())
            continue;

        const size_t K = s.m_classColorLimits[s.m_nodeClassIdx[id]];
        if (s.m_degree[id] < K)
        {
            lowDegreeQueue.push_back(id);
        }

        if (!s.m_unspillableDense.test(id))
        {
            spillCandidates.push_back(id);
        }
    }

    while (s.m_selectStack.size() < totalVirtualNodes)
    {
        uint32_t candidate = RegisterAllocatorCtx::InvalidNode;

        // 1. Pop low-degree candidate
        while (!lowDegreeQueue.empty())
        {
            uint32_t nodeId = lowDegreeQueue.back();
            lowDegreeQueue.pop_back();

            if (!s.m_removed.test(nodeId))
            {
                candidate = nodeId;
                break;
            }
        }

        // 2. Chaitin optimistic spill candidate selection (lazily compute spill costs only when needed)
        if (candidate == RegisterAllocatorCtx::InvalidNode)
        {
            if (!rawCostCachePopulated && !spillCandidates.empty())
            {
                rawCostCachePopulated = true;
                rawCostCache.assign(numNodes, 0.0);
                for (uint32_t nodeId : spillCandidates)
                {
                    if (!s.m_removed.test(nodeId))
                    {
                        rawCostCache[nodeId] = calculateSpillCost(s.m_idToReg[nodeId], ctx);
                    }
                }
            }

            double minCostRatio = std::numeric_limits<double>::max();
            size_t bestIdx = std::numeric_limits<size_t>::max();

            for (size_t i = 0; i < spillCandidates.size();)
            {
                const uint32_t nodeId = spillCandidates[i];
                if (s.m_removed.test(nodeId))
                {
                    spillCandidates[i] = spillCandidates.back();
                    spillCandidates.pop_back();
                    continue;
                }

                double deg = static_cast<double>(s.m_degree[nodeId]);
                double costRatio = rawCostCache[nodeId] / std::max(1.0, deg);

                if (costRatio < minCostRatio)
                {
                    minCostRatio = costRatio;
                    bestIdx = i;
                }
                ++i;
            }

            if (bestIdx < spillCandidates.size())
            {
                candidate = spillCandidates[bestIdx];
                spillCandidates[bestIdx] = spillCandidates.back();
                spillCandidates.pop_back();
            }
        }

        // 3. Fallback for unspillable constraints
        if (candidate == RegisterAllocatorCtx::InvalidNode)
        {
            for (uint32_t id = 0; id < numNodes; ++id)
            {
                if (!s.m_coalescedAway.test(id) && s.m_idToReg[id].isVirtual() && !s.m_removed.test(id))
                {
                    candidate = id;
                    break;
                }
            }
        }

        if (candidate == RegisterAllocatorCtx::InvalidNode)
        {
            break;
        }

        s.m_removed.set(candidate);
        s.m_selectStack.push_back(candidate);

        // Update active degree of neighbors and push newly simplified neighbors
        for (uint32_t neighbor : s.m_adjList[candidate])
        {
            if (!s.m_coalescedAway.test(neighbor) && s.m_idToReg[neighbor].isVirtual() &&
                !s.m_removed.test(neighbor))
            {
                if (s.m_degree[neighbor] > 0 && s.m_degree[neighbor] != RegisterAllocatorCtx::InfiniteDegree)
                {
                    uint32_t oldDeg = s.m_degree[neighbor];
                    s.m_degree[neighbor]--;

                    const size_t K = s.m_classColorLimits[s.m_nodeClassIdx[neighbor]];
                    if (oldDeg == K && s.m_degree[neighbor] < K)
                    {
                        lowDegreeQueue.push_back(neighbor);
                    }
                }
            }
        }
    }

    return true;
}

/**
 * Pops nodes off the select stack and assigns the first free physical color not taken by an
 * interfering neighbor; nodes with no color are recorded as spills. Returns true on success.
 */
bool MirRegisterAllocator::selectColors(RegisterAllocatorCtx *ctx)
{
    auto &s = *ctx->m_scratch;
    MirFunctionBuilder fBuilder(ctx->m_ctx);
    std::pmr::unordered_set<MirRegisterRef> spilledNodes(ctx->m_scratchAlloc);

    auto isSameBank = [](MirRegisterClass *c1, MirRegisterClass *c2)
    {
        if (!c1 || !c2)
            return true;
        return c1->getBank() == c2->getBank();
    };

    std::pmr::unordered_map<MirRegisterClass *, std::pmr::vector<MirRegisterDescriptor *>> sortedClassRegsCache(
            ctx->m_scratchAlloc);
    auto getSortedClassRegs = [&](MirRegisterClass *cls) -> const std::pmr::vector<MirRegisterDescriptor *> &
    {
        auto it = sortedClassRegsCache.find(cls);
        if (it != sortedClassRegsCache.end())
            return it->second;

        auto [insIt, _] = sortedClassRegsCache.emplace(cls, std::pmr::vector<MirRegisterDescriptor *>(ctx->m_scratchAlloc));
        auto &vec = insIt->second;
        vec.reserve(cls->getRegs().size());
        for (const auto &[name, regDesc] : cls->getRegs())
        {
            vec.push_back(regDesc);
        }
        std::sort(vec.begin(),
                  vec.end(),
                  [](const MirRegisterDescriptor *a, const MirRegisterDescriptor *b) { return a->m_id < b->m_id; });
        return vec;
    };

    std::pmr::unordered_map<MirRegisterBank *, std::bitset<64>> callerSavedByBank(ctx->m_scratchAlloc);
    if (CallingConvDesc *cc = ctx->m_targetFunction ? ctx->m_targetFunction->getCallingConv() : nullptr)
    {
        for (const auto &csReg : cc->getAllCallerSavedRegs())
        {
            MirRegisterBank *bank = csReg.getClass() ? csReg.getClass()->getBank() : nullptr;
            if (csReg.getId() < 64)
            {
                callerSavedByBank[bank].set(csReg.getId());
            }
        }
    }
    auto isCallerSaved = [&](const MirRegisterRef &reg) -> bool
    {
        MirRegisterBank *bank = reg.getClass() ? reg.getClass()->getBank() : nullptr;
        auto it = callerSavedByBank.find(bank);
        return it != callerSavedByBank.end() && reg.getId() < 64 && it->second.test(reg.getId());
    };

    while (!s.m_selectStack.empty())
    {
        uint32_t nodeId = s.m_selectStack.back();
        s.m_selectStack.pop_back();
        const MirRegisterRef node = s.m_idToReg[nodeId];

        // Color ids are physical register indices within a class (16 on x86-64), so a per-node
        // bitmask replaces a heap-backed set and its hashing.
        std::bitset<64> usedColors;
        const auto markUsed = [&usedColors](size_t colorId)
        {
            if (colorId < usedColors.size())
                usedColors.set(colorId);
        };
        const auto isUsed = [&usedColors](size_t colorId)
        { return colorId < usedColors.size() && usedColors.test(colorId); };

        const auto &availableColors = node.getClass()->getRegs();

        // 1. Lock reserved registers
        for (const auto &[name, regDesc] : availableColors)
        {
            MirRegisterRef ref = MirRegisterRef::preg(regDesc);
            if (ctx->m_reservedRegs.contains(ref))
            {
                markUsed(ref.getId());
            }
        }

        // 2. Lock colors taken by interfering neighbors in the same register bank.
        // GPR and FPR families only compete within their own bank.
        for (uint32_t neighborId : s.m_adjList[nodeId])
        {
            if (s.m_removed.test(neighborId))
                continue;

            const MirRegisterRef &neighbor = s.m_idToReg[neighborId];
            if (neighbor.isPhysical())
            {
                if (isSameBank(neighbor.getClass(), node.getClass()))
                {
                    markUsed(neighbor.getId());
                }
            }
            else
            {
                auto it = ctx->m_allocatedRegs.find(neighbor);
                if (it != ctx->m_allocatedRegs.end())
                {
                    if (isSameBank(it->second.getClass(), node.getClass()))
                    {
                        markUsed(it->second.getId());
                    }
                }
            }
        }

        // 3. Search for available color
        std::optional<MirRegisterRef> assignedPhysReg;

        // Affinity-biased selection: prefer colors of coalescing/affinity partners
        if (nodeId < s.m_affinity.size())
        {
            for (uint32_t partnerId : s.m_affinity[nodeId])
            {
                uint32_t leaderId = ctx->getLeaderId(partnerId);
                const MirRegisterRef &leaderPartner = s.m_idToReg[leaderId];
                MirRegisterRef prefColor;
                if (leaderPartner.isPhysical())
                {
                    prefColor = leaderPartner;
                }
                else
                {
                    auto it = ctx->m_allocatedRegs.find(leaderPartner);
                    if (it != ctx->m_allocatedRegs.end())
                    {
                        prefColor = it->second;
                    }
                }

                if (prefColor.isPhysical() && prefColor.getClass() == node.getClass() && !isUsed(prefColor.getId()))
                {
                    assignedPhysReg = prefColor;
                    break;
                }
            }
        }

        if (!assignedPhysReg.has_value())
        {
            const auto &sortedRegs = getSortedClassRegs(node.getClass());
            for (MirRegisterDescriptor *regDesc : sortedRegs)
            {
                MirRegisterRef ref = MirRegisterRef::preg(regDesc);
                if (!isUsed(ref.getId()) && isCallerSaved(ref))
                {
                    assignedPhysReg = ref;
                    break;
                }
            }
            if (!assignedPhysReg.has_value())
            {
                for (MirRegisterDescriptor *regDesc : sortedRegs)
                {
                    MirRegisterRef ref = MirRegisterRef::preg(regDesc);
                    if (!isUsed(ref.getId()))
                    {
                        assignedPhysReg = ref;
                        break;
                    }
                }
            }
        }

        if (assignedPhysReg.has_value())
        {
            const auto &physRef = assignedPhysReg.value();

            if (CallingConvDesc *cc = ctx->m_targetFunction ? ctx->m_targetFunction->getCallingConv() : nullptr)
            {
                const auto &calleeSaved = cc->getCalleeSavedRegs(node.getClass());
                for (auto &reg : calleeSaved)
                {
                    if (isSamePhysReg(reg, physRef))
                    {
                        fBuilder.addPhysRegUse(ctx->m_targetFunction, reg);
                        break;
                    }
                }
            }

            ctx->m_allocatedRegs[node] = physRef;
            s.m_removed.clearBit(nodeId);
        }
        else
        {
            if (s.m_unspillableDense.test(nodeId) || ctx->m_unspillableRegs.contains(node))
            {
                auto log = ctx->m_ctx->getDiagCollector()->builder(Diag_Error, "MirRegisterAllocator");
                log << "Unspillable temporary register ran out of colors during select!";
                log.appendNote("Register: {}", MirPrinter::printToString(node));
                return false;
            }

            spilledNodes.insert(node);
        }
    }

    if (!spilledNodes.empty())
    {
        rewriteSpilledRegisters(spilledNodes, ctx);
        return false;
    }

    return true;
}

/**
 * Recomputes each node's degree and pins physical registers to infinite degree so they are
 * never simplified away.
 */
void MirRegisterAllocator::evaluateInterferenceGraphDegree(RegisterAllocatorCtx *ctx)
{
    auto &s = *ctx->m_scratch;
    const uint32_t numNodes = static_cast<uint32_t>(s.m_idToReg.size());
    for (uint32_t id = 0; id < numNodes; ++id)
    {
        if (s.m_coalescedAway.test(id))
            continue;

        const MirRegisterRef &node = s.m_idToReg[id];
        if (node.isPhysical())
        {
            s.m_degree[id] = RegisterAllocatorCtx::InfiniteDegree;
            ctx->m_allocatedRegs[node] = node;
            s.m_removed.clearBit(id);
        }
        else
        {
            s.m_degree[id] = static_cast<uint32_t>(s.m_adjList[id].size());
        }
    }
}

/**
 * Replaces every virtual register operand in the function with its assigned physical register.
 */
void MirRegisterAllocator::rewriteColors(RegisterAllocatorCtx *ctx)
{
    MirFunction *func = ctx->m_targetFunction;
    for (MirBlock *block : func->getBlocks())
    {
        for (MirInstruction *inst : block->getInstructions())
        {
            auto &operands = inst->getOperands();

            for (size_t i = 0; i < operands.size(); ++i)
            {
                auto rewriteReg = [&](MirRegister *reg)
                {
                    if (!reg)
                    {
                        return;
                    }
                    MirRegisterRef regRef = reg->getRef();
                    if (regRef.isVirtual())
                    {
                        MirRegisterRef leader = ctx->getCoalescedLeader(regRef);
                        MirRegisterRef physRef;
                        if (leader.isPhysical())
                        {
                            physRef = leader;
                        }
                        else
                        {
                            auto it = ctx->m_allocatedRegs.find(leader);
                            if (it != ctx->m_allocatedRegs.end())
                            {
                                physRef = it->second;
                            }
                        }
                        if (physRef.isPhysical())
                        {
                            bool isFpr = false;
                            if (physRef.getClass() && physRef.getClass()->getBank())
                            {
                                std::string_view bankName = physRef.getClass()->getBank()->getName();
                                isFpr = (bankName.find("FPR") != std::string_view::npos);
                            }
                            func->getAnalysisData()->m_vregToLocation[regRef.getId()] = {
                                .isSpill = false,
                                .physRegId = static_cast<uint32_t>(physRef.getId()),
                                .isFpr = isFpr,
                                .spillSlotId = 0
                            };
                            reg->setRef(physRef);
                        }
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

    eliminateRedundantCopies(ctx);
}

/**
 * Erases redundant identity copy instructions (MOV r, r) produced by register coalescing and allocation.
 */
void MirRegisterAllocator::eliminateRedundantCopies(RegisterAllocatorCtx *ctx)
{
    MirFunction *func = ctx->m_targetFunction;

    for (MirBlock *block : func->getBlocks())
    {
        auto &instructions = block->getInstructions();
        for (auto it = instructions.begin(); it != instructions.end();)
        {
            MirInstruction *inst = *it;
            ++it;

            bool isMove = (inst->getOpCode() == MirInstructionOpCode::MOV) ||
                          (inst->getTargetDesc() &&
                           (inst->getTargetDesc()->getTargetFlags() & MirInstructionFlags::IsMove));
            if (!isMove)
            {
                continue;
            }

            if (inst->getOperandCount() < 2)
            {
                continue;
            }

            MirOperand *op0 = inst->getOperand(0);
            MirOperand *op1 = inst->getOperand(1);
            if (!op0 || !op1 || !op0->isOfType<MirRegister>() || !op1->isOfType<MirRegister>())
            {
                continue;
            }

            MirRegisterRef dst = op0->get<MirRegister>()->getRef();
            MirRegisterRef src = op1->get<MirRegister>()->getRef();

            if (dst == src)
            {
                MirInstructionBuilder(ctx->m_ctx, inst, InsertionType::InsertBefore).erase(inst);
            }
        }
    }
}

/**
 * Estimates how expensive it is to spill node by summing its definitions and uses.
 *
 * The per-register cost table is computed once per interference-graph build and reused across
 * simplification steps, so repeated candidate evaluations are O(1). Weights are flat (1) until
 * loop-depth analysis is available.
 */
double MirRegisterAllocator::calculateSpillCost(MirRegisterRef node, RegisterAllocatorCtx *ctx)
{
    auto &s = *ctx->m_scratch;
    if (!s.m_spillCostsValid)
    {
        s.m_spillCostsValid = true;
        s.m_spillCosts.clear();

        MirFunction *func = ctx->m_targetFunction;
        std::pmr::vector<MirRegisterRef> defs(ctx->m_scratchAlloc);
        std::pmr::vector<MirRegisterRef> uses(ctx->m_scratchAlloc);
        std::pmr::unordered_map<MirRegisterRef, size_t> defCount(ctx->m_scratchAlloc);
        std::pmr::unordered_map<MirRegisterRef, MirInstruction *> definingInstMap(ctx->m_scratchAlloc);

        for (MirBlock *block : func->getBlocks())
        {
            const size_t depth = ctx->m_cfg ? ctx->m_cfg->getLoopDepth(block->getId()) : 0;
            const double weight = std::pow(10.0, static_cast<double>(std::min<size_t>(depth, 4)));

            for (MirInstruction *inst : block->getInstructions())
            {
                inst->getUsedRegisters(uses);
                for (const auto &use : uses)
                {
                    s.m_spillCosts[use] += weight;
                }

                inst->getDefinedRegisters(defs);
                for (const auto &def : defs)
                {
                    s.m_spillCosts[def] += weight;
                    if (def.isVirtual())
                    {
                        defCount[def]++;
                        definingInstMap[def] = inst;
                    }
                }
            }
        }

        // Discount spill cost by 0.5 for single-def rematerializable virtual registers whose
        // defining instruction reads zero virtual registers.
        for (const auto &[regRef, count] : defCount)
        {
            if (count != 1)
                continue;
            MirInstruction *defInst = definingInstMap[regRef];
            if (!defInst)
                continue;

            MirRegister *vreg = func->getRegisterInfo() ? func->getRegisterInfo()->getRegister(regRef.getId()) : nullptr;
            if (!vreg)
                vreg = ctx->m_ctx->getRegisterById(regRef.getId());
            if (!vreg || !isRematerializable(vreg, defInst))
                continue;

            defInst->getUsedRegisters(uses);
            bool readsVirtualReg = false;
            for (const auto &u : uses)
            {
                if (u.isVirtual())
                {
                    readsVirtualReg = true;
                    break;
                }
            }
            if (!readsVirtualReg)
            {
                s.m_spillCosts[regRef] *= 0.5;
            }
        }
    }

    auto it = s.m_spillCosts.find(node);
    return it != s.m_spillCosts.end() ? it->second : 0.0;
}

/**
 * Ensures the dense interference graph has a node for v and returns its dense node ID.
 */
uint32_t MirRegisterAllocator::addNode(const MirRegisterRef &v, RegisterAllocatorCtx *ctx)
{
    return ctx->getOrAddNode(v);
}

/**
 * Rewrites the function for spilled registers: rematerializes cheap definitions, otherwise
 * creates stack slots and inserts reloads before / spills after each affected instruction.
 * Spill slots persist in the context across iterations so repeated runs converge.
 */
void MirRegisterAllocator::rewriteSpilledRegisters(const std::pmr::unordered_set<MirRegisterRef> &spilledNodes,
                                                   RegisterAllocatorCtx *ctx)
{
    MirFunction *func = ctx->m_targetFunction;
    MirFunctionStackFrame *stackFrame = func->getStackFrame();
    MirOperandBuilder opBuilder(ctx->m_ctx);

    // 1. Map defining instructions and def counts for sound cross-block rematerialization checks
    std::pmr::unordered_map<MirRegisterRef, MirInstruction *> definingInstMap(ctx->m_scratchAlloc);
    std::pmr::unordered_map<MirRegisterRef, size_t> defCount(ctx->m_scratchAlloc);
    std::pmr::vector<MirRegisterRef> defs(ctx->m_scratchAlloc);
    std::pmr::vector<MirRegisterRef> uses(ctx->m_scratchAlloc);
    for (MirBlock *block : func->getBlocks())
    {
        for (MirInstruction *inst : block->getInstructions())
        {
            inst->getDefinedRegisters(defs);
            for (const auto &def : defs)
            {
                if (def.isVirtual())
                {
                    defCount[def]++;
                    definingInstMap[def] = inst;
                }
            }
        }
    }

    auto isSoundRematerializable = [&](const MirRegisterRef &regRef, MirRegister *vreg) -> bool
    {
        auto countIt = defCount.find(regRef);
        if (countIt == defCount.end() || countIt->second != 1)
            return false;

        auto defIt = definingInstMap.find(regRef);
        MirInstruction *defInst = (defIt != definingInstMap.end()) ? defIt->second : nullptr;
        if (!defInst || !isRematerializable(vreg, defInst))
            return false;

        defInst->getUsedRegisters(uses);
        for (const auto &u : uses)
        {
            if (u.isVirtual())
                return false;
        }
        return true;
    };

    // 2. Pre-allocate stack spill slots
    std::pmr::unordered_set<MirRegisterRef> rematSpilled(ctx->m_scratchAlloc);
    for (const MirRegisterRef &spillRef : spilledNodes)
    {
        if (ctx->m_unspillableRegs.contains(spillRef) || ctx->m_spilledRegs.contains(spillRef))
            continue;

        MirRegister *vreg = func->getRegisterInfo() ? func->getRegisterInfo()->getRegister(spillRef.getId()) : nullptr;
        if (!vreg)
        {
            vreg = ctx->m_ctx->getRegisterById(spillRef.getId());
        }

        if (isSoundRematerializable(spillRef, vreg))
        {
            rematSpilled.insert(spillRef);
        }
        else
        {
            StackFrameObject *spillSlot = stackFrame->createStackSpill(vreg->getMirType());
            ctx->m_spilledRegs[spillRef] = spillSlot;
            func->getAnalysisData()->m_vregToLocation[spillRef.getId()] = {
                .isSpill = true,
                .physRegId = 0,
                .isFpr = false,
                .spillSlotId = spillSlot->m_id
            };
        }
    }

    // 3. Rewrite instruction operands
    for (MirBlock *block : func->getBlocks())
    {
        MirInstructionBuilder iBuilder(ctx->m_ctx, block, InsertionType::Append);
        auto it = block->begin();
        while (it != block->end())
        {
            auto nextIt = std::next(it);
            MirInstruction *inst = *it;

            // Erase the single pure original defining instruction of a rematerializable spilled register
            // rather than rewriting it into a dead spill_tmp definition.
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

            // Writes must be spilled after the instruction executes, so they are queued here.
            struct DeferredSpill
            {
                MirRegister *tempReg;
                StackFrameObject *slot;
            };
            std::vector<DeferredSpill> postSpills;

            // Track rewritten registers for this instruction to prevent duplicate reload temporaries
            struct SpillTempState
            {
                MirRegister *tempReg{ nullptr };
                bool reloaded{ false };
                bool spilled{ false };
            };
            std::pmr::unordered_map<MirRegisterRef, SpillTempState> reloadedTemps(ctx->m_scratchAlloc);

            auto rewriteRegisterOp = [&](MirRegister *regOp, bool isRead, bool isWrite) -> MirRegister *
            {
                if (!regOp)
                    return nullptr;

                MirRegisterRef regRef = regOp->getRef();
                if (!spilledNodes.contains(regRef) || ctx->m_unspillableRegs.contains(regRef))
                    return nullptr;

                if (!isRead && !isWrite)
                    return nullptr;

                auto cached = reloadedTemps.find(regRef);
                if (cached == reloadedTemps.end())
                {
                    MirRegister *tempVReg =
                            opBuilder.buildVReg(regOp->getMirType(), "spill_tmp", srcRef, regRef.getClass());
                    ctx->m_unspillableRegs.insert(tempVReg->getRef());
                    cached = reloadedTemps.emplace(regRef, SpillTempState{ tempVReg, false, false }).first;
                }

                SpillTempState &state = cached->second;
                auto defIt = definingInstMap.find(regRef);
                MirInstruction *defInst = (defIt != definingInstMap.end()) ? defIt->second : nullptr;
                bool remat = rematSpilled.contains(regRef);
                StackFrameObject *slot = ctx->m_spilledRegs.contains(regRef) ? ctx->m_spilledRegs[regRef] : nullptr;

                if (isRead && !state.reloaded)
                {
                    if (remat)
                    {
                        auto log = ctx->m_ctx->getDiagCollector()->builder(Diag_Trace, "MirRegisterAllocator");
                        log << "Rematerializing register";
                        log.appendNote(srcRef, "Register: {}", MirPrinter::printToString(state.tempReg));

                        reMaterialize(ctx, block, it, srcRef, state.tempReg, defInst);
                    }
                    else if (slot)
                    {
                        emitReload(ctx, block, it, srcRef, state.tempReg, slot);
                    }
                    state.reloaded = true;
                }

                if (isWrite && !state.spilled && !remat && slot)
                {
                    postSpills.push_back({ state.tempReg, slot });
                    state.spilled = true;
                }

                return state.tempReg;
            };

            for (size_t i = 0; i < operands.size(); ++i)
            {
                if (operands[i]->isOfType<MirRegister>())
                {
                    MirRegister *regOp = operands[i]->get<MirRegister>();
                    MirOperandFlag flags = inst->getOperandFlag(i);
                    bool isRead = (flags & MirOperandFlag::Read);
                    bool isWrite = (flags & MirOperandFlag::Write);

                    MirRegister *tempVReg = rewriteRegisterOp(regOp, isRead, isWrite);
                    if (tempVReg)
                    {
                        iBuilder.swapOperand(inst, tempVReg, i);
                    }
                }
                else if (auto *mem = operands[i]->get<MirMemory>())
                {
                    if (mem->hasBaseReg())
                    {
                        MirRegister *tempBase = rewriteRegisterOp(mem->getBase(), true, false);
                        if (tempBase)
                        {
                            mem->setBase(tempBase);
                        }
                    }
                    if (mem->hasIndexReg())
                    {
                        MirRegister *tempIndex = rewriteRegisterOp(mem->getIndex(), true, false);
                        if (tempIndex)
                        {
                            mem->setIndex(tempIndex);
                        }
                    }
                }
            }

            for (const auto &spill : postSpills)
            {
                emitSpill(ctx, block, it, srcRef, spill.slot, spill.tempReg);
            }

            it = nextIt;
        }
    }
}