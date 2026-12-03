#include "Mir/BiOpaquePredicatePass.h"
#include "Core/ProtectionContext.h"
#include "Block/MirBlock.h"
#include "Builder/MirBuilderContext.h"
#include "Function/MirFunction.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionBuilder.h"
#include "Operand/MirOperandBuilder.h"
#include "Operand/MirOperands.h"
#include "Type/MirTypeTable.h"

namespace EzProtector
{

ProtectionPassResult BiOpaquePredicatePass::runOnMir(MirBuilderContext &mir, ProtectionContext &ctx)
{
    const auto &policy = ctx.getPolicy();
    MirOperandBuilder opBuilder(&mir);
    size_t injected = 0;

    for (MirFunction *fn : mir.getFunctions())
    {
        if (!fn || fn->isDeclaration() || fn->getBlocks().empty())
        {
            continue;
        }
        if (const auto rule = policy.resolveRuleForSymbol(fn->getName()))
        {
            if (rule->exclude)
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

        auto *seedReg = opBuilder.buildVReg(i64Ty);
        builder.build(MirInstructionOpCode::MOV, srcRef, { seedReg, opBuilder.buildInt(i64Ty, FlexInt(uint64_t{ 0x5A5A5A5AULL }, 64)) });

        auto *masked = opBuilder.buildVReg(i64Ty);
        builder.build(MirInstructionOpCode::AND, srcRef, { masked, seedReg, opBuilder.buildInt(i64Ty, FlexInt(uint64_t{ 7 }, 64)) });

        auto *withBit = opBuilder.buildVReg(i64Ty);
        auto *cleared = opBuilder.buildVReg(i64Ty);
        auto *eqZero = opBuilder.buildVReg(i64Ty);
        builder.build(MirInstructionOpCode::OR, srcRef, { withBit, masked, opBuilder.buildInt(i64Ty, FlexInt(uint64_t{ 8 }, 64)) });
        builder.build(MirInstructionOpCode::XOR, srcRef, { cleared, withBit, opBuilder.buildInt(i64Ty, FlexInt(uint64_t{ 8 }, 64)) });
        builder.build(MirInstructionOpCode::XOR, srcRef, { eqZero, cleared, masked });
        ++injected;
    }

    return ProtectionPassResult::ok("Injected " + std::to_string(injected) + " symbolic bi-opaque predicates");
}

} // namespace EzProtector
