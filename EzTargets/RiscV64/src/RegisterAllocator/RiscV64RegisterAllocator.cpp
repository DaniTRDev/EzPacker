#include "RiscV64RegisterAllocator.h"
#include "Builder/MirBuilderContext.h"
#include "Block/MirBlock.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionBuilder.h"
#include "Instruction/MirTargetInstructionDesc.h"
#include "Operand/MirOperandBuilder.h"
#include "Operand/MirOperands.h"
#include "Operand/MirRegisterBank.h"
#include "Descriptors/TargetDesc.h"
#include "riscv64TargetInstructionTable.h"

namespace EzTargets::RiscV64
{

void RiscV64RegisterAllocator::collectTargetReservedRegs(TargetDesc *targetDesc,
                                                         std::pmr::unordered_set<MirRegisterRef> &reservedRegs) const
{
    if (!targetDesc)
    {
        return;
    }

    // RISC-V ABI permanently reserves x0 (zero, hardwired 0), x1 (ra, return address),
    // x3 (gp), and x4 (tp). Reserving x1 prevents leaf functions from clobbering the
    // caller's return address before `ret` (`jalr x0, x1, 0`).
    for (MirRegisterBank *bank : targetDesc->getAvailableRegisterBanks())
    {
        if (!bank || bank->getKind() != MirRegisterBankKind::GPR)
        {
            continue;
        }
        for (const auto &[clsName, regClass] : bank->getClasses())
        {
            if (!regClass)
            {
                continue;
            }
            for (const auto &[regName, regDesc] : regClass->getRegs())
            {
                if (regDesc && (regDesc->m_id == 0 || regDesc->m_id == 1 || regDesc->m_id == 3 || regDesc->m_id == 4))
                {
                    reservedRegs.insert(MirRegisterRef::preg(regDesc));
                }
            }
        }
    }
}

/// True when instr is a dynamic allocation, which forces the function to use a frame pointer.
bool RiscV64RegisterAllocator::isInstructionDAlloc(MirInstruction *instr)
{
    return instr && instr->getOpCode() == MirInstructionOpCode::DALLOC;
}

/**
 * Values that are just a MOV of an integer or floating-point constant can be recreated
 * from the defining instruction instead of being spilled to the stack.
 */
bool RiscV64RegisterAllocator::isRematerializable(MirRegister *vreg, MirInstruction *definingInst)
{
    (void)vreg;
    if (!definingInst || definingInst->getOperands().size() < 2)
    {
        return false;
    }

    if (const MirTargetInstructionDesc *desc = definingInst->getTargetDesc())
    {
        switch (desc->getId())
        {
            case riscv64TargetInst::LUI:
                return definingInst->getOperands()[1] &&
                       definingInst->getOperands()[1]->getType() == MirOperandType::Integer;
            case riscv64TargetInst::ADDI64ri:
            case riscv64TargetInst::ADDI32ri:
            {
                if (definingInst->getOperands().size() < 3)
                    return false;
                auto *srcReg = definingInst->getOperands()[1] ? definingInst->getOperands()[1]->get<MirRegister>() : nullptr;
                auto *immOp = definingInst->getOperands()[2];
                return srcReg && srcReg->isPhysical() && srcReg->getRegId() == 0 && immOp &&
                       immOp->getType() == MirOperandType::Integer;
            }
            default:
                return false;
        }
    }

    auto *srcOp = definingInst->getOperands()[1];
    if (!srcOp)
    {
        return false;
    }

    if (definingInst->getOpCode() == MirInstructionOpCode::MOV)
    {
        return srcOp->getType() == MirOperandType::Integer || srcOp->getType() == MirOperandType::FloatingPoint;
    }
    if (definingInst->getOpCode() == MirInstructionOpCode::MOV_ADDR)
    {
        auto *ref = srcOp->get<MirReference>();
        return ref && (ref->isStackFrameObject() || ref->isGlobalVar());
    }
    return false;
}

/// Emits a target LOAD that restores dstReg from the register's spill slot.
MirInstruction *RiscV64RegisterAllocator::emitReload(RegisterAllocatorCtx *ctx,
                                                    MirBlock *block,
                                                    IntrusiveLinkedList<MirInstruction>::iterator it,
                                                    SourceReference *srcRef,
                                                    MirRegister *dstReg,
                                                    StackFrameObject *spillSlot)
{
    MirOperandBuilder opBuilder(ctx->m_ctx);
    MirInstructionBuilder iBuilder(ctx->m_ctx, block, InsertionType::InsertBefore, it);
    MirReference *slotRef = opBuilder.buildRef(spillSlot, srcRef);
    return iBuilder.LOAD(srcRef, dstReg, slotRef);
}

/// Emits a target STORE that writes srcReg into the register's spill slot.
MirInstruction *RiscV64RegisterAllocator::emitSpill(RegisterAllocatorCtx *ctx,
                                                   MirBlock *block,
                                                   IntrusiveLinkedList<MirInstruction>::iterator it,
                                                   SourceReference *srcRef,
                                                   StackFrameObject *spillSlot,
                                                   MirRegister *srcReg)
{
    MirOperandBuilder opBuilder(ctx->m_ctx);
    MirInstructionBuilder iBuilder(ctx->m_ctx, block, InsertionType::InsertAfter, it);
    MirReference *slotRef = opBuilder.buildRef(spillSlot, srcRef);
    return iBuilder.STORE(srcRef, slotRef, srcReg);
}

/// Re-emits defInst with dstReg as the new destination, immediately before it.
MirInstruction *RiscV64RegisterAllocator::reMaterialize(RegisterAllocatorCtx *ctx,
                                                       MirBlock *block,
                                                       IntrusiveLinkedList<MirInstruction>::iterator it,
                                                       SourceReference *srcRef,
                                                       MirRegister *dstReg,
                                                       MirInstruction *defInst)
{
    MirInstructionBuilder iBuilder(ctx->m_ctx, block, InsertionType::InsertBefore, it);
    std::pmr::vector<MirOperand *> ops(ctx->m_scratchAlloc);
    ops.reserve(defInst->getOperands().size());
    ops.push_back(dstReg);
    for (size_t i = 1; i < defInst->getOperands().size(); ++i)
    {
        ops.push_back(defInst->getOperands()[i]);
    }
    if (defInst->getTargetDesc())
    {
        return iBuilder.buildTarget(defInst->getTargetDesc(), srcRef, ops);
    }
    return iBuilder.build(defInst->getOpCode(), srcRef, ops);
}

} // namespace EzTargets::RiscV64
