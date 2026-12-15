#include "MirPasses/Passes/MirMem2RegPass.h"
#include "Target/IMirTargetTransformInfo.h"
#include "Block/MirBlock.h"
#include "Builder/MirBuilderContext.h"
#include "Diagnostics/DiagnosticCollector.h"
#include "Function/MirFunction.h"
#include "Function/MirFunctionRegisterInfo.h"
#include "Function/MirFunctionStackFrame.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionBuilder.h"
#include "Operand/MirOperandBuilder.h"
#include "Operand/MirOperands.h"
#include "Type/MirType.h"
#include "Type/MirTypeTable.h"
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace
{

bool isScalarPromotableType(const MirType *type)
{
    if (!type)
        return false;
    const MirTypeKind kind = type->getKind();
    if (kind == MirTypeKind::Pointer)
        return true;
    if (kind != MirTypeKind::Integer && kind != MirTypeKind::FloatingPoint)
        return false;
    const size_t bits = type->getTotalSizeInBits();
    if (kind == MirTypeKind::Integer)
        return bits == 8 || bits == 16 || bits == 32 || bits == 64;
    return bits == 32 || bits == 64;
}

bool typesMatchForPromotion(const MirType *slotType, const MirType *opType)
{
    return slotType && opType && slotType == opType;
}

} // namespace

MirMem2RegPass::MirMem2RegPass(MirBuilderContext *ctx) : m_ctx(ctx) {}

const char *MirMem2RegPass::getName() const { return "MirMem2RegPass"; }

MirPassIterationPlace MirMem2RegPass::getIterationPlace() const { return MirPassIterationPlace::Function; }

void MirMem2RegPass::printResult()
{
    if (m_ctx && m_ctx->getDiagCollector())
    {
        m_ctx->getDiagCollector()->trace(getName(), "Mem2Reg: promoted {} stack slots", m_promotedSlots);
    }
}

void MirMem2RegPass::reset() { m_promotedSlots = 0; }

MirPassResult MirMem2RegPass::run(IntrusiveLinkedList<MirFunction>::const_iterator it, MirPassManager * /*passManager*/)
{
    MirFunction *func = *it;
    if (!m_ctx || !func || func->isDeclaration())
    {
        return { .m_modifiedMir = false, .m_executed = true, .m_succeeded = true };
    }

    // 1. Collect candidate scalar stack objects from the function's stack frame.
    std::unordered_map<MirId, const MirType *> candidateTypes;
    if (MirFunctionStackFrame *frame = func->getStackFrame())
    {
        for (const StackFrameObject *obj : frame->getObjects())
        {
            if (obj && obj->m_source == StackFrameObjectSource::Variable && isScalarPromotableType(obj->m_type))
            {
                candidateTypes.emplace(static_cast<MirId>(obj->m_id), obj->m_type);
            }
        }
    }

    // 2. Count virtual register definitions and collect single-def ALLOC instructions.
    std::unordered_map<MirId, size_t> vregDefCount;
    for (const MirBlock *block : func->getBlocks())
    {
        if (!block)
            continue;
        for (const MirInstruction *inst : block->getInstructions())
        {
            if (!inst || inst->isErased() || inst->getOperandCount() == 0)
                continue;
            const MirInstructionOpCode opc = inst->getOpCode();
            if (opc == MirInstructionOpCode::STORE || opc == MirInstructionOpCode::BR_COND ||
                opc == MirInstructionOpCode::JMP || opc == MirInstructionOpCode::RET)
                continue;
            if (const MirOperand *op0 = inst->getOperand(0); op0 && op0->isOfType<MirRegister>())
            {
                const MirRegister *r0 = op0->get<MirRegister>();
                if (r0 && r0->isVirtual())
                {
                    ++vregDefCount[r0->getRegId()];
                }
            }
        }
    }

    constexpr MirId kAllocIdFlag = (MirId{ 1 } << (sizeof(MirId) * 8 - 2));
    std::unordered_map<MirId, MirId> aliasToStack;
    std::unordered_map<MirId, MirInstruction *> aliasDefInst;
    for (MirBlock *block : func->getBlocks())
    {
        if (!block)
            continue;
        for (MirInstruction *inst : block->getInstructions())
        {
            if (!inst || inst->isErased())
                continue;
            if (inst->getOpCode() == MirInstructionOpCode::ALLOC && inst->getOperandCount() == 1)
            {
                const MirOperand *dstOp = inst->getOperand(0);
                if (!dstOp || !dstOp->isOfType<MirRegister>())
                    continue;
                const MirRegister *dstReg = dstOp->get<MirRegister>();
                if (!dstReg || !dstReg->isVirtual())
                    continue;
                const MirId dstId = dstReg->getRegId();
                if (vregDefCount[dstId] != 1)
                    continue;
                const MirType *ptrTy = dstReg->getMirType();
                if (!ptrTy || ptrTy->getKind() != MirTypeKind::Pointer)
                    continue;
                const MirType *elemTy = ptrTy->getPointedType();
                if (!isScalarPromotableType(elemTy))
                    continue;
                const MirId allocKey = dstId | kAllocIdFlag;
                candidateTypes.emplace(allocKey, elemTy);
                aliasToStack[dstId] = allocKey;
                aliasDefInst[dstId] = inst;
            }
        }
    }

    if (candidateTypes.empty())
    {
        return { .m_modifiedMir = false, .m_executed = true, .m_succeeded = true };
    }

    // 2b. Build transitive single-definition alias map: vregId -> stackObjId for MOV/MOV_ADDR chains.
    bool aliasChanged = true;
    while (aliasChanged)
    {
        aliasChanged = false;
        for (MirBlock *block : func->getBlocks())
        {
            if (!block)
                continue;
            for (MirInstruction *inst : block->getInstructions())
            {
                if (!inst || inst->isErased())
                    continue;
                const MirInstructionOpCode opc = inst->getOpCode();
                if ((opc == MirInstructionOpCode::MOV || opc == MirInstructionOpCode::MOV_ADDR) &&
                    inst->getOperandCount() == 2)
                {
                    const MirOperand *dstOp = inst->getOperand(0);
                    const MirOperand *srcOp = inst->getOperand(1);
                    if (!dstOp || !dstOp->isOfType<MirRegister>() || !srcOp)
                        continue;
                    const MirRegister *dstReg = dstOp->get<MirRegister>();
                    if (!dstReg || !dstReg->isVirtual())
                        continue;
                    const MirId dstId = dstReg->getRegId();
                    if (vregDefCount[dstId] != 1 || aliasToStack.count(dstId) > 0)
                        continue;

                    if (srcOp->isOfType<MirReference>())
                    {
                        const MirReference *srcRef = srcOp->get<MirReference>();
                        if (srcRef && srcRef->isStackFrameObject() &&
                            candidateTypes.count(srcRef->getRefId()) > 0)
                        {
                            aliasToStack[dstId] = srcRef->getRefId();
                            aliasDefInst[dstId] = inst;
                            aliasChanged = true;
                        }
                    }
                    else if (srcOp->isOfType<MirRegister>())
                    {
                        const MirRegister *srcReg = srcOp->get<MirRegister>();
                        if (srcReg && srcReg->isVirtual())
                        {
                            auto itS = aliasToStack.find(srcReg->getRegId());
                            if (itS != aliasToStack.end())
                            {
                                aliasToStack[dstId] = itS->second;
                                aliasDefInst[dstId] = inst;
                                aliasChanged = true;
                            }
                        }
                    }
                }
            }
        }
    }

    // 3. Escape & type-safety analysis: disqualify any stack object with non-scalar/escaping uses.
    std::unordered_set<MirId> escaped;
    auto resolveStackId = [&](const MirOperand *op) -> std::optional<MirId>
    {
        if (!op)
            return std::nullopt;
        if (op->isOfType<MirReference>())
        {
            const MirReference *ref = op->get<MirReference>();
            if (ref && ref->isStackFrameObject() && candidateTypes.count(ref->getRefId()) > 0)
                return ref->getRefId();
        }
        else if (op->isOfType<MirRegister>())
        {
            const MirRegister *reg = op->get<MirRegister>();
            if (reg && reg->isVirtual())
            {
                auto itA = aliasToStack.find(reg->getRegId());
                if (itA != aliasToStack.end())
                    return itA->second;
            }
        }
        else if (op->isOfType<MirMemory>())
        {
            const MirMemory *mem = op->get<MirMemory>();
            if (mem && mem->getBase() && mem->getBase()->isVirtual())
            {
                auto itA = aliasToStack.find(mem->getBase()->getRegId());
                if (itA != aliasToStack.end())
                {
                    const MirInteger *disp = mem->getDisplacement();
                    const bool zeroDisp = !disp || disp->getValue().getI64() == 0;
                    if (!mem->getIndex() && zeroDisp)
                    {
                        return itA->second;
                    }
                    escaped.insert(itA->second);
                }
            }
        }
        return std::nullopt;
    };

    for (const MirBlock *block : func->getBlocks())
    {
        if (!block)
            continue;
        for (const MirInstruction *inst : block->getInstructions())
        {
            if (!inst || inst->isErased())
                continue;
            const MirInstructionOpCode opc = inst->getOpCode();
            const size_t nOps = inst->getOperandCount();

            for (size_t i = 0; i < nOps; ++i)
            {
                const MirOperand *op = inst->getOperand(i);
                const std::optional<MirId> sIdOpt = resolveStackId(op);
                if (!sIdOpt.has_value())
                    continue;
                const MirId sId = *sIdOpt;
                if (escaped.count(sId) > 0)
                    continue;

                if (opc == MirInstructionOpCode::STORE && i == 0 && nOps == 2)
                {
                    const MirOperand *valOp = inst->getOperand(1);
                    if (!valOp ||
                        (!valOp->isOfType<MirRegister>() && !valOp->isOfType<MirInteger>() &&
                         !valOp->isOfType<MirFloat>()) ||
                        resolveStackId(valOp).has_value() ||
                        !typesMatchForPromotion(candidateTypes[sId], valOp->getMirType()))
                    {
                        escaped.insert(sId);
                    }
                }
                else if (opc == MirInstructionOpCode::LOAD && i == 1 && nOps == 2)
                {
                    const MirOperand *dstOp = inst->getOperand(0);
                    if (!dstOp || !dstOp->isOfType<MirRegister>() ||
                        !typesMatchForPromotion(candidateTypes[sId], dstOp->getMirType()))
                    {
                        escaped.insert(sId);
                    }
                }
                else if ((opc == MirInstructionOpCode::MOV || opc == MirInstructionOpCode::MOV_ADDR) && i == 0 &&
                         nOps == 2 && op->isOfType<MirRegister>())
                {
                    auto itDef = aliasDefInst.find(op->get<MirRegister>()->getRegId());
                    if (itDef == aliasDefInst.end() || itDef->second != inst)
                    {
                        escaped.insert(sId);
                    }
                }
                else if ((opc == MirInstructionOpCode::MOV || opc == MirInstructionOpCode::MOV_ADDR) && i == 1 &&
                         nOps == 2 && (op->isOfType<MirReference>() || op->isOfType<MirRegister>()))
                {
                    const MirOperand *dstOp = inst->getOperand(0);
                    if (!dstOp || !dstOp->isOfType<MirRegister>() ||
                        aliasToStack.count(dstOp->get<MirRegister>()->getRegId()) == 0)
                    {
                        escaped.insert(sId);
                    }
                }
                else if (opc == MirInstructionOpCode::ALLOC && i == 0 && nOps == 1 && op->isOfType<MirRegister>())
                {
                    auto itDef = aliasDefInst.find(op->get<MirRegister>()->getRegId());
                    if (itDef == aliasDefInst.end() || itDef->second != inst)
                    {
                        escaped.insert(sId);
                    }
                }
                else
                {
                    escaped.insert(sId);
                }
            }
        }
    }

    // 3b. Track which slots have at least one STORE anywhere, and which have a dominating STORE in entryBlock.
    std::unordered_set<MirId> hasAnyStore;
    for (const MirBlock *block : func->getBlocks())
    {
        if (!block)
            continue;
        for (const MirInstruction *inst : block->getInstructions())
        {
            if (!inst || inst->isErased())
                continue;
            if (inst->getOpCode() == MirInstructionOpCode::STORE && inst->getOperandCount() == 2)
            {
                if (const std::optional<MirId> sId = resolveStackId(inst->getOperand(0)); sId.has_value())
                {
                    hasAnyStore.insert(*sId);
                }
            }
        }
    }

    std::unordered_set<MirId> storedInEntry;
    std::unordered_set<MirId> loadedBeforeStoreInEntry;
    if (MirBlock *entryBlock = func->getEntryPoint())
    {
        for (const MirInstruction *inst : entryBlock->getInstructions())
        {
            if (!inst || inst->isErased())
                continue;
            const MirInstructionOpCode opc = inst->getOpCode();
            if (opc == MirInstructionOpCode::LOAD && inst->getOperandCount() == 2)
            {
                if (const std::optional<MirId> sId = resolveStackId(inst->getOperand(1));
                    sId.has_value() && storedInEntry.count(*sId) == 0)
                {
                    loadedBeforeStoreInEntry.insert(*sId);
                }
            }
            else if (opc == MirInstructionOpCode::STORE && inst->getOperandCount() == 2)
            {
                if (const std::optional<MirId> sId = resolveStackId(inst->getOperand(0)); sId.has_value())
                {
                    storedInEntry.insert(*sId);
                }
            }
        }
    }

    // 4. Create promoted virtual registers for non-escaping stack objects with at least one STORE.
    std::unordered_map<MirId, MirRegister *> promotedRegs;
    MirOperandBuilder ob(m_ctx);
    MirBlock *entryBlock = func->getEntryPoint();
    for (const auto &[sId, ty] : candidateTypes)
    {
        if (escaped.count(sId) == 0 && hasAnyStore.count(sId) > 0)
        {
            MirRegister *m2r = ob.buildVReg(const_cast<MirType *>(ty), "m2r");
            if (m2r)
            {
                promotedRegs[sId] = m2r;
                if (entryBlock && (storedInEntry.count(sId) == 0 || loadedBeforeStoreInEntry.count(sId) > 0))
                {
                    MirOperand *zeroOp = nullptr;
                    if (ty->getKind() == MirTypeKind::FloatingPoint)
                    {
                        zeroOp = ob.buildFloat(const_cast<MirType *>(ty), FlexFloat(0.0));
                    }
                    else if (ty->getKind() == MirTypeKind::Pointer)
                    {
                        const size_t ptrBits = ty->getTotalSizeInBits() > 0
                                                       ? ty->getTotalSizeInBits()
                                                       : m_ctx->getTargetTransformInfo()->getPointerBitWidth();
                        MirType *intPtrTy = m_ctx->getTypeTable()->getIntegerTypeBySize(ptrBits);
                        if (!intPtrTy)
                        {
                            intPtrTy = m_ctx->getTypeTable()->i64();
                        }
                        zeroOp = ob.buildInt(intPtrTy, FlexInt(uint64_t{ 0 }, intPtrTy->getTotalSizeInBits()));
                    }
                    else
                    {
                        zeroOp = ob.buildInt(const_cast<MirType *>(ty), FlexInt(uint64_t{ 0 }, ty->getTotalSizeInBits()));
                    }
                    MirInstruction *firstInst = entryBlock->getInstructions().empty()
                                                        ? nullptr
                                                        : entryBlock->getInstructions().front();
                    if (firstInst)
                    {
                        MirInstructionBuilder ib(m_ctx, firstInst, InsertionType::InsertBefore);
                        ib.MOV(func->getSourceRef(), m2r, zeroOp);
                    }
                    else
                    {
                        MirInstructionBuilder ib(m_ctx, entryBlock, InsertionType::Append);
                        ib.MOV(func->getSourceRef(), m2r, zeroOp);
                    }
                }
            }
        }
    }

    if (promotedRegs.empty())
    {
        return { .m_modifiedMir = false, .m_executed = true, .m_succeeded = true };
    }

    // 5. Rewrite LOAD/STORE to MOV and erase dead alias definitions.
    std::vector<MirInstruction *> toErase;
    for (MirBlock *block : func->getBlocks())
    {
        if (!block)
            continue;
        for (MirInstruction *inst : block->getInstructions())
        {
            if (!inst || inst->isErased())
                continue;
            const MirInstructionOpCode opc = inst->getOpCode();
            if (opc == MirInstructionOpCode::STORE && inst->getOperandCount() == 2)
            {
                const std::optional<MirId> sId = resolveStackId(inst->getOperand(0));
                if (sId.has_value())
                {
                    auto itR = promotedRegs.find(*sId);
                    if (itR != promotedRegs.end())
                    {
                        MirInstructionBuilder ib(m_ctx, inst, InsertionType::InsertBefore);
                        ib.MOV(inst->getSourceRef(), itR->second, inst->getOperand(1));
                        toErase.push_back(inst);
                    }
                }
            }
            else if (opc == MirInstructionOpCode::LOAD && inst->getOperandCount() == 2)
            {
                const std::optional<MirId> sId = resolveStackId(inst->getOperand(1));
                if (sId.has_value())
                {
                    auto itR = promotedRegs.find(*sId);
                    if (itR != promotedRegs.end())
                    {
                        MirInstructionBuilder ib(m_ctx, inst, InsertionType::InsertBefore);
                        ib.MOV(inst->getSourceRef(), inst->getOperand(0), itR->second);
                        toErase.push_back(inst);
                    }
                }
            }
        }
    }

    for (const auto &[vId, sId] : aliasToStack)
    {
        if (promotedRegs.count(sId) > 0)
        {
            if (auto itD = aliasDefInst.find(vId); itD != aliasDefInst.end() && itD->second)
            {
                toErase.push_back(itD->second);
            }
        }
    }

    for (MirInstruction *inst : toErase)
    {
        if (inst && !inst->isErased())
        {
            inst->eraseFromOwner();
        }
    }

    m_promotedSlots += promotedRegs.size();
    return { .m_modifiedMir = true, .m_executed = true, .m_succeeded = true };
}
