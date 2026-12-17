#include "Mir/ConstantEncryptionPass.h"
#include "Block/MirBlock.h"
#include "Builder/MirBuilderContext.h"
#include "Function/MirFunction.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionBuilder.h"
#include "Operand/MirOperandBuilder.h"
#include "Operand/MirOperands.h"
#include "Type/MirType.h"
#include <sstream>

namespace EzProtector
{

ProtectionPassResult ConstantEncryptionPass::runOnMir(MirBuilderContext &mir, ProtectionContext &ctx)
{
    ProtectionPassResult result;
    result.executed = true;
    result.succeeded = true;

    const auto &policy = ctx.getPolicy();
    MirOperandBuilder opBuilder(&mir);
    size_t encryptedCount = 0;

    for (auto fnIt = mir.getFunctions().begin(); fnIt != mir.getFunctions().end(); ++fnIt)
    {
        MirFunction *fn = *fnIt;
        if (!fn || fn->isDeclaration())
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

        MirBuilderContext::setActiveFunction(fn);
        DeterministicRng fnRng = ctx.getRng().deriveSubRng(std::string(getId()) + ":" + std::string(fn->getName()));

        for (auto blkIt = fn->getBlocks().begin(); blkIt != fn->getBlocks().end(); ++blkIt)
        {
            MirBlock *blk = *blkIt;
            if (!blk)
            {
                continue;
            }

            std::vector<MirInstruction *> snapshot;
            for (auto instIt = blk->getInstructions().begin(); instIt != blk->getInstructions().end(); ++instIt)
            {
                MirInstruction *inst = *instIt;
                if (!inst || inst->getOpCode() != MirInstructionOpCode::MOV || inst->getOperandCount() != 2)
                {
                    continue;
                }
                auto *dst = inst->getOperand(0)->get<MirRegister>();
                auto *imm = inst->getOperand(1)->get<MirInteger>();
                if (!dst || !imm)
                {
                    continue;
                }
                MirType *ty = dst->getMirType();
                if (!ty || ty->getKind() != MirTypeKind::Integer)
                {
                    continue;
                }
                const size_t bits = ty->getTotalSizeInBits();
                if ((bits == 32 || bits == 64) && !imm->getValue().isZero())
                {
                    snapshot.push_back(inst);
                }
            }

            for (MirInstruction *inst : snapshot)
            {
                auto *dst = inst->getOperand(0)->get<MirRegister>();
                auto *imm = inst->getOperand(1)->get<MirInteger>();
                MirType *ty = dst->getMirType();
                const size_t bits = ty->getTotalSizeInBits();

                const uint64_t maskBits = (bits == 64) ? ~0ULL : 0xFFFFFFFFULL;
                const uint64_t c = imm->getValue().getU64() & maskBits;
                uint64_t k = fnRng.nextU64() & 0x7FFFFFFFULL & maskBits;
                if (k == 0)
                {
                    k = 0x5A5A5A5AULL & maskBits;
                }

                MirInstructionBuilder builder(&mir, inst, InsertionType::InsertBefore);
                auto *tmp = opBuilder.buildVReg(ty, "", inst->getSourceRef());

                if (policy.enableDebugInfo)
                {
                    ctx.getDebugInfo().recordEvent({ std::string(getId()),
                                                     std::string(fn->getName()),
                                                     std::string(blk->getName()),
                                                     "MOV",
                                                     "encrypted immediate constant" });
                }

                if (fnRng.nextRange(2) == 0)
                {
                    const uint64_t encoded = (c ^ k) & maskBits;
                    builder.build(MirInstructionOpCode::MOV, inst->getSourceRef(), { tmp, opBuilder.buildInt(ty, FlexInt(encoded, bits), inst->getSourceRef()) });
                    builder.build(MirInstructionOpCode::XOR, inst->getSourceRef(), { dst, tmp, opBuilder.buildInt(ty, FlexInt(k, bits), inst->getSourceRef()) });
                }
                else
                {
                    const uint64_t encoded = (c - k) & maskBits;
                    builder.build(MirInstructionOpCode::MOV, inst->getSourceRef(), { tmp, opBuilder.buildInt(ty, FlexInt(encoded, bits), inst->getSourceRef()) });
                    builder.build(MirInstructionOpCode::ADD, inst->getSourceRef(), { dst, tmp, opBuilder.buildInt(ty, FlexInt(k, bits), inst->getSourceRef()) });
                }

                inst->eraseFromOwner();
                ++encryptedCount;
            }
        }
    }
    MirBuilderContext::setActiveFunction(nullptr);

    result.modified = (encryptedCount > 0);
    std::ostringstream oss;
    oss << "encrypted " << encryptedCount << " immediate constant(s)";
    result.summary = oss.str();
    return result;
}

} // namespace EzProtector
