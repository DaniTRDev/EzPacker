#include "Function/CallingConvDesc.h"
#include "Passes/MirTargetPeepholePass.h"
#include "Block/MirBlock.h"
#include "Builder/MirBuilderContext.h"
#include "Descriptors/TargetDesc.h"
#include "Diagnostics/DiagnosticCollector.h"
#include "FrameLowerer/MirFrameLowererPass.h"
#include "Function/MirFunction.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionBuilder.h"
#include "Instruction/MirTargetInstructionDesc.h"
#include "Operand/MirOperandBuilder.h"
#include "Operand/MirOperands.h"
#include "Operand/MirRegisterBank.h"
#include "Operand/MirRegisterClass.h"
#include "Printer/MirPrinter.h"
#include <algorithm>
#include <format>
#include <string_view>

namespace
{

MirRegisterBankKind classifyRegBank(const MirRegisterClass *cls)
{
    if (!cls || !cls->getBank())
    {
        return MirRegisterBankKind::Unknown;
    }
    return cls->getBank()->getKind();
}

bool sameRegBank(const MirRegisterClass *c1, const MirRegisterClass *c2)
{
    if (c1 == c2)
    {
        return c1 != nullptr;
    }
    if (!c1 || !c2)
    {
        return false;
    }
    if (c1->getBank() && c2->getBank())
    {
        return c1->getBank() == c2->getBank();
    }
    MirRegisterBankKind b1 = classifyRegBank(c1);
    MirRegisterBankKind b2 = classifyRegBank(c2);
    return b1 != MirRegisterBankKind::Unknown && b1 == b2;
}

bool regsAlias(const MirRegisterRef &a, const MirRegisterRef &b)
{
    if (a == b)
    {
        return true;
    }
    if (a.isPhysical() && b.isPhysical() && a.getId() == b.getId() &&
        (!a.getClass() || !b.getClass() || sameRegBank(a.getClass(), b.getClass())))
    {
        return true;
    }
    return false;
}

bool defsAliasReg(const std::pmr::vector<MirRegisterRef> &defs, const MirRegisterRef &reg)
{
    for (const auto &d : defs)
    {
        if (regsAlias(d, reg))
        {
            return true;
        }
    }
    return false;
}

size_t registerClassWidthBits(const MirRegisterClass *cls)
{
    return cls ? cls->getWidthBits() : 64;
}

bool isMoveInstruction(MirInstruction *inst, MirRegisterRef &dst, MirRegisterRef &src)
{
    if (!inst)
    {
        return false;
    }
    bool isMov = (inst->getOpCode() == MirInstructionOpCode::MOV) ||
                 (inst->getTargetDesc() &&
                  ((inst->getTargetDesc()->getTargetFlags() & MirInstructionFlags::IsMove) ||
                   (inst->getTargetDesc()->getName() &&
                    std::string_view(inst->getTargetDesc()->getName()) == "MV")));
    if (!isMov || inst->getOperandCount() < 2)
    {
        return false;
    }

    MirOperand *op0 = inst->getOperand(0);
    MirOperand *op1 = inst->getOperand(1);
    if (!op0 || !op1 || !op0->isOfType<MirRegister>() || !op1->isOfType<MirRegister>())
    {
        return false;
    }

    dst = op0->get<MirRegister>()->getRef();
    src = op1->get<MirRegister>()->getRef();
    return true;
}

bool isSameMemoryLocation(MirOperand *m1, MirOperand *m2)
{
    if (!m1 || !m2)
    {
        return false;
    }
    if (m1->getType() != m2->getType())
    {
        return false;
    }

    if (m1->isOfType<MirReference>())
    {
        auto *r1 = m1->get<MirReference>();
        auto *r2 = m2->get<MirReference>();
        return r1->getRefType() == r2->getRefType() &&
               r1->getRefId() == r2->getRefId() &&
               r1->getOffset() == r2->getOffset();
    }

    if (m1->isOfType<MirMemory>())
    {
        auto *mem1 = m1->get<MirMemory>();
        auto *mem2 = m2->get<MirMemory>();
        if (!mem1->getBase() || !mem2->getBase())
        {
            return false;
        }
        if (mem1->getBase()->getRef() != mem2->getBase()->getRef())
        {
            return false;
        }

        bool index1Has = (mem1->getIndex() != nullptr);
        bool index2Has = (mem2->getIndex() != nullptr);
        if (index1Has != index2Has)
        {
            return false;
        }
        if (index1Has)
        {
            if (mem1->getIndex()->getRef() != mem2->getIndex()->getRef())
            {
                return false;
            }
            if (mem1->getScale() != mem2->getScale())
            {
                return false;
            }
        }

        auto *d1 = mem1->getDisplacement();
        auto *d2 = mem2->getDisplacement();
        if (d1 && d2)
        {
            if (d1->getValue() != d2->getValue())
            {
                return false;
            }
        }
        else if (d1 != d2)
        {
            return false;
        }
        return true;
    }
    return false;
}

bool extractLoad(MirInstruction *inst, MirOperand *&memOp, MirRegisterRef &dstReg)
{
    if (!inst)
    {
        return false;
    }
    bool isLd = (inst->getOpCode() == MirInstructionOpCode::LOAD) ||
                (inst->getTargetDesc() &&
                 (inst->getTargetDesc()->getTargetFlags() & MirInstructionFlags::ReadsMemory));
    if (!isLd)
    {
        return false;
    }

    memOp = nullptr;
    bool foundReg = false;
    for (size_t i = 0; i < inst->getOperandCount(); ++i)
    {
        MirOperand *op = inst->getOperand(i);
        if (op && (op->isOfType<MirMemory>() || op->isOfType<MirReference>()))
        {
            memOp = op;
        }
        else if (op && op->isOfType<MirRegister>() && !foundReg)
        {
            dstReg = op->get<MirRegister>()->getRef();
            foundReg = true;
        }
    }
    return memOp != nullptr && foundReg;
}

bool extractStore(MirInstruction *inst, MirOperand *&memOp, MirRegisterRef &srcReg)
{
    if (!inst)
    {
        return false;
    }
    bool isSt = (inst->getOpCode() == MirInstructionOpCode::STORE) ||
                (inst->getTargetDesc() &&
                 (inst->getTargetDesc()->getTargetFlags() & MirInstructionFlags::WritesMemory));
    if (!isSt)
    {
        return false;
    }

    memOp = nullptr;
    bool foundReg = false;
    for (size_t i = 0; i < inst->getOperandCount(); ++i)
    {
        MirOperand *op = inst->getOperand(i);
        if (op && (op->isOfType<MirMemory>() || op->isOfType<MirReference>()))
        {
            memOp = op;
        }
        else if (op && op->isOfType<MirRegister>())
        {
            srcReg = op->get<MirRegister>()->getRef();
            foundReg = true;
        }
    }
    return memOp != nullptr && foundReg;
}

void collectMemoryRegisters(MirOperand *memOp, std::vector<MirRegisterRef> &regs)
{
    if (!memOp)
    {
        return;
    }
    if (memOp->isOfType<MirMemory>())
    {
        auto *mem = memOp->get<MirMemory>();
        if (mem->getBase())
        {
            regs.push_back(mem->getBase()->getRef());
        }
        if (mem->getIndex())
        {
            regs.push_back(mem->getIndex()->getRef());
        }
    }
}

} // namespace

MirTargetPeepholePass::MirTargetPeepholePass(MirBuilderContext *ctx, TargetDesc *targetDesc) :
    m_ctx(ctx), m_targetDesc(targetDesc)
{
}

const char *MirTargetPeepholePass::getName() const
{
    return "TargetPeepholePass";
}

MirPassIterationPlace MirTargetPeepholePass::getIterationPlace() const
{
    return MirPassIterationPlace::Function;
}

std::vector<std::type_index> MirTargetPeepholePass::getDependencies() const
{
    return { std::type_index(typeid(MirFrameLowererPass)) };
}

void MirTargetPeepholePass::reset()
{
    m_metrics = MirTargetPeepholeMetrics{};
}

MirPassResult MirTargetPeepholePass::run(IntrusiveLinkedList<MirFunction>::const_iterator it,
                                        MirPassManager *passManager)
{
    (void)passManager;
    MirFunction *func = *it;
    if (!func || !m_ctx)
    {
        return { .m_modifiedMir = false, .m_executed = true, .m_succeeded = false };
    }

    bool modified = false;
    constexpr size_t maxIterations = 16;
    size_t iteration = 0;
    bool blockChanged = true;

    while (blockChanged && iteration < maxIterations)
    {
        blockChanged = false;
        iteration++;

        for (MirBlock *block : func->getBlocks())
        {
            if (optimizeBlock(block))
            {
                blockChanged = true;
                modified = true;
            }
        }
    }

    if (modified && m_ctx->getDiagCollector()->isDiagEnabledForType(Diag_Trace))
    {
        auto log = m_ctx->getDiagCollector()->builder(Diag_Trace, getName());
        log << std::format("Target peephole pass completed on {}: {} self-moves, {} reciprocal moves, "
                           "{} redundant jumps, {} zero identities, {} spill reloads, {} redundant loads, "
                           "{} dead stores eliminated.",
                           func->getName(),
                           m_metrics.m_selfMovesEliminated,
                           m_metrics.m_reciprocalMovesEliminated,
                           m_metrics.m_redundantJumpsEliminated,
                           m_metrics.m_zeroIdentitiesEliminated,
                           m_metrics.m_spillReloadsForwarded,
                           m_metrics.m_redundantLoadsEliminated,
                           m_metrics.m_deadStoresEliminated);
    }

    return { .m_modifiedMir = modified, .m_executed = true, .m_succeeded = true };
}

bool MirTargetPeepholePass::optimizeBlock(MirBlock *block)
{
    if (!block)
    {
        return false;
    }

    bool changed = false;
    auto &instructions = block->getInstructions();

    for (auto it = instructions.begin(); it != instructions.end();)
    {
        MirInstruction *inst = *it;
        ++it;

        if (tryEliminateSelfMove(inst, block))
        {
            changed = true;
            continue;
        }

        if (tryEliminateReciprocalMove(inst, block))
        {
            changed = true;
            continue;
        }

        if (tryEliminateAdjacentJump(inst, block))
        {
            changed = true;
            continue;
        }

        if (tryEliminateZeroIdentity(inst, block))
        {
            changed = true;
            continue;
        }

        if (tryOptimizeMemoryAccesses(inst, block))
        {
            changed = true;
            continue;
        }

        if (tryPropagateCopy(inst, block))
        {
            changed = true;
        }

        if (tryEliminateDeadWrite(inst, block))
        {
            changed = true;
            continue;
        }
    }

    return changed;
}

bool MirTargetPeepholePass::tryEliminateSelfMove(MirInstruction *inst, MirBlock *block)
{
    (void)block;

    // RISC-V ADDI64ri rd, rs1, 0 where rd == rs1 (including cross-class GPR32/GPR64 physical
    // match) or ADDI64ri zero, zero, 0 (nop). Note: never eliminate ADDI32ri rd, rd, 0 (sext.w)!
    if (inst && inst->getTargetDesc() && inst->getTargetDesc()->getName() &&
        std::string_view(inst->getTargetDesc()->getName()) == "ADDI64ri" && inst->getOperandCount() >= 3)
    {
        MirOperand *op0 = inst->getOperand(0);
        MirOperand *op1 = inst->getOperand(1);
        MirOperand *op2 = inst->getOperand(2);
        if (op0 && op1 && op2 && op0->isOfType<MirRegister>() && op1->isOfType<MirRegister>() &&
            op2->isOfType<MirInteger>() && op2->get<MirInteger>()->getValue().isZero())
        {
            MirRegister *r0 = op0->get<MirRegister>();
            MirRegister *r1 = op1->get<MirRegister>();
            MirRegisterRef dstRef = r0->getRef();
            MirRegisterRef srcRef = r1->getRef();
            bool sameReg = (dstRef == srcRef) ||
                           (dstRef.isPhysical() && srcRef.isPhysical() && dstRef.getId() == srcRef.getId() &&
                            sameRegBank(dstRef.getClass(), srcRef.getClass()));
            bool deadZeroWrite = (r0->isPhysical() && r0->getRegId() == 0 && r0->getName() == "zero");
            if (sameReg || deadZeroWrite)
            {
                MirInstructionBuilder(m_ctx, inst, InsertionType::InsertBefore).erase(inst);
                m_metrics.m_selfMovesEliminated++;
                return true;
            }
        }
    }

    MirRegisterRef dst, src;
    if (!isMoveInstruction(inst, dst, src))
    {
        return false;
    }

    // Preserve x86-64 MOV32rr because `mov %reg32, %reg32` zeroes the upper 32 bits
    // of the 64-bit GPR and is used for 32->64 zero-extension.
    if (inst->getTargetDesc() &&
        ((inst->getTargetDesc()->getTargetFlags() & MirInstructionFlags::ZeroesUpperBits) ||
         (inst->getTargetDesc()->getName() &&
          std::string_view(inst->getTargetDesc()->getName()) == "MOV32rr")))
    {
        return false;
    }

    bool isSelfMove = (dst == src);
    if (!isSelfMove && dst.isPhysical() && src.isPhysical() && dst.getId() == src.getId() &&
        sameRegBank(dst.getClass(), src.getClass()))
    {
        isSelfMove = true;
    }

    if (isSelfMove)
    {
        MirInstructionBuilder(m_ctx, inst, InsertionType::InsertBefore).erase(inst);
        m_metrics.m_selfMovesEliminated++;
        return true;
    }
    return false;
}

bool MirTargetPeepholePass::tryEliminateReciprocalMove(MirInstruction *inst, MirBlock *block)
{
    (void)block;
    MirRegisterRef dst1, src1;
    if (!isMoveInstruction(inst, dst1, src1))
    {
        return false;
    }

    if (inst->getTargetDesc() &&
        ((inst->getTargetDesc()->getTargetFlags() & MirInstructionFlags::ZeroesUpperBits) ||
         (inst->getTargetDesc()->getName() &&
          std::string_view(inst->getTargetDesc()->getName()) == "MOV32rr")))
    {
        return false;
    }

    for (MirInstruction *cur = inst->getNext(); cur != nullptr; cur = cur->getNext())
    {
        MirRegisterRef dst2, src2;
        if (isMoveInstruction(cur, dst2, src2))
        {
            if (inst->getTargetDesc() == cur->getTargetDesc() && dst2 == src1 && src2 == dst1)
            {
                MirInstructionBuilder(m_ctx, cur, InsertionType::InsertBefore).erase(cur);
                m_metrics.m_reciprocalMovesEliminated++;
                return true;
            }
        }

        std::pmr::vector<MirRegisterRef> defs(m_ctx->getGlobalAllocator());
        cur->getDefinedRegisters(defs);
        if (defsAliasReg(defs, dst1) || defsAliasReg(defs, src1))
        {
            break;
        }

        bool hasImplicitRegDef = false;
        if (cur->getTargetDesc() && cur->getTargetDesc()->getName())
        {
            std::string_view curName(cur->getTargetDesc()->getName());
            if (curName == "IDIV32r" || curName == "IDIV64r" ||
                curName == "DIV32r" || curName == "DIV64r" ||
                curName == "MUL32r" || curName == "MUL64r" ||
                curName == "IMUL32r" || curName == "IMUL64r" ||
                curName == "CDQ" || curName == "CQO" || curName == "CWD" ||
                curName == "CBW" || curName == "CWDE" || curName == "CDQE" ||
                curName == "SYSCALL" || curName == "CPUID" || curName == "RDTSC")
            {
                hasImplicitRegDef = true;
            }
        }

        bool isBarrier = hasImplicitRegDef ||
                         (cur->getOpCode() == MirInstructionOpCode::CALL) ||
                         (cur->getTargetDesc() &&
                          (cur->getTargetDesc()->getTargetFlags() &
                           (MirInstructionFlags::IsCall | MirInstructionFlags::IsTerminator)));
        if (isBarrier)
        {
            break;
        }
    }

    return false;
}

bool MirTargetPeepholePass::tryEliminateAdjacentJump(MirInstruction *inst, MirBlock *block)
{
    if (!block || !block->getNext() || !inst || inst->getNext() != nullptr)
    {
        return false;
    }

    bool isGenericJmp = (inst->getOpCode() == MirInstructionOpCode::JMP);
    MirInstructionFlags tFlags = inst->getTargetDesc() ? inst->getTargetDesc()->getTargetFlags() : MirInstructionFlags::None;
    bool isTargetBranch = (inst->getTargetDesc() != nullptr) &&
                          (tFlags & MirInstructionFlags::IsBranch);

    if (!isGenericJmp && !isTargetBranch)
    {
        return false;
    }

    // Never eliminate conditional branches (x86 Jcc reads CPU flags; RISC-V Bcc has 3 operands).
    if (tFlags & MirInstructionFlags::ReadsCPUFlags)
    {
        return false;
    }

    MirReference *targetRef = nullptr;
    if (isGenericJmp || inst->getOperandCount() == 1)
    {
        if (inst->getOperandCount() == 1 && inst->getOperand(0) && inst->getOperand(0)->isOfType<MirReference>())
        {
            targetRef = inst->getOperand(0)->get<MirReference>();
        }
    }
    else if (inst->getOperandCount() == 2)
    {
        // RISC-V unconditional jump: JAL zero, target
        MirOperand *op0 = inst->getOperand(0);
        MirOperand *op1 = inst->getOperand(1);
        if (op0 && op0->isOfType<MirRegister>() && op1 && op1->isOfType<MirReference>())
        {
            auto *reg = op0->get<MirRegister>();
            if (reg->isPhysical() && reg->getRegId() == 0 && reg->getName() == "zero")
            {
                targetRef = op1->get<MirReference>();
            }
        }
    }

    if (!targetRef || !targetRef->isBlock())
    {
        return false;
    }

    auto isFallthroughBlock = [block](MirId id) -> bool
    {
        for (MirBlock *ft = block->getNext(); ft != nullptr; ft = ft->getNext())
        {
            if (ft->getId() == id)
            {
                return true;
            }
            if (!ft->getInstructions().empty())
            {
                break;
            }
        }
        return false;
    };

    // 1. Direct fallthrough jump elimination: JMP/JAL zero, L_next -> erase.
    if (isFallthroughBlock(targetRef->getRefId()))
    {
        MirInstructionBuilder(m_ctx, inst, InsertionType::InsertBefore).erase(inst);
        m_metrics.m_redundantJumpsEliminated++;
        return true;
    }

    // 2. Conditional branch inversion over fallthrough:
    //    `Bcc L_next; J L_other; L_next:` -> `B(!cc) L_other; L_next:` (both x86-64 and RISC-V).
    MirInstruction *prev = inst->getPrev();
    if (prev && prev->getTargetDesc() && prev->getTargetDesc()->getName() && m_targetDesc)
    {
        std::string_view pName(prev->getTargetDesc()->getName());
        std::string_view invName;
        bool isRiscvBcc = false;
        bool isX86Jcc = false;

        if (pName == "BEQ")       { invName = "BNE";  isRiscvBcc = true; }
        else if (pName == "BNE")  { invName = "BEQ";  isRiscvBcc = true; }
        else if (pName == "BLT")  { invName = "BGE";  isRiscvBcc = true; }
        else if (pName == "BGE")  { invName = "BLT";  isRiscvBcc = true; }
        else if (pName == "BLTU") { invName = "BGEU"; isRiscvBcc = true; }
        else if (pName == "BGEU") { invName = "BLTU"; isRiscvBcc = true; }
        else if (pName == "JE")   { invName = "JNE";  isX86Jcc = true; }
        else if (pName == "JNE")  { invName = "JE";   isX86Jcc = true; }
        else if (pName == "JL")   { invName = "JGE";  isX86Jcc = true; }
        else if (pName == "JGE")  { invName = "JL";   isX86Jcc = true; }
        else if (pName == "JLE")  { invName = "JG";   isX86Jcc = true; }
        else if (pName == "JG")   { invName = "JLE";  isX86Jcc = true; }
        else if (pName == "JB")   { invName = "JAE";  isX86Jcc = true; }
        else if (pName == "JAE")  { invName = "JB";   isX86Jcc = true; }
        else if (pName == "JBE")  { invName = "JA";   isX86Jcc = true; }
        else if (pName == "JA")   { invName = "JBE";  isX86Jcc = true; }

        if (isRiscvBcc && prev->getOperandCount() == 3 &&
            prev->getOperand(2) && prev->getOperand(2)->isOfType<MirReference>())
        {
            auto *brRef = prev->getOperand(2)->get<MirReference>();
            if (brRef && brRef->isBlock() && isFallthroughBlock(brRef->getRefId()))
            {
                if (const MirTargetInstructionDesc *invDesc = m_targetDesc->findInstructionDesc(invName))
                {
                    MirInstructionBuilder ib(m_ctx, prev, InsertionType::InsertBefore);
                    ib.buildTarget(invDesc, prev->getSourceRef(),
                                   { prev->getOperand(0), prev->getOperand(1), targetRef });
                    ib.erase(prev);
                    ib.erase(inst);
                    m_metrics.m_redundantJumpsEliminated++;
                    return true;
                }
            }
        }
        else if (isX86Jcc && prev->getOperandCount() == 1 &&
                 prev->getOperand(0) && prev->getOperand(0)->isOfType<MirReference>())
        {
            // Never invert float UCOMIS* branches (NaN sets PF=1, so inverted condition is not equivalent).
            bool afterFloatCmp = false;
            if (MirInstruction *flagDef = prev->getPrev(); flagDef && flagDef->getTargetDesc())
            {
                if (flagDef->getTargetDesc()->getTargetFlags() & MirInstructionFlags::SetsUnorderedFloatFlags)
                {
                    afterFloatCmp = true;
                }
                else if (flagDef->getTargetDesc()->getName())
                {
                    std::string_view fName(flagDef->getTargetDesc()->getName());
                    if (fName == "UCOMISS" || fName == "UCOMISD")
                    {
                        afterFloatCmp = true;
                    }
                }
            }
            auto *brRef = prev->getOperand(0)->get<MirReference>();
            if (!afterFloatCmp && brRef && brRef->isBlock() && isFallthroughBlock(brRef->getRefId()))
            {
                if (const MirTargetInstructionDesc *invDesc = m_targetDesc->findInstructionDesc(invName))
                {
                    MirInstructionBuilder ib(m_ctx, prev, InsertionType::InsertBefore);
                    ib.buildTarget(invDesc, prev->getSourceRef(), { targetRef });
                    ib.erase(prev);
                    ib.erase(inst);
                    m_metrics.m_redundantJumpsEliminated++;
                    return true;
                }
            }
        }
    }

    return false;
}

bool MirTargetPeepholePass::tryEliminateZeroIdentity(MirInstruction *inst, MirBlock *block)
{
    (void)block;
    if (inst->getOperandCount() < 3)
    {
        return false;
    }

    MirOperand *op0 = inst->getOperand(0);
    MirOperand *op1 = inst->getOperand(1);
    MirOperand *op2 = inst->getOperand(2);

    if (!op0 || !op1 || !op2 || !op0->isOfType<MirRegister>() || !op1->isOfType<MirRegister>() ||
        !op2->isOfType<MirInteger>())
    {
        return false;
    }

    MirRegisterRef dst = op0->get<MirRegister>()->getRef();
    MirRegisterRef src = op1->get<MirRegister>()->getRef();
    if (dst != src)
    {
        return false;
    }

    if (!op2->get<MirInteger>()->getValue().isZero())
    {
        return false;
    }

    std::string name;
    if (inst->getTargetDesc())
    {
        name = inst->getTargetDesc()->getName();
    }
    else
    {
        name = inst->getOpCodeName();
    }
    std::transform(name.begin(), name.end(), name.begin(), ::tolower);

    // Sign-extending forms rewrite the destination's upper bits even when the source equals it and the
    // immediate is zero (e.g. RISC-V ADDI32ri / addiw / sext.w sign-extends bit 31 to 64 bits), so
    // identity elimination must leave them alone. The flag marks such instructions in their target
    // descriptors instead of special-casing names here.
    if (inst->getTargetDesc() &&
        (inst->getTargetDesc()->getTargetFlags() & MirInstructionFlags::IsSignExtending))
    {
        return false;
    }

    bool isIdentityOp = (name.find("add") != std::string::npos) ||
                        (name.find("sub") != std::string::npos) ||
                        (name.find("or") != std::string::npos) ||
                        (name.find("xor") != std::string::npos) ||
                        (name.find("shl") != std::string::npos) ||
                        (name.find("shr") != std::string::npos);

    if (!isIdentityOp)
    {
        return false;
    }

    if (inst->getTargetDesc() &&
        (inst->getTargetDesc()->getTargetFlags() & MirInstructionFlags::WritesCPUFlags))
    {
        return false;
    }

    MirInstructionBuilder(m_ctx, inst, InsertionType::InsertBefore).erase(inst);
    m_metrics.m_zeroIdentitiesEliminated++;
    return true;
}

bool MirTargetPeepholePass::tryOptimizeMemoryAccesses(MirInstruction *inst, MirBlock *block)
{
    (void)block;
    MirOperand *mem1 = nullptr;
    MirRegisterRef reg1;

    bool isSt = extractStore(inst, mem1, reg1);
    bool isLd = !isSt && extractLoad(inst, mem1, reg1);

    if (!isSt && !isLd)
    {
        return false;
    }

    auto memWidthBytes = [](const MirInstruction *m) -> size_t
    {
        if (!m)
        {
            return 0;
        }
        for (size_t i = 0; i < m->getOperandCount(); ++i)
        {
            if (const MirOperand *op = m->getOperand(i); op && op->isOfType<MirMemory>())
            {
                if (const MirType *ty = op->getMirType())
                {
                    const size_t bits = ty->getTotalSizeInBits();
                    if (bits >= 8 && (bits % 8) == 0)
                    {
                        return bits / 8;
                    }
                }
            }
        }
        if (!m->getTargetDesc() || !m->getTargetDesc()->getName())
        {
            return 0;
        }
        std::string_view name(m->getTargetDesc()->getName());
        if (name == "STORE8" || name == "LOAD8")
            return 1;
        if (name == "STORE16" || name == "LOAD16")
            return 2;
        if (name == "STORE32" || name == "LOAD32")
            return 4;
        if (name == "STORE64" || name == "LOAD64")
            return 8;
        return 0;
    };

    const size_t w1 = memWidthBytes(inst);
    if (w1 == 0)
    {
        return false;
    }

    std::vector<MirRegisterRef> addressRegs;
    collectMemoryRegisters(mem1, addressRegs);

    if (isSt)
    {
        // Case A: Store followed by load to same address with same register (forwarding)
        // Case B: Store followed by store to same address (dead store)
        std::pmr::vector<MirRegisterRef> defs(m_ctx->getGlobalAllocator());
        bool canForward = true;
        for (MirInstruction *cur = inst->getNext(); cur != nullptr; cur = cur->getNext())
        {
            MirOperand *mem2 = nullptr;
            MirRegisterRef reg2;

            if (extractLoad(cur, mem2, reg2))
            {
                if (canForward && memWidthBytes(cur) == w1 && isSameMemoryLocation(mem1, mem2))
                {
                    if (reg1 == reg2)
                    {
                        // Reload of value already in reg2
                        MirInstructionBuilder(m_ctx, cur, InsertionType::InsertBefore).erase(cur);
                        m_metrics.m_spillReloadsForwarded++;
                        return true;
                    }
                    MirInstructionFlags curFlags = cur->getTargetDesc()
                                                           ? cur->getTargetDesc()->getTargetFlags()
                                                           : cur->getFlags();
                    if (reg1.getClass() != nullptr && reg1.getClass() == reg2.getClass() &&
                        w1 * 8 == registerClassWidthBits(reg2.getClass()) &&
                        !(curFlags & MirInstructionFlags::IsSignExtending))
                    {
                        if (const MirTargetInstructionDesc *movDesc =
                                    m_targetDesc ? m_targetDesc->getRegMoveInstructionDesc(reg2.getClass()) : nullptr)
                        {
                            MirOperand *dstOp = nullptr;
                            for (size_t i = 0; i < cur->getOperandCount(); ++i)
                            {
                                if (auto *op = cur->getOperand(i); op && op->isOfType<MirRegister>())
                                {
                                    dstOp = op;
                                    break;
                                }
                            }
                            MirOperand *srcOp = nullptr;
                            for (size_t i = 0; i < inst->getOperandCount(); ++i)
                            {
                                if (auto *op = inst->getOperand(i);
                                    op && op->isOfType<MirRegister>() && op->get<MirRegister>()->getRef() == reg1)
                                {
                                    srcOp = op;
                                }
                            }
                            if (dstOp && srcOp)
                            {
                                MirInstructionBuilder ib(m_ctx, cur, InsertionType::InsertBefore);
                                ib.buildTarget(movDesc, cur->getSourceRef(), { dstOp, srcOp });
                                ib.erase(cur);
                                m_metrics.m_spillReloadsForwarded++;
                                return true;
                            }
                        }
                    }
                }
            }
            else if (extractStore(cur, mem2, reg2))
            {
                if (memWidthBytes(cur) >= w1 && isSameMemoryLocation(mem1, mem2))
                {
                    // Overwritten without intervening read: inst is dead
                    MirInstructionBuilder(m_ctx, inst, InsertionType::InsertBefore).erase(inst);
                    m_metrics.m_deadStoresEliminated++;
                    return true;
                }
            }

            // Invalidation check
            defs.clear();
            cur->getDefinedRegisters(defs);

            // If reg1 is clobbered, store value is no longer available for forwarding,
            // but a subsequent store to the same location can still make inst dead.
            if (defsAliasReg(defs, reg1))
            {
                canForward = false;
            }

            // If base or index is clobbered, address is no longer identical
            bool addrClobbered = false;
            for (const auto &areg : addressRegs)
            {
                if (defsAliasReg(defs, areg))
                {
                    addrClobbered = true;
                    break;
                }
            }
            if (addrClobbered)
            {
                break;
            }

            // Memory clobber (readsMem may alias mem1, making inst live)
            bool readsMem = (cur->getOpCode() == MirInstructionOpCode::LOAD) ||
                            (cur->getTargetDesc() &&
                             (cur->getTargetDesc()->getTargetFlags() & MirInstructionFlags::ReadsMemory));
            bool writesMem = (cur->getOpCode() == MirInstructionOpCode::STORE) ||
                             (cur->getTargetDesc() &&
                              (cur->getTargetDesc()->getTargetFlags() & MirInstructionFlags::WritesMemory));
            bool isCall = (cur->getOpCode() == MirInstructionOpCode::CALL) ||
                          (cur->getTargetDesc() &&
                           (cur->getTargetDesc()->getTargetFlags() & MirInstructionFlags::IsCall));
            if (readsMem || writesMem || isCall)
            {
                break;
            }
        }
    }
    else if (isLd)
    {
        // If this load overwrites one of its own address registers (e.g. pointer chasing
        // `mov (%rcx), %rcx`), the address no longer refers to the same memory location
        // after `inst`, so subsequent loads with the same syntax are NOT redundant.
        std::pmr::vector<MirRegisterRef> instDefs(m_ctx->getGlobalAllocator());
        inst->getDefinedRegisters(instDefs);
        for (const auto &areg : addressRegs)
        {
            if (defsAliasReg(instDefs, areg))
            {
                return false;
            }
        }

        // Case C: Consecutive reloads from same address
        for (MirInstruction *cur = inst->getNext(); cur != nullptr; cur = cur->getNext())
        {
            MirOperand *mem2 = nullptr;
            MirRegisterRef reg2;

            if (extractLoad(cur, mem2, reg2))
            {
                if (cur->getTargetDesc() == inst->getTargetDesc() && memWidthBytes(cur) == w1 &&
                    isSameMemoryLocation(mem1, mem2))
                {
                    if (reg1 == reg2)
                    {
                        MirInstructionBuilder(m_ctx, cur, InsertionType::InsertBefore).erase(cur);
                        m_metrics.m_redundantLoadsEliminated++;
                        return true;
                    }
                    if (reg1.getClass() != nullptr && reg1.getClass() == reg2.getClass())
                    {
                        if (const MirTargetInstructionDesc *movDesc =
                                    m_targetDesc ? m_targetDesc->getRegMoveInstructionDesc(reg2.getClass()) : nullptr)
                        {
                            MirOperand *dstOp = nullptr;
                            for (size_t i = 0; i < cur->getOperandCount(); ++i)
                            {
                                if (auto *op = cur->getOperand(i); op && op->isOfType<MirRegister>())
                                {
                                    dstOp = op;
                                    break;
                                }
                            }
                            MirOperand *srcOp = nullptr;
                            for (size_t i = 0; i < inst->getOperandCount(); ++i)
                            {
                                if (auto *op = inst->getOperand(i);
                                    op && op->isOfType<MirRegister>() && op->get<MirRegister>()->getRef() == reg1)
                                {
                                    srcOp = op;
                                    break;
                                }
                            }
                            if (dstOp && srcOp)
                            {
                                MirInstructionBuilder ib(m_ctx, cur, InsertionType::InsertBefore);
                                ib.buildTarget(movDesc, cur->getSourceRef(), { dstOp, srcOp });
                                ib.erase(cur);
                                m_metrics.m_redundantLoadsEliminated++;
                                return true;
                            }
                        }
                    }
                }
            }

            std::pmr::vector<MirRegisterRef> defs(m_ctx->getGlobalAllocator());
            cur->getDefinedRegisters(defs);

            if (defsAliasReg(defs, reg1))
            {
                break;
            }

            bool addrClobbered = false;
            for (const auto &areg : addressRegs)
            {
                if (defsAliasReg(defs, areg))
                {
                    addrClobbered = true;
                    break;
                }
            }
            if (addrClobbered)
            {
                break;
            }

            bool writesMem = (cur->getOpCode() == MirInstructionOpCode::STORE) ||
                             (cur->getTargetDesc() &&
                              (cur->getTargetDesc()->getTargetFlags() & MirInstructionFlags::WritesMemory));
            bool isCall = (cur->getOpCode() == MirInstructionOpCode::CALL) ||
                          (cur->getTargetDesc() &&
                           (cur->getTargetDesc()->getTargetFlags() & MirInstructionFlags::IsCall));
            if (writesMem || isCall)
            {
                break;
            }
        }
    }

    return false;
}

bool MirTargetPeepholePass::tryPropagateCopy(MirInstruction *inst, MirBlock *block)
{
    MirRegisterRef dst;
    MirRegisterRef src;
    if (!isMoveInstruction(inst, dst, src))
    {
        return false;
    }
    if (!dst.isPhysical() || !src.isPhysical() || regsAlias(dst, src) || dst.getClass() != src.getClass())
    {
        return false;
    }

    MirFunction *func = block ? block->getOwner() : nullptr;
    CallingConvDesc *cc = func ? func->getCallingConv() : nullptr;
    if (cc)
    {
        MirRegisterRef sp = cc->getStackPointerReg();
        MirRegisterRef fp = cc->getFramePointerReg();
        if (regsAlias(dst, sp) || regsAlias(dst, fp) || regsAlias(src, sp) || regsAlias(src, fp))
        {
            return false;
        }
    }

    auto &instructions = block->getInstructions();
    auto it = std::find(instructions.begin(), instructions.end(), inst);
    if (it == instructions.end())
    {
        return false;
    }
    ++it;

    bool propagated = false;
    MirOperandBuilder ob(m_ctx);
    constexpr size_t kMaxWindow = 16;
    size_t steps = 0;

    for (; it != instructions.end() && steps < kMaxWindow; ++it, ++steps)
    {
        MirInstruction *cur = *it;
        if (!cur || cur->isErased())
        {
            continue;
        }

        const MirTargetInstructionDesc *desc = cur->getTargetDesc();
        if (!desc)
        {
            break;
        }

        const MirInstructionFlags flags = desc->getTargetFlags();
        if ((flags & MirInstructionFlags::IsCall) || (flags & MirInstructionFlags::IsReturn) ||
            (flags & MirInstructionFlags::IsTerminator))
        {
            break;
        }

        if (!desc->getImplicitUses().empty())
        {
            break;
        }

        // Stop if cur defines dst (including two-address in-place ops) or clobbers src.
        std::pmr::vector<MirRegisterRef> defs;
        cur->getDefinedRegisters(defs);
        if (defsAliasReg(defs, dst) || defsAliasReg(defs, src))
        {
            break;
        }

        const size_t nOps = cur->getOperandCount();
        for (size_t i = 0; i < nOps; ++i)
        {
            MirOperand *op = cur->getOperand(i);
            if (!op || !op->isOfType<MirRegister>())
            {
                continue;
            }
            const MirRegister *reg = op->get<MirRegister>();
            if (!reg || !reg->isPhysical())
            {
                continue;
            }
            const MirRegisterRef ref = reg->getRef();
            if (ref.getId() == dst.getId() && ref.getClass() == dst.getClass())
            {
                MirOperand *newReg = ob.buildPhysReg(reg->getMirType(), src.getId(), {}, src.getClass(), reg->getSourceRef());
                if (newReg)
                {
                    MirInstructionBuilder ib(m_ctx, cur, InsertionType::InsertBefore);
                    ib.swapOperand(cur, newReg, i);
                    propagated = true;
                }
            }
        }
    }

    return propagated;
}

bool MirTargetPeepholePass::tryEliminateDeadWrite(MirInstruction *inst, MirBlock *block)
{
    (void)block;
    if (!inst || inst->isPrologue() || inst->getOperandCount() < 1)
    {
        return false;
    }

    // Only consider pure, side-effect-free MOV / immediate-load instructions that do not touch memory or flags.
    // Note: generic TARGET_INST carries HasSideEffect as a conservative placeholder, so when a
    // target descriptor is present we query its exact target flags directly.
    MirInstructionFlags flags = inst->getTargetDesc()
                                        ? inst->getTargetDesc()->getTargetFlags()
                                        : inst->getFlags();
    constexpr MirInstructionFlags forbiddenFlags =
            MirInstructionFlags::ReadsMemory | MirInstructionFlags::WritesMemory |
            MirInstructionFlags::IsCall | MirInstructionFlags::IsBranch |
            MirInstructionFlags::IsTerminator | MirInstructionFlags::IsReturn |
            MirInstructionFlags::ReadsCPUFlags | MirInstructionFlags::WritesCPUFlags |
            MirInstructionFlags::HasSideEffect;
    if (flags & forbiddenFlags)
    {
        return false;
    }

    bool isPureMoveOrImm = (inst->getOpCode() == MirInstructionOpCode::MOV) ||
                           (flags & (MirInstructionFlags::IsMove | MirInstructionFlags::IsPureImmediate));
    if (!isPureMoveOrImm && inst->getTargetDesc() && inst->getTargetDesc()->getName())
    {
        std::string_view name(inst->getTargetDesc()->getName());
        if (name == "MOV8ri" || name == "MOV16ri" || name == "MOV32ri" || name == "MOV64ri" ||
            name == "MV" || name == "LI" || name == "LUI" ||
            name == "ADDI64ri" || name == "ADDI32ri" ||
            name == "ANDI64ri" || name == "ORI64ri" || name == "XORI64ri" ||
            name == "SLTI64ri" || name == "SLTIU64ri" ||
            name == "SLLI64ri" || name == "SRLI64ri" || name == "SRAI64ri" ||
            name == "SLLI32ri" || name == "SRLI32ri" || name == "SRAI32ri" ||
            name == "SLT64rr" || name == "SLTU64rr")
        {
            isPureMoveOrImm = true;
        }
        else if (name == "ADD64rr" || name == "ADD32rr" ||
                 name == "SUB64rr" || name == "SUB32rr" ||
                 name == "AND64rr" || name == "AND32rr" ||
                 name == "OR64rr" || name == "OR32rr" ||
                 name == "XOR64rr" || name == "XOR32rr")
        {
            // Pure integer ALU ops that write only their destination. No target gating is needed:
            // instructions that modify CPU flags are already rejected by the forbiddenFlags check
            // above (x86-64 ALU descriptors carry WritesCPUFlags while RISC-V integer ops carry none),
            // so reaching this list implies the operation cannot clobber flags or memory.
            isPureMoveOrImm = true;
        }
    }
    if (!isPureMoveOrImm)
    {
        return false;
    }

    // Must not contain any memory operands.
    for (size_t i = 0; i < inst->getOperandCount(); ++i)
    {
        MirOperand *op = inst->getOperand(i);
        if (op && op->isOfType<MirMemory>())
        {
            return false;
        }
    }

    MirOperand *op0 = inst->getOperand(0);
    if (!op0 || !op0->isOfType<MirRegister>())
    {
        return false;
    }
    MirRegister *dstMirReg = op0->get<MirRegister>();
    if (!dstMirReg || !dstMirReg->isPhysical())
    {
        return false;
    }

    // Never eliminate writes to stack/frame pointer, hardwired zero, or architecturally protected registers.
    if (m_targetDesc)
    {
        if (auto zeroReg = m_targetDesc->getHardwiredZeroRegister();
            zeroReg && *zeroReg == dstMirReg->getRef())
        {
            return false;
        }
        for (const MirRegisterRef &prot : m_targetDesc->getArchitecturallyProtectedRegs())
        {
            if (prot == dstMirReg->getRef())
            {
                return false;
            }
        }
    }
    std::string_view regName = dstMirReg->getName();
    if (regName == "rsp" || regName == "rbp" || regName == "sp" || regName == "s0" || regName == "fp" ||
        regName == "zero")
    {
        return false;
    }

    MirRegisterRef dstRef = dstMirReg->getRef();
    const size_t dstId = dstRef.getId();
    const MirRegisterClass *dstCls = dstRef.getClass();
    const size_t dstWidth = registerClassWidthBits(dstCls);

    std::pmr::vector<MirRegisterRef> uses(m_ctx->getGlobalAllocator());
    std::pmr::vector<MirRegisterRef> defs(m_ctx->getGlobalAllocator());

    for (MirInstruction *cur = inst->getNext(); cur != nullptr; cur = cur->getNext())
    {
        MirInstructionFlags curFlags = cur->getTargetDesc()
                                               ? cur->getTargetDesc()->getTargetFlags()
                                               : cur->getFlags();

        // Stop at control-flow, call, side-effect, or architectural implicit-use barriers. Implicit uses are
        // declared in target instruction descriptors (e.g. DIV/IDIV reading EDX/RDX as part of the
        // dividend/remainder pair, CL-form shifts reading %cl), so no name table is needed here; system
        // instructions such as SYSCALL/CPUID/RDTSC stop the walk through their HasSideEffect flag below.
        const bool hasImplicitRegUse = cur->getTargetDesc() && !cur->getTargetDesc()->getImplicitUses().empty();

        bool isBarrier = hasImplicitRegUse ||
                         (cur->getOpCode() == MirInstructionOpCode::CALL ||
                          cur->getOpCode() == MirInstructionOpCode::RET ||
                          cur->getOpCode() == MirInstructionOpCode::JMP ||
                          cur->getOpCode() == MirInstructionOpCode::BR_COND) ||
                         (curFlags & (MirInstructionFlags::IsCall | MirInstructionFlags::IsBranch |
                                      MirInstructionFlags::IsTerminator | MirInstructionFlags::IsReturn |
                                      MirInstructionFlags::HasSideEffect));
        if (isBarrier)
        {
            break;
        }

        // Check reads BEFORE writes: if cur reads any aliasing register (conservatively
        // matching null-class register refs as well), inst is live.
        uses.clear();
        cur->getUsedRegisters(uses);
        for (const auto &u : uses)
        {
            if (u.isPhysical() && u.getId() == dstId &&
                (!u.getClass() || !dstCls || sameRegBank(u.getClass(), dstCls)))
            {
                return false;
            }
        }

        // Conditional writes (e.g. CMOVcc) do not unconditionally overwrite dst.
        if (curFlags & MirInstructionFlags::ReadsCPUFlags)
        {
            continue;
        }

        // Check if cur unconditionally overwrites dst with equal-or-wider width
        // (or a 32-bit GPR write on x86-64/RV64, which overwrites all 64 bits of the GPR).
        defs.clear();
        cur->getDefinedRegisters(defs);
        for (const auto &d : defs)
        {
            if (d.isPhysical() && d.getId() == dstId && sameRegBank(d.getClass(), dstCls))
            {
                size_t dWidth = registerClassWidthBits(d.getClass());
                if (cur->getTargetDesc() && cur->getTargetDesc()->getName())
                {
                    std::string_view curName(cur->getTargetDesc()->getName());
                    if (curName.starts_with("MOV8") || curName.starts_with("LOAD8"))
                    {
                        dWidth = std::min<size_t>(dWidth, 8);
                    }
                    else if (curName.starts_with("MOV16") || curName.starts_with("LOAD16"))
                    {
                        dWidth = std::min<size_t>(dWidth, 16);
                    }
                }
                const bool isGpr32FullOverwrite =
                        (dWidth >= 32 && dstWidth <= 64 && dstCls && dstCls->getBank() &&
                         dstCls->getBank()->getKind() == MirRegisterBankKind::GPR);
                if (dWidth >= dstWidth || isGpr32FullOverwrite)
                {
                    MirInstructionBuilder(m_ctx, inst, InsertionType::InsertBefore).erase(inst);
                    m_metrics.m_deadWritesEliminated++;
                    return true;
                }
            }
        }
    }

    return false;
}

void MirTargetPeepholePass::printResult()
{
    if (!m_ctx->getDiagCollector()->isDiagEnabledForType(Diag_Debug))
    {
        return;
    }

    auto log = m_ctx->getDiagCollector()->builder(Diag_Debug, getName());
    log << std::format("Total machine instructions eliminated: {}", m_metrics.totalEliminated());
}
