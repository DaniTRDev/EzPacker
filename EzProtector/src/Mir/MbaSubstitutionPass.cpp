#include "Mir/MbaSubstitutionPass.h"
#include "Mir/NonLinearMbaEngine.h"
#include "Block/MirBlock.h"
#include "Builder/MirBuilderContext.h"
#include "Function/MirFunction.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionBuilder.h"
#include "Operand/MirOperandBuilder.h"
#include "Operand/MirOperands.h"
#include "Type/MirType.h"
#include <algorithm>
#include <sstream>

namespace EzProtector
{

namespace
{

bool isEligibleMbaInst(const MirInstruction *inst)
{
    if (!inst || inst->getOperandCount() != 3)
    {
        return false;
    }
    const auto op = inst->getOpCode();
    if (op != MirInstructionOpCode::ADD && op != MirInstructionOpCode::SUB && op != MirInstructionOpCode::XOR &&
        op != MirInstructionOpCode::AND && op != MirInstructionOpCode::OR)
    {
        return false;
    }
    const auto *dst = inst->getConstOperand(0);
    const auto *lhs = inst->getConstOperand(1);
    const auto *rhs = inst->getConstOperand(2);
    if (!dst || !lhs || !rhs)
    {
        return false;
    }
    auto *dstReg = dst->get<MirRegister>();
    auto *lhsReg = lhs->get<MirRegister>();
    auto *rhsReg = rhs->get<MirRegister>();
    if (!dstReg || !lhsReg || !rhsReg)
    {
        return false;
    }
    MirType *ty = dstReg->getMirType();
    if (!ty || ty->getKind() != MirTypeKind::Integer)
    {
        return false;
    }
    const size_t bits = ty->getTotalSizeInBits();
    if (bits != 8 && bits != 16 && bits != 32 && bits != 64)
    {
        return false;
    }
    return lhsReg->getMirType() == ty && rhsReg->getMirType() == ty;
}

} // namespace

ProtectionPassResult MbaSubstitutionPass::runOnMir(MirBuilderContext &mir, ProtectionContext &ctx)
{
    ProtectionPassResult result;
    result.executed = true;
    result.succeeded = true;

    const auto &policy = ctx.getPolicy();
    const uint32_t rounds = std::clamp(policy.obfuscation.mbaDepth, 1u, 3u);
    MirOperandBuilder opBuilder(&mir);

    size_t rewrittenCount = 0;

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

        size_t fnInstCount = 0;
        for (const auto *b : fn->getBlocks())
        {
            if (b)
            {
                fnInstCount += b->getInstrCount();
            }
        }
        const auto ruleOpt = policy.resolveRuleForSymbol(fn->getName());
        const bool forceVirt = ruleOpt && ruleOpt->virtualize;
        if (fnInstCount > 512 && !forceVirt)
        {
            continue;
        }
        // Cap total MBA rewrites per function so multi-round depth=3 (maximum profile)
        // cannot grow instruction counts exponentially on small functions.
        const size_t maxRewritesForFn = (fnInstCount > 64) ? 32 : 64;
        size_t fnRewrites = 0;

        MirBuilderContext::setActiveFunction(fn);
        DeterministicRng fnRng = ctx.getRng().deriveSubRng(std::string(getId()) + ":" + std::string(fn->getName()));

        for (uint32_t round = 0; round < rounds; ++round)
        {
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
                    if (isEligibleMbaInst(*instIt))
                    {
                        snapshot.push_back(*instIt);
                    }
                }

                for (MirInstruction *inst : snapshot)
                {
                    if (fnRewrites >= maxRewritesForFn)
                    {
                        break;
                    }
                    if (fnInstCount > 64 && !fnRng.nextBool(0.25))
                    {
                        continue;
                    }
                    auto *dst = inst->getOperand(0)->get<MirRegister>();
                    auto *a = inst->getOperand(1)->get<MirRegister>();
                    auto *b = inst->getOperand(2)->get<MirRegister>();
                    MirType *ty = dst->getMirType();
                    const size_t bits = ty->getTotalSizeInBits();
                    SourceReference *srcRef = inst->getSourceRef();

                    MirInstructionBuilder builder(&mir, inst, InsertionType::InsertBefore);
                    const auto op = inst->getOpCode();

                    if (policy.enableDebugInfo)
                    {
                        ctx.getDebugInfo().recordEvent({ std::string(getId()),
                                                         std::string(fn->getName()),
                                                         std::string(blk->getName()),
                                                         inst->getOpCodeName(),
                                                         "MBA round " + std::to_string(round + 1) });
                    }

                    if (ty->getKind() != MirTypeKind::Integer || (bits != 32 && bits != 64))
                    {
                        continue;
                    }
                    if (policy.obfuscation.enableNonLinearMba)
                    {
                        NonLinearMbaEngine::synthesizeBinary(
                            builder,
                            opBuilder,
                            static_cast<uint32_t>(op),
                            dst,
                            a,
                            b,
                            ty,
                            mir.getTypeTable(),
                            srcRef,
                            fnRng,
                            policy.obfuscation.mbaPolyDegree >= 2,
                            policy.obfuscation.enableMixedWidthMba,
                            rounds);
                        inst->eraseFromOwner();
                        ++rewrittenCount;
                        ++fnRewrites;
                        continue;
                    }

                    if (op == MirInstructionOpCode::ADD)
                    {
                        if (fnRng.nextRange(2) == 0)
                        {
                            // (a ^ b) + ((a & b) << 1)
                            auto *t1 = opBuilder.buildVReg(ty);
                            auto *t2 = opBuilder.buildVReg(ty);
                            auto *t3 = opBuilder.buildVReg(ty);
                            auto *one = opBuilder.buildInt(ty, FlexInt(uint64_t{ 1 }, bits));
                            builder.build(MirInstructionOpCode::XOR, nullptr, { t1, a, b });
                            builder.build(MirInstructionOpCode::AND, nullptr, { t2, a, b });
                            builder.build(MirInstructionOpCode::SHL, nullptr, { t3, t2, one });
                            builder.build(MirInstructionOpCode::ADD, nullptr, { dst, t1, t3 });
                        }
                        else
                        {
                            // (a | b) + (a & b)
                            auto *t1 = opBuilder.buildVReg(ty);
                            auto *t2 = opBuilder.buildVReg(ty);
                            builder.build(MirInstructionOpCode::OR, nullptr, { t1, a, b });
                            builder.build(MirInstructionOpCode::AND, nullptr, { t2, a, b });
                            builder.build(MirInstructionOpCode::ADD, nullptr, { dst, t1, t2 });
                        }
                    }
                    else if (op == MirInstructionOpCode::SUB)
                    {
                        if (fnRng.nextRange(2) == 0)
                        {
                            // (a ^ b) - (((~a) & b) << 1)
                            auto *t1 = opBuilder.buildVReg(ty);
                            auto *t2 = opBuilder.buildVReg(ty);
                            auto *t3 = opBuilder.buildVReg(ty);
                            auto *t4 = opBuilder.buildVReg(ty);
                            auto *one = opBuilder.buildInt(ty, FlexInt(uint64_t{ 1 }, bits));
                            builder.build(MirInstructionOpCode::XOR, nullptr, { t1, a, b });
                            builder.build(MirInstructionOpCode::NOT, nullptr, { t2, a });
                            builder.build(MirInstructionOpCode::AND, nullptr, { t3, t2, b });
                            builder.build(MirInstructionOpCode::SHL, nullptr, { t4, t3, one });
                            builder.build(MirInstructionOpCode::SUB, nullptr, { dst, t1, t4 });
                        }
                        else
                        {
                            // (a + (~b)) + 1
                            auto *t1 = opBuilder.buildVReg(ty);
                            auto *t2 = opBuilder.buildVReg(ty);
                            auto *one = opBuilder.buildInt(ty, FlexInt(uint64_t{ 1 }, bits));
                            builder.build(MirInstructionOpCode::NOT, nullptr, { t1, b });
                            builder.build(MirInstructionOpCode::ADD, nullptr, { t2, a, t1 });
                            builder.build(MirInstructionOpCode::ADD, nullptr, { dst, t2, one });
                        }
                    }
                    else if (op == MirInstructionOpCode::XOR)
                    {
                        if (fnRng.nextRange(2) == 0)
                        {
                            // (a | b) - (a & b)
                            auto *t1 = opBuilder.buildVReg(ty);
                            auto *t2 = opBuilder.buildVReg(ty);
                            builder.build(MirInstructionOpCode::OR, nullptr, { t1, a, b });
                            builder.build(MirInstructionOpCode::AND, nullptr, { t2, a, b });
                            builder.build(MirInstructionOpCode::SUB, nullptr, { dst, t1, t2 });
                        }
                        else
                        {
                            // (a + b) - ((a & b) << 1)
                            auto *t1 = opBuilder.buildVReg(ty);
                            auto *t2 = opBuilder.buildVReg(ty);
                            auto *t3 = opBuilder.buildVReg(ty);
                            auto *one = opBuilder.buildInt(ty, FlexInt(uint64_t{ 1 }, bits));
                            builder.build(MirInstructionOpCode::ADD, nullptr, { t1, a, b });
                            builder.build(MirInstructionOpCode::AND, nullptr, { t2, a, b });
                            builder.build(MirInstructionOpCode::SHL, nullptr, { t3, t2, one });
                            builder.build(MirInstructionOpCode::SUB, nullptr, { dst, t1, t3 });
                        }
                    }
                    else if (op == MirInstructionOpCode::AND)
                    {
                        // (a + b) - (a | b)
                        auto *t1 = opBuilder.buildVReg(ty);
                        auto *t2 = opBuilder.buildVReg(ty);
                        builder.build(MirInstructionOpCode::ADD, nullptr, { t1, a, b });
                        builder.build(MirInstructionOpCode::OR, nullptr, { t2, a, b });
                        builder.build(MirInstructionOpCode::SUB, nullptr, { dst, t1, t2 });
                    }
                    else if (op == MirInstructionOpCode::OR)
                    {
                        // (a ^ b) + (a & b)
                        auto *t1 = opBuilder.buildVReg(ty);
                        auto *t2 = opBuilder.buildVReg(ty);
                        builder.build(MirInstructionOpCode::XOR, nullptr, { t1, a, b });
                        builder.build(MirInstructionOpCode::AND, nullptr, { t2, a, b });
                        builder.build(MirInstructionOpCode::ADD, nullptr, { dst, t1, t2 });
                    }

                    inst->eraseFromOwner();
                    ++rewrittenCount;
                }
            }
        }
    }
    MirBuilderContext::setActiveFunction(nullptr);

    result.modified = (rewrittenCount > 0);
    std::ostringstream oss;
    oss << "rewrote " << rewrittenCount << " instruction(s) across " << rounds << " MBA round(s)";
    result.summary = oss.str();
    return result;
}

} // namespace EzProtector
