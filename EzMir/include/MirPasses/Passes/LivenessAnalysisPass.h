#ifndef EZMIR_LIVENESS_ANALYSIS_H
#define EZMIR_LIVENESS_ANALYSIS_H

#include "EzMirCommon.h"
#include "MirPasses/IMirAnalysisPass.h"
#include "Operand/MirRegisterReference.h"
#include "HelperClasses/DenseBitSet.h"

/**
 * Compact bitset-backed liveness data for a single MIR function.
 * Cross-block registers occupy dense indices [0, m_numGlobalRegs); block-local-only
 * registers occupy [m_numGlobalRegs, m_regUniverse.size()).
 */
struct FunctionLivenessData
{
    MirId m_funcId{ MIRID_INVALID };                        ///< MIR identifier of the owning function.
    size_t m_numGlobalRegs{ 0 };                            ///< Number of cross-block registers in [0, m_numGlobalRegs).
    std::pmr::vector<MirRegisterRef> m_regUniverse;         ///< Dense index to MirRegisterRef mapping.
    std::pmr::unordered_map<MirRegisterRef, uint32_t> m_regToIdx;   ///< MirRegisterRef to dense bit index mapping.
    std::pmr::unordered_map<MirId, uint32_t> m_blockIdToIdx;        ///< Basic block ID to dense block index mapping.
    std::pmr::vector<DenseBitSet> m_defBits;                ///< Per-block defined register bitsets.
    std::pmr::vector<DenseBitSet> m_useBits;                ///< Per-block upward-exposed use bitsets.
    std::pmr::vector<DenseBitSet> m_liveInBits;             ///< Per-block live-in register bitsets.
    std::pmr::vector<DenseBitSet> m_liveOutBits;            ///< Per-block live-out register bitsets.

    /**
     * Constructs an empty FunctionLivenessData backed by the given arena.
     */
    explicit FunctionLivenessData(std::pmr::memory_resource *arena) :
        m_regUniverse(arena), m_regToIdx(arena), m_blockIdToIdx(arena), m_defBits(arena), m_useBits(arena),
        m_liveInBits(arena), m_liveOutBits(arena)
    {
    }
};

/**
 * Dataflow liveness analysis container tracking live-in, live-out, def, and use register sets per basic block.
 */
struct LivenessResult
{
    // Legacy per-block sets retained for backward compatibility with synthetic unit tests
    // and on-demand materialization via materializeLegacySets().
    std::pmr::unordered_map<MirId, std::pmr::unordered_set<MirRegisterRef>>
            m_liveIn; // Registers live on entry to each block.
    std::pmr::unordered_map<MirId, std::pmr::unordered_set<MirRegisterRef>>
            m_liveOut; // Registers live on exit from each block.
    std::pmr::unordered_map<MirId, std::pmr::unordered_set<MirRegisterRef>>
            m_def; // Registers defined within each block.
    std::pmr::unordered_map<MirId, std::pmr::unordered_set<MirRegisterRef>>
            m_use; // Registers used before being defined in each block.

    std::pmr::memory_resource *m_arena{ nullptr };                  ///< Arena used for allocating liveness containers.
    std::pmr::unordered_map<MirId, FunctionLivenessData> m_functionData; ///< Compact bitset liveness data per function.
    std::pmr::unordered_map<MirId, MirId> m_blockToFuncId;          ///< Maps basic block IDs to their owning function ID.

    /**
     * Allocates all per-block and per-function liveness containers from the given arena.
     */
    LivenessResult(std::pmr::memory_resource *arena) :
        m_liveIn(arena), m_liveOut(arena), m_def(arena), m_use(arena), m_arena(arena), m_functionData(arena),
        m_blockToFuncId(arena)
    {
    }

    /**
     * Returns the compact bitset liveness data for funcId, or nullptr if not present.
     */
    const FunctionLivenessData *getFunctionData(MirId funcId) const
    {
        auto it = m_functionData.find(funcId);
        return it != m_functionData.end() ? &it->second : nullptr;
    }

    /**
     * Returns the compact bitset liveness data owning blockId, or nullptr if not present.
     */
    const FunctionLivenessData *getFunctionDataForBlock(MirId blockId) const
    {
        auto bIt = m_blockToFuncId.find(blockId);
        if (bIt == m_blockToFuncId.end())
            return nullptr;
        return getFunctionData(bIt->second);
    }

    /**
     * Invokes fn(MirRegisterRef) for each register live on entry to blockId.
     */
    template <typename Fn>
    void forEachLiveIn(MirId blockId, Fn &&fn) const
    {
        if (const FunctionLivenessData *fnData = getFunctionDataForBlock(blockId))
        {
            auto it = fnData->m_blockIdToIdx.find(blockId);
            if (it != fnData->m_blockIdToIdx.end())
            {
                fnData->m_liveInBits[it->second].forEachSetBit(
                        [&](size_t bit) { fn(fnData->m_regUniverse[bit]); });
                return;
            }
        }
        auto it = m_liveIn.find(blockId);
        if (it != m_liveIn.end())
        {
            for (const auto &reg : it->second)
                fn(reg);
        }
    }

    /**
     * Invokes fn(MirRegisterRef) for each register live on exit from blockId.
     */
    template <typename Fn>
    void forEachLiveOut(MirId blockId, Fn &&fn) const
    {
        if (const FunctionLivenessData *fnData = getFunctionDataForBlock(blockId))
        {
            auto it = fnData->m_blockIdToIdx.find(blockId);
            if (it != fnData->m_blockIdToIdx.end())
            {
                fnData->m_liveOutBits[it->second].forEachSetBit(
                        [&](size_t bit) { fn(fnData->m_regUniverse[bit]); });
                return;
            }
        }
        auto it = m_liveOut.find(blockId);
        if (it != m_liveOut.end())
        {
            for (const auto &reg : it->second)
                fn(reg);
        }
    }

    /**
     * Invokes fn(MirRegisterRef) for each register defined within blockId.
     */
    template <typename Fn>
    void forEachDef(MirId blockId, Fn &&fn) const
    {
        if (const FunctionLivenessData *fnData = getFunctionDataForBlock(blockId))
        {
            auto it = fnData->m_blockIdToIdx.find(blockId);
            if (it != fnData->m_blockIdToIdx.end())
            {
                fnData->m_defBits[it->second].forEachSetBit(
                        [&](size_t bit) { fn(fnData->m_regUniverse[bit]); });
                return;
            }
        }
        auto it = m_def.find(blockId);
        if (it != m_def.end())
        {
            for (const auto &reg : it->second)
                fn(reg);
        }
    }

    /**
     * Invokes fn(MirRegisterRef) for each register used before definition in blockId.
     */
    template <typename Fn>
    void forEachUse(MirId blockId, Fn &&fn) const
    {
        if (const FunctionLivenessData *fnData = getFunctionDataForBlock(blockId))
        {
            auto it = fnData->m_blockIdToIdx.find(blockId);
            if (it != fnData->m_blockIdToIdx.end())
            {
                fnData->m_useBits[it->second].forEachSetBit(
                        [&](size_t bit) { fn(fnData->m_regUniverse[bit]); });
                return;
            }
        }
        auto it = m_use.find(blockId);
        if (it != m_use.end())
        {
            for (const auto &reg : it->second)
                fn(reg);
        }
    }

    /**
     * Returns true if reg is live on entry to blockId.
     */
    bool isLiveIn(MirId blockId, MirRegisterRef reg) const
    {
        if (const FunctionLivenessData *fnData = getFunctionDataForBlock(blockId))
        {
            auto bIt = fnData->m_blockIdToIdx.find(blockId);
            if (bIt != fnData->m_blockIdToIdx.end())
            {
                auto rIt = fnData->m_regToIdx.find(reg);
                if (rIt == fnData->m_regToIdx.end() || rIt->second >= fnData->m_numGlobalRegs)
                    return false;
                return fnData->m_liveInBits[bIt->second].test(rIt->second);
            }
        }
        auto it = m_liveIn.find(blockId);
        return it != m_liveIn.end() && it->second.contains(reg);
    }

    /**
     * Returns true if reg is live on exit from blockId.
     */
    bool isLiveOut(MirId blockId, MirRegisterRef reg) const
    {
        if (const FunctionLivenessData *fnData = getFunctionDataForBlock(blockId))
        {
            auto bIt = fnData->m_blockIdToIdx.find(blockId);
            if (bIt != fnData->m_blockIdToIdx.end())
            {
                auto rIt = fnData->m_regToIdx.find(reg);
                if (rIt == fnData->m_regToIdx.end() || rIt->second >= fnData->m_numGlobalRegs)
                    return false;
                return fnData->m_liveOutBits[bIt->second].test(rIt->second);
            }
        }
        auto it = m_liveOut.find(blockId);
        return it != m_liveOut.end() && it->second.contains(reg);
    }

    /**
     * Returns true if reg is defined within blockId.
     */
    bool isDef(MirId blockId, MirRegisterRef reg) const
    {
        if (const FunctionLivenessData *fnData = getFunctionDataForBlock(blockId))
        {
            auto bIt = fnData->m_blockIdToIdx.find(blockId);
            if (bIt != fnData->m_blockIdToIdx.end())
            {
                auto rIt = fnData->m_regToIdx.find(reg);
                if (rIt == fnData->m_regToIdx.end())
                    return false;
                return fnData->m_defBits[bIt->second].test(rIt->second);
            }
        }
        auto it = m_def.find(blockId);
        return it != m_def.end() && it->second.contains(reg);
    }

    /**
     * Returns true if reg is used before definition in blockId.
     */
    bool isUse(MirId blockId, MirRegisterRef reg) const
    {
        if (const FunctionLivenessData *fnData = getFunctionDataForBlock(blockId))
        {
            auto bIt = fnData->m_blockIdToIdx.find(blockId);
            if (bIt != fnData->m_blockIdToIdx.end())
            {
                auto rIt = fnData->m_regToIdx.find(reg);
                if (rIt == fnData->m_regToIdx.end())
                    return false;
                return fnData->m_useBits[bIt->second].test(rIt->second);
            }
        }
        auto it = m_use.find(blockId);
        return it != m_use.end() && it->second.contains(reg);
    }

    /**
     * Returns the number of registers live on entry to blockId.
     */
    size_t liveInCount(MirId blockId) const
    {
        if (const FunctionLivenessData *fnData = getFunctionDataForBlock(blockId))
        {
            auto bIt = fnData->m_blockIdToIdx.find(blockId);
            if (bIt != fnData->m_blockIdToIdx.end())
                return fnData->m_liveInBits[bIt->second].count();
        }
        auto it = m_liveIn.find(blockId);
        return it != m_liveIn.end() ? it->second.size() : 0;
    }

    /**
     * Returns the number of registers live on exit from blockId.
     */
    size_t liveOutCount(MirId blockId) const
    {
        if (const FunctionLivenessData *fnData = getFunctionDataForBlock(blockId))
        {
            auto bIt = fnData->m_blockIdToIdx.find(blockId);
            if (bIt != fnData->m_blockIdToIdx.end())
                return fnData->m_liveOutBits[bIt->second].count();
        }
        auto it = m_liveOut.find(blockId);
        return it != m_liveOut.end() ? it->second.size() : 0;
    }

    /**
     * Populates m_liveIn/m_liveOut/m_def/m_use on demand from m_functionData, clearing stale entries first.
     */
    void materializeLegacySets()
    {
        m_liveIn.clear();
        m_liveOut.clear();
        m_def.clear();
        m_use.clear();
        std::pmr::memory_resource *alloc = m_arena ? m_arena : std::pmr::get_default_resource();
        for (const auto &[funcId, fnData] : m_functionData)
        {
            for (const auto &[blockId, bIdx] : fnData.m_blockIdToIdx)
            {
                auto &defSet = m_def.try_emplace(blockId, std::pmr::unordered_set<MirRegisterRef>(alloc)).first->second;
                auto &useSet = m_use.try_emplace(blockId, std::pmr::unordered_set<MirRegisterRef>(alloc)).first->second;
                auto &inSet =
                        m_liveIn.try_emplace(blockId, std::pmr::unordered_set<MirRegisterRef>(alloc)).first->second;
                auto &outSet =
                        m_liveOut.try_emplace(blockId, std::pmr::unordered_set<MirRegisterRef>(alloc)).first->second;

                fnData.m_defBits[bIdx].forEachSetBit([&](size_t bit) { defSet.insert(fnData.m_regUniverse[bit]); });
                fnData.m_useBits[bIdx].forEachSetBit([&](size_t bit) { useSet.insert(fnData.m_regUniverse[bit]); });
                fnData.m_liveInBits[bIdx].forEachSetBit([&](size_t bit) { inSet.insert(fnData.m_regUniverse[bit]); });
                fnData.m_liveOutBits[bIdx].forEachSetBit([&](size_t bit) { outSet.insert(fnData.m_regUniverse[bit]); });
            }
        }
    }
};

/**
 * Backward dataflow analysis pass computing live register ranges across the CFG.
 * Determines variable live-in and live-out sets for register allocation and dead code elimination.
 */
class LivenessAnalysisPass : public IMirAnalysisPass
{
  public:
    ~LivenessAnalysisPass() override = default;

    /**
     * Constructs a liveness analysis pass with arena storage.
     */
    LivenessAnalysisPass(class MirBuilderContext *ctx);

    /**
     * Returns "LivenessAnalysisPass".
     */
    const char *getName() const override;

    /**
     * Returns the computed liveness analysis data (liveIn, liveOut, def, use sets).
     */
    LivenessResult *getResult();

    /**
     * Returns MirPassIterationPlace::Function.
     */
    MirPassIterationPlace getIterationPlace() const override;

    /**
     * Executes local and global backward dataflow analysis over the function.
     */
    MirPassResult run(IntrusiveLinkedList<class MirFunction>::const_iterator it,
                      class MirPassManager *passManager) override;

    /**
     * Recomputes liveness for a single function in-place using an already-valid CFG,
     * clearing any prior per-block liveness entries for that function first.
     */
    bool recomputeForFunction(class MirFunction *func, class CodeFlowResult *cfg);

    /**
     * Formats and prints def/use and live-in/live-out sets to diagnostics.
     */
    void printResult() override;

    /**
     * Clears internal liveness sets for reuse.
     */
    void reset() override;

  private:
    /**
     * Solves backward dataflow equations using sparse bitsets for cross-block registers:
     * LiveIn[B] = Use[B] U (LiveOut[B] - Def[B])
     * LiveOut[B] = U { LiveIn[S] for S in Successors(B) }
     */
    bool computeGlobalLiveness(class MirFunction *func, class CodeFlowResult *cfg);

  private:
    std::pmr::unsynchronized_pool_resource m_localPool; // Reclaimable pool preventing dead node leaks across resets.
    LivenessResult m_result;            // Accumulated liveness sets for every function, keyed by global block ID.
    class MirBuilderContext *m_ctx;     // Context whose functions are inspected.
    std::pmr::memory_resource *m_arena; // Arena backing the result containers.
};

#endif // EZMIR_LIVENESS_ANALYSIS_H
