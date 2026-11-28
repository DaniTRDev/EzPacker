#ifndef EZMIR_MIR_ALIAS_ANALYSIS_PASS_H
#define EZMIR_MIR_ALIAS_ANALYSIS_PASS_H

#include "EzMirCommon.h"
#include "MirPasses/IMirAnalysisPass.h"
#include <unordered_set>

/**
 * Result of a pointer/memory aliasing query between two MemoryLocations.
 */
enum class AliasResult : uint8_t
{
    NoAlias,
    MayAlias,
    MustAlias
};

/**
 * Memory access behavior of an instruction with respect to a MemoryLocation.
 */
enum class ModRefInfo : uint8_t
{
    NoModRef,
    Ref,
    Mod,
    ModRef
};

/**
 * Abstract memory location traced from an SSA address operand.
 */
struct MemoryLocation
{
    enum class BaseKind : uint8_t
    {
        Unknown,
        StackObject,
        GlobalVar,
        AllocaReg
    };

    BaseKind m_kind{ BaseKind::Unknown };
    MirId m_baseId{ MIRID_INVALID };
    int64_t m_offset{ 0 };
    bool m_offsetKnown{ false };
    uint64_t m_sizeBytes{ 0 };

    [[nodiscard]] bool operator==(const MemoryLocation &other) const
    {
        return m_kind == other.m_kind && m_baseId == other.m_baseId && m_offset == other.m_offset &&
                m_offsetKnown == other.m_offsetKnown && m_sizeBytes == other.m_sizeBytes;
    }
};

/**
 * Per-function SSA alias analysis & escape analysis pass.
 *
 * Traces pointer/address operands through MirReference, MirMemory, MOV, MOV_ADDR, BITCAST, ALLOC,
 * and constant-offset ADD/SUB, and tracks escaped StackObject/AllocaReg bases across calls/stores/returns.
 */
class MirAliasAnalysisPass : public IMirAnalysisPass
{
  public:
    explicit MirAliasAnalysisPass(class MirBuilderContext *ctx);
    ~MirAliasAnalysisPass() override = default;

    const char *getName() const override;
    MirPassIterationPlace getIterationPlace() const override;
    MirPassResult run(IntrusiveLinkedList<class MirFunction>::const_iterator it,
                      class MirPassManager *passManager) override;
    void reset() override;
    void printResult() override;

    /**
     * Traces an address operand within func into a MemoryLocation with access size sizeBytes.
     */
    [[nodiscard]] MemoryLocation getLocation(const class MirFunction *func,
                                             const class MirOperand *addrOp,
                                             uint64_t sizeBytes = 0) const;

    /**
     * Queries whether two memory locations can alias within func.
     */
    [[nodiscard]] AliasResult alias(const class MirFunction *func,
                                    const MemoryLocation &a,
                                    const MemoryLocation &b) const;

    /**
     * Queries whether inst reads or modifies loc within func.
     */
    [[nodiscard]] ModRefInfo getModRefInfo(const class MirFunction *func,
                                           const class MirInstruction *inst,
                                           const MemoryLocation &loc) const;

    /**
     * Returns true if the given StackObject or AllocaReg base has escaped in func.
     */
    [[nodiscard]] bool isEscaped(MirId funcId, MemoryLocation::BaseKind kind, MirId baseId) const;

  private:
    MemoryLocation traceAddress(const class MirFunction *func,
                                const class MirOperand *op,
                                uint64_t sizeBytes,
                                int depth,
                                std::unordered_set<MirId> &visitedRegs) const;

    void markEscapedOperand(const class MirFunction *func, const class MirOperand *op);

    class MirBuilderContext *m_ctx;
    std::pmr::unsynchronized_pool_resource m_localPool;
    std::pmr::unordered_map<MirId, std::pmr::unordered_set<MirId>> m_escapedStackObjects;
    std::pmr::unordered_map<MirId, std::pmr::unordered_set<MirId>> m_escapedAllocaRegs;
};

#endif // EZMIR_MIR_ALIAS_ANALYSIS_PASS_H
