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
    NoAlias,   ///< Locations are proven disjoint and never overlap in memory.
    MayAlias,  ///< Locations may overlap; conservative aliasing must be assumed.
    MustAlias  ///< Locations refer to the exact same base and known offset.
};

/**
 * Memory access behavior of an instruction with respect to a MemoryLocation.
 */
enum class ModRefInfo : uint8_t
{
    NoModRef, ///< Instruction neither reads nor writes the location.
    Ref,      ///< Instruction may read the location without modifying it.
    Mod,      ///< Instruction may modify the location without reading it.
    ModRef    ///< Instruction may both read and modify the location.
};

/**
 * Abstract memory location traced from an SSA address operand.
 */
struct MemoryLocation
{
    /**
     * Underlying allocation category of a traced memory base.
     */
    enum class BaseKind : uint8_t
    {
        Unknown,     ///< Unresolved pointer or dynamic address expression.
        StackObject, ///< Function-local stack slot (MirMemory / stack variable).
        GlobalVar,   ///< Module-level global variable or symbol.
        AllocaReg    ///< Virtual register holding an ALLOC/DALLOC result.
    };

    BaseKind m_kind{ BaseKind::Unknown }; ///< Category of the underlying memory object.
    MirId m_baseId{ MIRID_INVALID };      ///< Identifier of the base object (MirMemory, global, or register MirId).
    int64_t m_offset{ 0 };                ///< Constant byte offset from the base object when m_offsetKnown is true.
    bool m_offsetKnown{ false };          ///< True if the byte offset from the base object is statically known.
    uint64_t m_sizeBytes{ 0 };            ///< Access width in bytes (0 if unknown).

    /**
     * Compares two MemoryLocations for structural equality.
     * @param other MemoryLocation to compare against.
     * @return True if base kind, base ID, offset knowledge/value, and size match.
     */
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
    /**
     * Constructs an alias analysis pass bound to the compilation context.
     * @param ctx MIR builder context.
     */
    explicit MirAliasAnalysisPass(class MirBuilderContext *ctx);
    ~MirAliasAnalysisPass() override = default;

    /**
     * Returns "MirAliasAnalysisPass".
     */
    const char *getName() const override;

    /**
     * Returns MirPassIterationPlace::Function.
     */
    MirPassIterationPlace getIterationPlace() const override;

    /**
     * Computes escape sets for stack objects and allocas in the targeted function.
     * @param it Iterator to the function to analyze.
     * @param passManager Pass manager coordinating pass execution.
     * @return Pass execution status.
     */
    MirPassResult run(IntrusiveLinkedList<class MirFunction>::const_iterator it,
                      class MirPassManager *passManager) override;

    /**
     * Clears escaped object tracking across all functions.
     */
    void reset() override;

    /**
     * Prints alias/escape analysis summary diagnostics.
     */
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
