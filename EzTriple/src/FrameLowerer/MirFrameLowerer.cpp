#include "Block/MirBlock.h"
#include "Builder/MirBuilderContext.h"
#include "Descriptors/TargetDesc.h"
#include "Diagnostics/DiagnosticCollector.h"
#include "FrameLowerer/MirFrameLowerer.h"
#include "Function/CallingConvDesc.h"
#include "Function/MirFunction.h"
#include "Function/MirFunctionStackFrame.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionBuilder.h"
#include "Operand/MirOperandBuilder.h"
#include "Operand/MirOperands.h"
#include "Printer/MirPrinter.h"
#include "SourceManager/SourceManager.h"
#include "Type/MirType.h"
#include "Type/MirTypeTable.h"

/**
 * Assigns each stack object a frame-pointer-relative offset and computes the total frame size,
 * honoring the ABI's growth direction, alignment, callee-saved area and shadow space.
 */
void MirFrameLowerer::calculateFrameLayout(FrameLowererCtx &ctx)
{
    MirFunction *func = ctx.m_targetFunc;
    TargetDesc *targetDesc = ctx.m_targetDesc;
    CallingConvDesc *cc = func->getCallingConv();
    MirFunctionAnalysisData *analysisData = func->getAnalysisData();
    const size_t slotSize = targetDesc->getStackSlotSize();
    const size_t stackAlign = cc->getStackAlignment();

    // Calculate Callee-saved register push area
    const auto &usedCalleeSavedRegs = func->getUsedCalleeSavedRegs();
    analysisData->m_calleeSavedAreaSize = usedCalleeSavedRegs.size() * slotSize;

    // Use unsigned arithmetic during offset computation to avoid sign-extension masking issues
    size_t currentOffset = analysisData->m_calleeSavedAreaSize;
    const bool growsDown = cc->doesStackGrowsDownwards();

    size_t incomingParamOffset = 16 + cc->getShadowSpaceSize();

    for (StackFrameObject *obj : func->getStackFrame()->getObjects())
    {
        if (obj->m_source == StackFrameObjectSource::OutgoingArg)
        {
            // Outgoing call argument slots already carry their concrete SP-relative offset.
            continue;
        }

        if (obj->m_source == StackFrameObjectSource::Parameter)
        {
            size_t objSize = std::max<size_t>(1, (obj->m_type->getTotalSizeInBits() + 7) / 8);
            size_t objAlign = std::max((obj->m_type->getMaxAlignmentInBits() + 7) / 8, slotSize);
            incomingParamOffset = (incomingParamOffset + objAlign - 1) & ~(objAlign - 1);
            obj->m_offset = static_cast<int64_t>(incomingParamOffset);
            incomingParamOffset += std::max(objSize, slotSize);

            if (ctx.m_ctx->getDiagCollector()->isDiagEnabledForType(Diag_Trace))
            {
                auto log = ctx.m_ctx->getDiagCollector()->builder(Diag_Trace, "MirFrameLowerer");
                log << "Lowered stack frame parameter object" << func->getSourceRef();
                log.appendNote(func->getSourceRef(), "{}", MirPrinter::printToString(obj));
            }
            continue;
        }

        size_t objSize = std::max<size_t>(1, (obj->m_type->getTotalSizeInBits() + 7) / 8);
        size_t objAlign = std::max((obj->m_type->getMaxAlignmentInBits() + 7) / 8, slotSize);

        // Assign object offset relative to Frame Pointer (FP)
        if (growsDown)
        {
            currentOffset += objSize;
            currentOffset = (currentOffset + objAlign - 1) & ~(objAlign - 1);
            obj->m_offset = -static_cast<int64_t>(currentOffset); // Negative displacement from FP
        }
        else
        {
            // Align current byte offset upwards to object's alignment requirement
            currentOffset = (currentOffset + objAlign - 1) & ~(objAlign - 1);
            obj->m_offset = static_cast<int64_t>(currentOffset); // Positive displacement
            currentOffset += objSize;
        }

        if (ctx.m_ctx->getDiagCollector()->isDiagEnabledForType(Diag_Trace))
        {
            auto log = ctx.m_ctx->getDiagCollector()->builder(Diag_Trace, "MirFrameLowerer");
            log << "Lowered stack frame object" << func->getSourceRef();
            log.appendNote(func->getSourceRef(), "{}", MirPrinter::printToString(obj));
        }
    }

    // Include ABI shadow space (e.g., 32 bytes on Win64 ABI)
    currentOffset += cc->getShadowSpaceSize();

    // Round total frame payload up to required ABI stack boundary (e.g., 16 bytes)
    analysisData->m_totalFrameSize = (currentOffset + stackAlign - 1) & ~(stackAlign - 1);

    auto log = ctx.m_ctx->getDiagCollector()->builder(Diag_Trace, "MirFrameLowerer");
    log << "Calculated stack frame layout" << func->getSourceRef();
    log.appendNote(func->getSourceRef(), "Callee save size: {:X}", analysisData->m_calleeSavedAreaSize);
    log.appendNote(func->getSourceRef(), "Total size: {:X}", analysisData->m_totalFrameSize);
}

/**
 * Replaces every abstract StackFrameObject reference in the function with a concrete memory
 * operand of the form [baseReg + offset] using the ABI-selected frame or stack pointer.
 */
void MirFrameLowerer::lowerStackObjectReferences(FrameLowererCtx &ctx)
{
    MirFunction *func = ctx.m_targetFunc;
    TargetDesc *targetDesc = ctx.m_targetDesc;
    CallingConvDesc *cc = func->getCallingConv();
    MirOperandBuilder opBuilder(ctx.m_ctx);

    const size_t slotSize = targetDesc->getStackSlotSize();
    MirType *ptrType = ctx.m_ctx->getTypeTable()->getPtr(ctx.m_ctx->getTypeTable()->_void());

    // Determine the base register designated by the ABI (FP if enabled, otherwise SP)
    MirRegisterRef baseRegRef = cc->hasFramePointer(func) ? cc->getFramePointerReg() : cc->getStackPointerReg();
    MirRegister *baseReg = opBuilder.buildPhysReg(ptrType, baseRegRef.getId(), "", baseRegRef.getClass());
    MirRegisterRef spRegRef = cc->getStackPointerReg();
    MirRegister *spReg = opBuilder.buildPhysReg(ptrType, spRegRef.getId(), "", spRegRef.getClass());

    for (MirBlock *block : func->getBlocks())
    {
        MirInstructionBuilder builder(ctx.m_ctx, block, InsertionType::Append);
        auto &instructionList = block->getInstructions();

        for (MirInstruction *inst : instructionList)
        {
            auto &operands = inst->getOperands();

            for (size_t i = 0; i < operands.size(); ++i)
            {
                MirOperand *op = operands[i];
                if (!op || !op->isOfType<MirReference>())
                {
                    continue;
                }

                MirReference *ref = op->get<MirReference>();

                // Only process references that represent abstract Stack Frame Objects
                if (ref->getRefType() == MirReferenceType::StackFrameObject)
                {
                    size_t objId = ref->getRefId();

                    // Retrieve the corresponding StackFrameObject from the function's stack frame
                    StackFrameObject *stackObj = func->getStackFrame()->getObjectFromId(objId);
                    if (!stackObj)
                    {
                        if (ctx.m_ctx->getDiagCollector()->isDiagEnabledForType(Diag_Error))
                        {
                            auto log = ctx.m_ctx->getDiagCollector()->builder(Diag_Error, "MirFrameLowerer");
                            log << "Could not retrieve stack frame object out of given reference" << ref->getSourceRef();
                            log.appendNote(ref->getSourceRef(), "{}", MirPrinter::printToString(ref));
                        }
                        continue;
                    }

                    // Get the concrete offset computed during calculateFrameLayout
                    MirInteger *imm = opBuilder.buildInt(targetDesc->getMemOperandDisplacementType(),
                                                         FlexInt(stackObj->m_offset));
                    MirRegister *objBaseReg =
                            (stackObj->m_source == StackFrameObjectSource::OutgoingArg) ? spReg : baseReg;
                    MirMemory *memOp = opBuilder.buildMem(ref->getMirType(), objBaseReg, imm);

                    // Replace abstract stack reference with concrete memory operand
                    builder.swapOperand(inst, memOp, i);
                }
            }
        }
    }
}