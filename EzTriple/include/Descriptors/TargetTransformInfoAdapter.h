#ifndef EZTRIPLE_TARGET_TRANSFORM_INFO_ADAPTER_H
#define EZTRIPLE_TARGET_TRANSFORM_INFO_ADAPTER_H

#include "Descriptors/TargetDesc.h"
#include "InstructionSelector/MirInstructionSelector.h"
#include "Legalizer/LegalityQuery.h"
#include "Legalizer/LegalizerInfo.h"
#include "Target/IMirTargetTransformInfo.h"
#include "Type/MirType.h"

/**
 * Generic adapter bridging a DSL-generated TargetDesc, its LegalizerInfo (.lad), and its
 * MirInstructionSelector (.isf) to EzMir's target-agnostic IMirTargetTransformInfo interface.
 */
class TargetTransformInfoAdapter final : public IMirTargetTransformInfo
{
  public:
    explicit TargetTransformInfoAdapter(TargetDesc *targetDesc) noexcept : m_targetDesc(targetDesc) {}

    size_t getPointerBitWidth() const override { return m_targetDesc ? m_targetDesc->getPointerBitWidth() : 64; }

    MirType *getMemDisplacementType(MirTypeTable *typeTable) const override
    {
        if (m_targetDesc)
        {
            if (MirType *dispTy = m_targetDesc->getMemOperandDisplacementType())
            {
                return dispTy;
            }
        }
        return typeTable ? typeTable->i64() : nullptr;
    }

    bool isStrictAlignment() const override { return m_targetDesc && m_targetDesc->isStrictAlignment(); }

    bool doesIntDivTrap() const override { return !m_targetDesc || m_targetDesc->doesIntDivTrap(); }

    bool isOperationLegal(MirInstructionOpCode op, const MirType *type) const override
    {
        if (!m_targetDesc || !type)
        {
            return true;
        }
        LegalizerInfo *leg = m_targetDesc->getLegalizerInfo();
        if (!leg)
        {
            return true;
        }
        LegalityQuery q{};
        q.m_opcode = op;
        q.m_operandCount = 1;
        q.m_types[0] = const_cast<MirType *>(type);
        q.m_compactIds[0] = type->getCompactId();
        return leg->query(q).isLegal();
    }

    bool isLegalImmediate(MirInstructionOpCode op, size_t operandIndex, int64_t value, size_t bitWidth) const override
    {
        if (!m_targetDesc)
        {
            return DefaultMirTargetTransformInfo::instance().isLegalImmediate(op, operandIndex, value, bitWidth);
        }
        MirInstructionSelector *isel = m_targetDesc->getInstructionSelector();
        if (!isel)
        {
            return DefaultMirTargetTransformInfo::instance().isLegalImmediate(op, operandIndex, value, bitWidth);
        }
        return isel->isLegalImmediate(op, operandIndex, value, bitWidth);
    }

    size_t getNumAllocatableGprs() const override { return m_targetDesc ? m_targetDesc->getNumAllocatableGprs() : 16; }

    bool hasFreeScaledAddressing(int64_t scale) const override
    {
        return m_targetDesc && m_targetDesc->hasFreeScaledAddressing(scale);
    }

  private:
    TargetDesc *m_targetDesc{ nullptr };
};

#endif // EZTRIPLE_TARGET_TRANSFORM_INFO_ADAPTER_H
