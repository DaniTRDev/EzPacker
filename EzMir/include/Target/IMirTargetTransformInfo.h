#ifndef EZMIR_TARGET_TRANSFORM_INFO_H
#define EZMIR_TARGET_TRANSFORM_INFO_H

#include "EzMirCommon.h"
#include "Instruction/MirInstructionSet.h"
#include "Type/MirTypeTable.h"
#include <cstddef>
#include <cstdint>

class MirType;

/**
 * Target-agnostic query interface supplying target data-layout, legality, immediate-encoding,
 * and cost-model facts to EzMir middle-end passes without coupling EzMir to EzTriple.
 *
 * Concrete targets wire this interface automatically from DSL-generated TargetDesc,
 * LegalizerInfo (.lad), and MirInstructionSelector (.isf) tables via TargetTransformInfoAdapter.
 */
class IMirTargetTransformInfo
{
  public:
    virtual ~IMirTargetTransformInfo() = default;

    // --- Data Layout & Trap Model ---

    /// Returns the target pointer width in bits (e.g. 64 for x86-64/RV64, 32 for ARM32).
    virtual size_t getPointerBitWidth() const = 0;

    /// Returns the MIR integer type used for memory operand displacements (e.g. i64 or i32).
    virtual MirType *getMemDisplacementType(MirTypeTable *typeTable) const = 0;

    /// Returns true if unaligned memory accesses may fault on this target (e.g. strict-align ARM32).
    virtual bool isStrictAlignment() const = 0;

    /// Returns true if integer division/remainder by zero (or INT_MIN / -1) can trap.
    virtual bool doesIntDivTrap() const = 0;

    // --- Operation & Immediate Legality (wired from LegalizerInfo + ISel patterns) ---

    /// Returns true if the given MIR opcode is natively legal for the given scalar/vector type.
    virtual bool isOperationLegal(MirInstructionOpCode op, const MirType *type) const = 0;

    /// Returns true if an integer immediate of value `value` can be encoded directly in slot `operandIndex`
    /// of instruction `op` operating at `bitWidth` bits without extra materialization.
    virtual bool
    isLegalImmediate(MirInstructionOpCode op, size_t operandIndex, int64_t value, size_t bitWidth) const = 0;

    // --- Cost / Microarchitecture Hints ---

    /// Returns the approximate number of allocatable general-purpose registers (e.g. 16 x86-64, 32 RV64, 12 ARM32).
    virtual size_t getNumAllocatableGprs() const = 0;

    /// Returns true if `base + index * scale` (or shifted index) is supported cheaply in addressing/ALU instructions.
    virtual bool hasFreeScaledAddressing(int64_t scale) const = 0;
};

/**
 * Conservative, standalone default implementation used when no concrete TargetDesc is attached
 * (e.g. standalone EzMir unit tests).
 */
class DefaultMirTargetTransformInfo final : public IMirTargetTransformInfo
{
  public:
    size_t getPointerBitWidth() const override { return 64; }

    MirType *getMemDisplacementType(MirTypeTable *typeTable) const override
    {
        return typeTable ? typeTable->i64() : nullptr;
    }

    bool isStrictAlignment() const override { return false; }

    bool doesIntDivTrap() const override { return true; }

    bool isOperationLegal(MirInstructionOpCode /*op*/, const MirType * /*type*/) const override { return true; }

    bool isLegalImmediate(MirInstructionOpCode op, size_t operandIndex, int64_t value, size_t bitWidth) const override
    {
        if (operandIndex != 2)
        {
            return false;
        }
        if (op == MirInstructionOpCode::ADD || op == MirInstructionOpCode::SUB)
        {
            return value >= -2048 && value <= 2047;
        }
        if (op == MirInstructionOpCode::SHL || op == MirInstructionOpCode::SHR || op == MirInstructionOpCode::SAR)
        {
            return bitWidth > 0 && value >= 0 && static_cast<uint64_t>(value) < bitWidth;
        }
        return false;
    }

    size_t getNumAllocatableGprs() const override { return 16; }

    bool hasFreeScaledAddressing(int64_t /*scale*/) const override { return false; }

    static const DefaultMirTargetTransformInfo &instance()
    {
        static const DefaultMirTargetTransformInfo s_default;
        return s_default;
    }
};

#endif // EZMIR_TARGET_TRANSFORM_INFO_H
