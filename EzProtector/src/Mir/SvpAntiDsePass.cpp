#include "Mir/SvpAntiDsePass.h"
#include "Core/ProtectionContext.h"
#include "Block/MirBlock.h"
#include "Builder/MirBuilderContext.h"
#include "Function/MirFunction.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionBuilder.h"
#include "Operand/MirOperandBuilder.h"
#include "MirPasses/MirPassManager.h"
#include "MirPasses/Passes/CodeFlowAnalysisPass.h"
#include "Operand/MirOperands.h"
#include "Type/MirTypeTable.h"

namespace EzProtector
{

ProtectionPassResult SvpAntiDsePass::runOnMir(MirBuilderContext &mir, ProtectionContext &ctx)
{
    const auto &policy = ctx.getPolicy();
    const uint32_t k = std::clamp(policy.obfuscation.svpLoopCount, 1u, 4u);
    MirOperandBuilder opBuilder(&mir);
    size_t transformed = 0;

    for (MirFunction *fn : mir.getFunctions())
    {
        if (!fn || fn->isDeclaration() || fn->getBlocks().empty())
        {
            continue;
        }
        if (const auto *tag = ctx.findFunctionTag(fn->getName()))
        {
            if (tag->isHotLoop || tag->excludeVirtualize)
            {
                continue;
            }
        }

        MirBlock *entry = fn->getBlocks().front();
        if (!entry || entry->getInstructions().empty())
        {
            continue;
        }

        MirInstruction *first = entry->getInstructions().front();
        MirInstructionBuilder builder(&mir, first, InsertionType::InsertBefore);
        SourceReference *srcRef = first->getSourceRef();
        MirTypeTable *tt = mir.getTypeTable();
        MirType *i64Ty = tt->i64();
        MirType *ptrTy = tt->getPtr(i64Ty);

        auto *param64 = opBuilder.buildVReg(i64Ty);
        builder.build(MirInstructionOpCode::MOV, srcRef, { param64, opBuilder.buildInt(i64Ty, FlexInt(uint64_t{ 0x123456789ABCDEF0ULL }, 64)) });

        auto *accSlot = opBuilder.buildVReg(ptrTy);
        builder.build(MirInstructionOpCode::ALLOC, srcRef, { accSlot, opBuilder.buildInt(i64Ty, FlexInt(uint64_t{ 8 }, 64)) });
        builder.build(MirInstructionOpCode::STORE, srcRef, { accSlot, param64 });

        for (uint32_t i = 0; i < k; ++i)
        {
            auto *shifted = opBuilder.buildVReg(i64Ty);
            auto *byteVal = opBuilder.buildVReg(i64Ty);
            auto *cur = opBuilder.buildVReg(i64Ty);
            auto *x1 = opBuilder.buildVReg(i64Ty);
            auto *x2 = opBuilder.buildVReg(i64Ty);
            builder.build(MirInstructionOpCode::SHR, srcRef, { shifted, param64, opBuilder.buildInt(i64Ty, FlexInt(uint64_t{ i * 8U }, 64)) });
            builder.build(MirInstructionOpCode::AND, srcRef, { byteVal, shifted, opBuilder.buildInt(i64Ty, FlexInt(uint64_t{ 0xFF }, 64)) });
            builder.build(MirInstructionOpCode::LOAD, srcRef, { cur, accSlot });
            builder.build(MirInstructionOpCode::XOR, srcRef, { x1, cur, byteVal });
            builder.build(MirInstructionOpCode::XOR, srcRef, { x2, x1, byteVal });
            builder.build(MirInstructionOpCode::STORE, srcRef, { accSlot, x2 });
        }

        ++transformed;
    }

    return ProtectionPassResult::ok(
        "Applied SVP anti-DSE path explosion (k=" + std::to_string(k) + ") to " + std::to_string(transformed) +
        " functions");
}

} // namespace EzProtector
