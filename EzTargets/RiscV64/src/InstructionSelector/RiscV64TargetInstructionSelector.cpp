#include "RiscV64TargetInstructionSelector.h"
#include "riscv64TargetInstructionTable.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionBuilder.h"
#include "Operand/MirOperands.h"
#include "Operand/MirOperandBuilder.h"
#include "Operand/MirRegisterClass.h"
#include "Operand/MirRegisterBank.h"
#include "Builder/MirBuilderContext.h"
#include "Type/MirTypeTable.h"
#include "FlexNumber/FlexInt.h"
#include "Block/MirBlock.h"
#include "Function/MirFunction.h"
#include "Function/MirFunctionBuilder.h"
#include "Function/MirFunctionRegisterInfo.h"
#include "Function/CallingConvDesc.h"
#include <bit>

namespace EzTargets::RiscV64
{

namespace
{

constexpr bool fitsSimm12(int64_t val)
{
    return val >= -2048 && val <= 2047;
}

/// Checks whether `op` is a direct MirInteger or a single-use same-block unselected `MOV vreg, $imm`.
/// When !is64, normalizes the 32-bit value by sign-extending from int32_t.
bool findFoldableRvImm(MirInstruction *anchor,
                       MirOperand *op,
                       bool is64,
                       MirInstruction *&outMovInst,
                       int64_t &outVal)
{
    outMovInst = nullptr;
    if (!op)
    {
        return false;
    }

    if (op->getType() == MirOperandType::Integer)
    {
        int64_t raw = op->get<MirInteger>()->getValue().getI64();
        outVal = is64 ? raw : static_cast<int64_t>(static_cast<int32_t>(raw));
        return true;
    }

    if (op->getType() == MirOperandType::Register)
    {
        auto *reg = op->get<MirRegister>();
        MirBlock *blk = anchor ? anchor->getOwner() : nullptr;
        MirFunction *fn = blk ? blk->getOwner() : nullptr;
        if (!reg || !reg->isVirtual() || !fn || !fn->getRegisterInfo() ||
            fn->getRegisterInfo()->getUseCount(reg->getRegId()) != 1)
        {
            return false;
        }

        for (MirInstruction *scan = anchor->getPrev(); scan; scan = scan->getPrev())
        {
            if (scan->isSelected() || scan->getTargetDesc() != nullptr)
            {
                continue;
            }
            if (scan->getOpCode() == MirInstructionOpCode::MOV && scan->getOperandCount() >= 2)
            {
                auto *defReg = scan->getOperand(0) ? scan->getOperand(0)->get<MirRegister>() : nullptr;
                auto *srcImm = scan->getOperand(1);
                if (defReg && defReg->isVirtual() && defReg->getRegId() == reg->getRegId())
                {
                    if (!srcImm || srcImm->getType() != MirOperandType::Integer)
                    {
                        return false;
                    }
                    int64_t raw = srcImm->get<MirInteger>()->getValue().getI64();
                    outVal = is64 ? raw : static_cast<int64_t>(static_cast<int32_t>(raw));
                    outMovInst = scan;
                    return true;
                }
            }
        }
    }
    return false;
}

/// Searches backwards in the same basic block for a single-use unselected generic `LOAD src, addr`
/// with no intervening memory writes, calls, or selected instructions.
MirInstruction *findFoldableRvSingleUseLoad(MirInstruction *anchor, MirOperand *src)
{
    if (!anchor || !src || src->getType() != MirOperandType::Register)
    {
        return nullptr;
    }
    auto *reg = src->get<MirRegister>();
    MirBlock *blk = anchor->getOwner();
    MirFunction *fn = blk ? blk->getOwner() : nullptr;
    if (!reg || !reg->isVirtual() || !fn || !fn->getRegisterInfo() ||
        fn->getRegisterInfo()->getUseCount(reg->getRegId()) != 1)
    {
        return nullptr;
    }

    for (MirInstruction *scan = anchor->getPrev(); scan; scan = scan->getPrev())
    {
        if (scan->isSelected() || scan->getTargetDesc() != nullptr)
        {
            return nullptr;
        }
        const auto op = scan->getOpCode();
        if (op == MirInstructionOpCode::LOAD && scan->getOperandCount() >= 2)
        {
            auto *defReg = scan->getOperand(0) ? scan->getOperand(0)->get<MirRegister>() : nullptr;
            if (defReg && defReg->isVirtual() && defReg->getRegId() == reg->getRegId())
            {
                MirOperand *addrOp = scan->getOperand(1);
                if (!addrOp)
                {
                    return nullptr;
                }
                if (auto *ar = addrOp->get<MirRegister>(); ar && ar->isPhysical())
                {
                    return nullptr;
                }
                if (auto *am = addrOp->get<MirMemory>())
                {
                    if ((am->getBase() && am->getBase()->isPhysical()) || am->hasIndexReg())
                    {
                        return nullptr;
                    }
                }
                return scan;
            }
        }
        if (op == MirInstructionOpCode::STORE || op == MirInstructionOpCode::VSTORE ||
            op == MirInstructionOpCode::CALL || op == MirInstructionOpCode::DALLOC ||
            op == MirInstructionOpCode::TRY || op == MirInstructionOpCode::THROW)
        {
            return nullptr;
        }
    }
    return nullptr;
}

} // namespace

RiscV64TargetInstructionSelector::RiscV64TargetInstructionSelector(TargetDesc *targetDesc) :
    riscv64InstructionSelector(targetDesc), m_targetDesc(targetDesc)
{
}

bool RiscV64TargetInstructionSelector::select(MirBuilderContext *ctx, MirInstruction *inst)
{
    if (!ctx || !inst)
    {
        return false;
    }

    // 0. Try Bitmanip (Zba/Zbb/Zbs) combined/extension-gated patterns first
    if (trySelectBitmanip(ctx, inst))
    {
        return true;
    }

    // 0a. Fold simm12 integer immediates (direct or single-use MOV) into ADDI/ADDIW/ANDI/ORI/XORI
    switch (inst->getOpCode())
    {
        case MirInstructionOpCode::ADD:
        case MirInstructionOpCode::SUB:
        case MirInstructionOpCode::AND:
        case MirInstructionOpCode::OR:
        case MirInstructionOpCode::XOR:
            if (trySelectAluImmFold(ctx, inst))
            {
                return true;
            }
            break;
        default:
            break;
    }

    // 0b. Intercept RVV vector ops so we emit vsetivli/vsetvli and support VR128 + VR256 uniformly
    if (m_targetDesc && m_targetDesc->hasExtension("rv64v"))
    {
        switch (inst->getOpCode())
        {
            case MirInstructionOpCode::VADD:
            case MirInstructionOpCode::VSUB:
            case MirInstructionOpCode::VMUL:
            case MirInstructionOpCode::VDIV:
            case MirInstructionOpCode::VAND:
            case MirInstructionOpCode::VOR:
            case MirInstructionOpCode::VXOR:
            case MirInstructionOpCode::VMIN:
            case MirInstructionOpCode::VMAX:
                return selectVectorALU(ctx, inst);
            case MirInstructionOpCode::VNEG:
                return selectVNEG(ctx, inst);
            case MirInstructionOpCode::VNOT:
                return selectVNOT(ctx, inst);
            case MirInstructionOpCode::VANDN:
                return selectVANDN(ctx, inst);
            case MirInstructionOpCode::VBROADCAST:
                return selectVBROADCAST(ctx, inst);
            case MirInstructionOpCode::VEXTRACT:
                return selectVEXTRACT(ctx, inst);
            case MirInstructionOpCode::VINSERT:
                return selectVINSERT(ctx, inst);
            case MirInstructionOpCode::VSHUFFLE:
                return selectVSHUFFLE(ctx, inst);
            case MirInstructionOpCode::VLOAD:
                return selectLOAD(ctx, inst);
            case MirInstructionOpCode::VSTORE:
                return selectSTORE(ctx, inst);
            default:
                break;
        }
    }

    // 1. Try base generated instruction selector first
    if (riscv64InstructionSelector::select(ctx, inst))
    {
        return true;
    }

    // 1b. Typed-pointer ADD/SUB (e.g. i64* + i64 or ptr - ptr) cannot match i64-only DSL patterns
    if ((inst->getOpCode() == MirInstructionOpCode::ADD || inst->getOpCode() == MirInstructionOpCode::SUB) &&
        inst->getOperandCount() >= 3)
    {
        auto *op0 = inst->getOperand(0);
        auto *op1 = inst->getOperand(1);
        auto *op2 = inst->getOperand(2);
        auto isPtr = [](MirOperand *op) {
            return op && op->isOfType<MirRegister>() && op->getMirType() &&
                   op->getMirType()->getKind() == MirTypeKind::Pointer;
        };
        auto isPtrOrI64Reg = [&](MirOperand *op) {
            if (!op || !op->isOfType<MirRegister>() || !op->getMirType())
                return false;
            return op->getMirType()->getKind() == MirTypeKind::Pointer ||
                   op->getMirType()->getTotalSizeInBits() == 64;
        };
        if (isPtrOrI64Reg(op0) && isPtrOrI64Reg(op1) && isPtrOrI64Reg(op2) &&
            (isPtr(op0) || isPtr(op1) || isPtr(op2)))
        {
            auto *gpr64 = findClass("GPR64");
            if (auto *r = op0->get<MirRegister>()) r->setClass(gpr64);
            if (auto *r = op1->get<MirRegister>()) r->setClass(gpr64);
            if (auto *r = op2->get<MirRegister>()) r->setClass(gpr64);
            const auto targetOp = (inst->getOpCode() == MirInstructionOpCode::ADD)
                                      ? riscv64TargetInst::ADD64rr
                                      : riscv64TargetInst::SUB64rr;
            MirInstructionBuilder ib(ctx, inst, InsertionType::InsertBefore);
            ib.buildTarget(riscv64TargetInst::getTargetDesc(targetOp), inst->getSourceRef(), { op0, op1, op2 });
            inst->eraseFromOwner();
            return true;
        }
    }

    switch (inst->getOpCode())
    {
        case MirInstructionOpCode::MOV:
        case MirInstructionOpCode::MOV_ADDR:
            return selectMOV(ctx, inst);
        case MirInstructionOpCode::JMP:
            return selectJMP(ctx, inst);
        case MirInstructionOpCode::BR_COND:
            return selectBR_COND(ctx, inst);
        case MirInstructionOpCode::TRY:
            return selectTRY(ctx, inst);
        case MirInstructionOpCode::PUSH_REGS:
            return selectPUSH_REGS(ctx, inst);
        case MirInstructionOpCode::POP_REGS:
            return selectPOP_REGS(ctx, inst);
        case MirInstructionOpCode::TRUNC:
            return selectTRUNC(ctx, inst);
        case MirInstructionOpCode::ZEXT:
            return selectZEXT(ctx, inst);
        case MirInstructionOpCode::SEXT:
            return selectSEXT(ctx, inst);
        case MirInstructionOpCode::SELECT:
            return selectSELECT(ctx, inst);
        case MirInstructionOpCode::CALL:
            return selectCALL(ctx, inst);
        case MirInstructionOpCode::LOAD:
        case MirInstructionOpCode::VLOAD:
            return selectLOAD(ctx, inst);
        case MirInstructionOpCode::STORE:
        case MirInstructionOpCode::VSTORE:
            return selectSTORE(ctx, inst);
        case MirInstructionOpCode::PHI:
            return selectPHI(ctx, inst);
        case MirInstructionOpCode::CMP_EQ:
        case MirInstructionOpCode::CMP_NE:
        case MirInstructionOpCode::CMP_SLT:
        case MirInstructionOpCode::CMP_SLE:
        case MirInstructionOpCode::CMP_SGT:
        case MirInstructionOpCode::CMP_SGE:
        case MirInstructionOpCode::CMP_ULT:
        case MirInstructionOpCode::CMP_ULE:
        case MirInstructionOpCode::CMP_UGT:
        case MirInstructionOpCode::CMP_UGE:
            return selectCMP(ctx, inst);
        case MirInstructionOpCode::FCMP:
            return selectFCMP(ctx, inst);
        case MirInstructionOpCode::VADD:
        case MirInstructionOpCode::VSUB:
        case MirInstructionOpCode::VMUL:
        case MirInstructionOpCode::VDIV:
        case MirInstructionOpCode::VAND:
        case MirInstructionOpCode::VOR:
        case MirInstructionOpCode::VXOR:
        case MirInstructionOpCode::VMIN:
        case MirInstructionOpCode::VMAX:
            return selectVectorALU(ctx, inst);
        case MirInstructionOpCode::SHL:
        case MirInstructionOpCode::SHR:
        case MirInstructionOpCode::SAR:
            return selectShift(ctx, inst);
        case MirInstructionOpCode::NEG:
        case MirInstructionOpCode::NOT:
            return selectUnary(ctx, inst);
        case MirInstructionOpCode::RET:
            return selectRET(ctx, inst);
        default:
            break;
    }

    if (selectImmFallback(ctx, inst))
    {
        return true;
    }

    return false;
}

bool RiscV64TargetInstructionSelector::selectRET(MirBuilderContext *ctx, MirInstruction *inst)
{
    MirInstructionBuilder ib(ctx, inst, InsertionType::InsertBefore);
    ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::RET),
                   inst->getSourceRef(),
                   {});
    inst->eraseFromOwner();
    return true;
}

bool RiscV64TargetInstructionSelector::selectJMP(MirBuilderContext *ctx, MirInstruction *inst)
{
    if (inst->getOperandCount() < 1)
    {
        return false;
    }

    MirInstructionBuilder ib(ctx, inst, InsertionType::InsertBefore);
    MirOperandBuilder ob(ctx);
    MirOperand *zeroReg = ob.buildPhysReg(ctx->getTypeTable()->i64(), 0, "zero", findClass("GPR64"));

    auto *target = inst->getOperand(0);
    if (target->getType() == MirOperandType::Register)
    {
        MirOperand *disp0 = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(0)));
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::JALR),
                       inst->getSourceRef(),
                       { zeroReg, target, disp0 });
    }
    else
    {
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::JAL),
                       inst->getSourceRef(),
                       { zeroReg, target });
    }

    inst->eraseFromOwner();
    return true;
}

bool RiscV64TargetInstructionSelector::selectTRY(MirBuilderContext *ctx, MirInstruction *inst)
{
    return selectJMP(ctx, inst);
}

bool RiscV64TargetInstructionSelector::selectBR_COND(MirBuilderContext *ctx, MirInstruction *inst)
{
    if (inst->getOperandCount() < 3)
    {
        return false;
    }

    auto *cond = inst->getOperand(0);
    auto *trueBlock = inst->getOperand(1);
    auto *falseBlock = inst->getOperand(2);

    MirInstructionBuilder ib(ctx, inst, InsertionType::InsertBefore);
    MirOperandBuilder ob(ctx);
    MirOperand *zeroReg = ob.buildPhysReg(ctx->getTypeTable()->i64(), 0, "zero", findClass("GPR64"));

    // Determine the immediately following block in layout order for fallthrough elision / inversion.
    MirBlock *curBlock = inst->getOwner();
    MirBlock *nextBlock = nullptr;
    MirFunction *func = curBlock ? curBlock->getOwner() : nullptr;
    if (func)
    {
        const auto &blocks = func->getBlocks();
        for (auto it = blocks.begin(); it != blocks.end(); ++it)
        {
            if (*it == curBlock)
            {
                auto nextIt = it;
                ++nextIt;
                if (nextIt != blocks.end())
                {
                    nextBlock = *nextIt;
                }
                break;
            }
        }
    }

    auto isNextBlock = [nextBlock](MirOperand *op) -> bool
    {
        if (!nextBlock || !op || op->getType() != MirOperandType::Reference)
        {
            return false;
        }
        auto *ref = op->get<MirReference>();
        return ref && ref->isBlock() && ref->getRefId() == nextBlock->getId();
    };

    const bool falseIsNext = isNextBlock(falseBlock);
    const bool trueIsNext = isNextBlock(trueBlock);

    // Constant condition: emit at most one JAL zero, target.
    if (cond && cond->getType() == MirOperandType::Integer)
    {
        bool takeTrue = (cond->get<MirInteger>()->getValue().getI64() != 0);
        MirOperand *target = takeTrue ? trueBlock : falseBlock;
        if (!isNextBlock(target))
        {
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::JAL),
                           inst->getSourceRef(),
                           { zeroReg, target });
        }
        inst->eraseFromOwner();
        return true;
    }

    // Helper: invert RISC-V conditional branch opcode.
    auto invertBranch = [](riscv64TargetInst::OpCode op) -> riscv64TargetInst::OpCode
    {
        switch (op)
        {
            case riscv64TargetInst::BEQ:  return riscv64TargetInst::BNE;
            case riscv64TargetInst::BNE:  return riscv64TargetInst::BEQ;
            case riscv64TargetInst::BLT:  return riscv64TargetInst::BGE;
            case riscv64TargetInst::BGE:  return riscv64TargetInst::BLT;
            case riscv64TargetInst::BLTU: return riscv64TargetInst::BGEU;
            case riscv64TargetInst::BGEU: return riscv64TargetInst::BLTU;
            default: return op;
        }
    };

    // Compare-and-branch fusion: fuse single-use preceding generic CMP_* + BR_COND into a single
    // RISC-V BEQ/BNE/BLT/BGE/BLTU/BGEU instruction (with fallthrough JAL elision / inversion).
    if (auto *condReg = cond ? cond->get<MirRegister>() : nullptr;
        condReg && condReg->isVirtual() && func && func->getRegisterInfo() &&
        func->getRegisterInfo()->getUseCount(condReg->getRegId()) == 1)
    {
        MirInstruction *prevInst = inst->getPrev();
        if (prevInst && !prevInst->isSelected() && prevInst->getTargetDesc() == nullptr &&
            prevInst->getOperandCount() >= 3 &&
            prevInst->getOperand(0) && prevInst->getOperand(0)->getType() == MirOperandType::Register &&
            prevInst->getOperand(0)->get<MirRegister>()->isVirtual() &&
            prevInst->getOperand(0)->get<MirRegister>()->getRegId() == condReg->getRegId())
        {
            MirOperand *lhs = prevInst->getOperand(1);
            MirOperand *rhs = prevInst->getOperand(2);
            bool isFloat = (lhs && lhs->getMirType() &&
                            lhs->getMirType()->getKind() == MirTypeKind::FloatingPoint);

            riscv64TargetInst::OpCode brOp = riscv64TargetInst::BNE;
            bool swapOps = false;
            bool isEqNe = false;
            bool matched = false;
            switch (prevInst->getOpCode())
            {
                case MirInstructionOpCode::CMP_EQ:  brOp = riscv64TargetInst::BEQ;  isEqNe = true; matched = true; break;
                case MirInstructionOpCode::CMP_NE:  brOp = riscv64TargetInst::BNE;  isEqNe = true; matched = true; break;
                case MirInstructionOpCode::CMP_SLT: brOp = riscv64TargetInst::BLT;  matched = true; break;
                case MirInstructionOpCode::CMP_SGE: brOp = riscv64TargetInst::BGE;  matched = true; break;
                case MirInstructionOpCode::CMP_SGT: brOp = riscv64TargetInst::BLT;  swapOps = true; matched = true; break;
                case MirInstructionOpCode::CMP_SLE: brOp = riscv64TargetInst::BGE;  swapOps = true; matched = true; break;
                case MirInstructionOpCode::CMP_ULT: brOp = riscv64TargetInst::BLTU; matched = true; break;
                case MirInstructionOpCode::CMP_UGE: brOp = riscv64TargetInst::BGEU; matched = true; break;
                case MirInstructionOpCode::CMP_UGT: brOp = riscv64TargetInst::BLTU; swapOps = true; matched = true; break;
                case MirInstructionOpCode::CMP_ULE: brOp = riscv64TargetInst::BGEU; swapOps = true; matched = true; break;
                default: break;
            }

            if (matched && !isFloat && lhs && rhs)
            {
                MirType *cmpTy = lhs->getMirType() ? lhs->getMirType() : rhs->getMirType();
                bool is64 = (cmpTy && cmpTy->getTotalSizeInBits() == 64);
                std::string_view gprClass = is64 ? "GPR64" : "GPR32";

                // Resolve zero immediates (direct or single-use MOV) directly to x0 (zero),
                // and materialize any other immediate operand cleanly.
                auto resolveCmpOp = [&](MirOperand *op, MirInstruction *&erasedMov) -> MirOperand *
                {
                    erasedMov = nullptr;
                    int64_t immVal = 0;
                    if (findFoldableRvImm(prevInst, op, is64, erasedMov, immVal))
                    {
                        if (immVal == 0)
                        {
                            return zeroReg;
                        }
                        if (erasedMov)
                        {
                            // Keep the existing MOV instruction rather than rematerializing.
                            erasedMov = nullptr;
                            if (auto *r = op->get<MirRegister>(); r && !r->getRegClass())
                                r->setClass(findClass(gprClass));
                            return op;
                        }
                        MirType *immTy = is64 ? ctx->getTypeTable()->i64() : ctx->getTypeTable()->i32();
                        return materializeImm(ctx, inst, immTy, immVal);
                    }
                    if (auto *r = op->get<MirRegister>(); r && !r->getRegClass())
                        r->setClass(findClass(gprClass));
                    return op;
                };

                MirInstruction *erasedLhsMov = nullptr;
                MirInstruction *erasedRhsMov = nullptr;
                MirOperand *bLhs = resolveCmpOp(lhs, erasedLhsMov);
                MirOperand *bRhs = resolveCmpOp(rhs, erasedRhsMov);

                // For 32-bit comparisons on RV64, canonicalize via sext.w (ADDI32ri tmp, op, 0) or
                // SUB32rr so upper 32 garbage bits (e.g. from TRUNC) cannot corrupt 64-bit branch ops.
                if (isEqNe && !is64)
                {
                    MirOperand *tmp = ob.buildVReg(ctx->getTypeTable()->i64(), "br32_tmp", nullptr, findClass("GPR64"));
                    if (bRhs == zeroReg)
                    {
                        MirOperand *imm0 = ob.buildInt(ctx->getTypeTable()->i32(), FlexInt(static_cast<int64_t>(0)));
                        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::ADDI32ri),
                                       prevInst->getSourceRef(),
                                       { tmp, bLhs, imm0 });
                    }
                    else if (bLhs == zeroReg)
                    {
                        MirOperand *imm0 = ob.buildInt(ctx->getTypeTable()->i32(), FlexInt(static_cast<int64_t>(0)));
                        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::ADDI32ri),
                                       prevInst->getSourceRef(),
                                       { tmp, bRhs, imm0 });
                    }
                    else
                    {
                        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::SUB32rr),
                                       prevInst->getSourceRef(),
                                       { tmp, bLhs, bRhs });
                    }
                    bLhs = tmp;
                    bRhs = zeroReg;
                }
                else
                {
                    if (!is64)
                    {
                        auto sext32 = [&](MirOperand *op) -> MirOperand *
                        {
                            if (op == zeroReg)
                                return op;
                            MirOperand *tmp = ob.buildVReg(ctx->getTypeTable()->i64(), "br32_sext", nullptr, findClass("GPR64"));
                            MirOperand *imm0 = ob.buildInt(ctx->getTypeTable()->i32(), FlexInt(static_cast<int64_t>(0)));
                            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::ADDI32ri),
                                           prevInst->getSourceRef(),
                                           { tmp, op, imm0 });
                            return tmp;
                        };
                        bLhs = sext32(bLhs);
                        bRhs = sext32(bRhs);
                    }
                    if (swapOps)
                    {
                        std::swap(bLhs, bRhs);
                    }
                }

                if (falseIsNext)
                {
                    ib.buildTarget(riscv64TargetInst::getTargetDesc(brOp),
                                   inst->getSourceRef(),
                                   { bLhs, bRhs, trueBlock });
                }
                else if (trueIsNext)
                {
                    ib.buildTarget(riscv64TargetInst::getTargetDesc(invertBranch(brOp)),
                                   inst->getSourceRef(),
                                   { bLhs, bRhs, falseBlock });
                }
                else
                {
                    ib.buildTarget(riscv64TargetInst::getTargetDesc(brOp),
                                   inst->getSourceRef(),
                                   { bLhs, bRhs, trueBlock });
                    ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::JAL),
                                   inst->getSourceRef(),
                                   { zeroReg, falseBlock });
                }

                if (erasedLhsMov)
                    erasedLhsMov->eraseFromOwner();
                if (erasedRhsMov && erasedRhsMov != erasedLhsMov)
                    erasedRhsMov->eraseFromOwner();
                inst->eraseFromOwner();
                prevInst->eraseFromOwner();
                return true;
            }
        }
    }

    if (auto *r = cond->get<MirRegister>())
    {
        if (!r->getRegClass())
        {
            r->setClass(findClass("GPR64"));
        }
    }

    if (falseIsNext)
    {
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::BNE),
                       inst->getSourceRef(),
                       { cond, zeroReg, trueBlock });
    }
    else if (trueIsNext)
    {
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::BEQ),
                       inst->getSourceRef(),
                       { cond, zeroReg, falseBlock });
    }
    else
    {
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::BNE),
                       inst->getSourceRef(),
                       { cond, zeroReg, trueBlock });
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::JAL),
                       inst->getSourceRef(),
                       { zeroReg, falseBlock });
    }

    inst->eraseFromOwner();
    return true;
}

bool RiscV64TargetInstructionSelector::selectCALL(MirBuilderContext *ctx, MirInstruction *inst)
{
    m_hasValidVtype = false;
    if (inst->getOperandCount() < 1)
    {
        return false;
    }

    MirOperand *callee = inst->getOperand(0);
    for (size_t i = 0; i < inst->getOperandCount(); ++i)
    {
        auto *op = inst->getOperand(i);
        if (!op)
            continue;

        if (op->getType() == MirOperandType::Reference)
        {
            callee = op;
            break;
        }

        if (op->getType() == MirOperandType::RuntimeSymbol)
        {
            auto *rtSym = static_cast<MirRuntimeSymbol *>(op);
            std::string_view symName = rtSym->getSymbolName();
            MirFunction *fn = nullptr;
            for (MirFunction *f : ctx->getFunctions())
            {
                if (f->getName() == symName)
                {
                    fn = f;
                    break;
                }
            }
            if (!fn)
            {
                MirFunctionBuilder fb(ctx);
                fn = fb.declare(ctx->getTypeTable()->_void(), std::initializer_list<MirType*>{}, symName, MirLinkage::External);
            }
            MirOperandBuilder ob(ctx);
            callee = ob.buildRef(fn);
            break;
        }

        if (op->getType() == MirOperandType::Register && op->getMirType() &&
            op->getMirType()->getKind() != MirTypeKind::BindingToken)
        {
            callee = op;
            break;
        }
    }

    MirInstructionBuilder ib(ctx, inst, InsertionType::InsertBefore);
    MirOperandBuilder ob(ctx);

    if (callee->getType() == MirOperandType::Register)
    {
        auto *r = callee->get<MirRegister>();
        if (r && !r->getRegClass())
        {
            r->setClass(findClass("GPR64"));
        }
        MirOperand *raReg = ob.buildPhysReg(ctx->getTypeTable()->i64(), 1, "ra", findClass("GPR64"));
        MirOperand *disp0 = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(0)));
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::JALR),
                       inst->getSourceRef(),
                       { raReg, callee, disp0 });
    }
    else
    {
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::CALL),
                       inst->getSourceRef(),
                       { callee });
    }

    inst->eraseFromOwner();
    return true;
}

bool RiscV64TargetInstructionSelector::selectCMP(MirBuilderContext *ctx, MirInstruction *inst)
{
    if (inst->getOperandCount() < 3)
    {
        return false;
    }

    auto *dst = inst->getOperand(0);
    auto *lhs = inst->getOperand(1);
    auto *rhs = inst->getOperand(2);

    MirInstructionBuilder ib(ctx, inst, InsertionType::InsertBefore);
    MirOperandBuilder ob(ctx);

    bool is64 = (lhs->getMirType() && lhs->getMirType()->getTotalSizeInBits() == 64);
    std::string_view gprClass = is64 ? "GPR64" : "GPR32";

    if (auto *r = dst->get<MirRegister>())
    {
        if (!r->getRegClass())
            r->setClass(findClass("GPR64"));
    }
    if (auto *r = lhs->get<MirRegister>())
    {
        if (!r->getRegClass())
            r->setClass(findClass(gprClass));
    }
    if (auto *r = rhs->get<MirRegister>())
    {
        if (!r->getRegClass())
            r->setClass(findClass(gprClass));
    }

    MirOperand *zeroReg = ob.buildPhysReg(ctx->getTypeTable()->i64(), 0, "zero", findClass("GPR64"));

    // Direct zero-compare & simm12 immediate fast paths (handles both direct MirInteger and single-use MOV).
    MirInstruction *foldedMov = nullptr;
    int64_t immVal = 0;
    const auto cmpOp = inst->getOpCode();

    // Fast path 1: CMP_EQ / CMP_NE against 0 (on either rhs or lhs) -> seqz / snez directly.
    if (cmpOp == MirInstructionOpCode::CMP_EQ || cmpOp == MirInstructionOpCode::CMP_NE)
    {
        MirOperand *regOp = nullptr;
        if (lhs->getType() == MirOperandType::Register && findFoldableRvImm(inst, rhs, is64, foldedMov, immVal) && immVal == 0)
        {
            regOp = lhs;
        }
        else if (rhs->getType() == MirOperandType::Register && findFoldableRvImm(inst, lhs, is64, foldedMov, immVal) && immVal == 0)
        {
            regOp = rhs;
        }

        if (regOp)
        {
            MirOperand *srcVal = regOp;
            if (!is64)
            {
                // Canonicalize 32-bit value via sext.w (ADDI32ri tmp, x, 0) so upper 32 garbage bits cannot corrupt seqz/snez.
                MirOperand *tmp = ob.buildVReg(ctx->getTypeTable()->i64(), "cmp0_sext", nullptr, findClass("GPR64"));
                MirOperand *imm0 = ob.buildInt(ctx->getTypeTable()->i32(), FlexInt(static_cast<int64_t>(0)));
                ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::ADDI32ri),
                               inst->getSourceRef(),
                               { tmp, regOp, imm0 });
                srcVal = tmp;
            }
            if (cmpOp == MirInstructionOpCode::CMP_EQ)
            {
                MirOperand *imm1 = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(1)));
                ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::SLTIU64ri),
                               inst->getSourceRef(),
                               { dst, srcVal, imm1 });
            }
            else
            {
                ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::SLTU64rr),
                               inst->getSourceRef(),
                               { dst, zeroReg, srcVal });
            }
            if (foldedMov)
                foldedMov->eraseFromOwner();
            inst->eraseFromOwner();
            return true;
        }

        // Fast path 1b: CMP_EQ / CMP_NE against simm12 (-imm in [-2048, 2047]) -> ADDI tmp, x, -imm; seqz/snez.
        foldedMov = nullptr;
        MirOperand *baseReg = nullptr;
        if (lhs->getType() == MirOperandType::Register && findFoldableRvImm(inst, rhs, is64, foldedMov, immVal) &&
            immVal >= -2047 && immVal <= 2048)
        {
            baseReg = lhs;
        }
        else if (rhs->getType() == MirOperandType::Register && findFoldableRvImm(inst, lhs, is64, foldedMov, immVal) &&
                 immVal >= -2047 && immVal <= 2048)
        {
            baseReg = rhs;
        }
        if (baseReg)
        {
            MirOperand *tmp = ob.buildVReg(ctx->getTypeTable()->i64(), "cmp_imm_tmp", nullptr, findClass("GPR64"));
            MirType *immTy = is64 ? ctx->getTypeTable()->i64() : ctx->getTypeTable()->i32();
            auto addiOp = is64 ? riscv64TargetInst::ADDI64ri : riscv64TargetInst::ADDI32ri;
            ib.buildTarget(riscv64TargetInst::getTargetDesc(addiOp),
                           inst->getSourceRef(),
                           { tmp, baseReg, ob.buildInt(immTy, FlexInt(-immVal)) });
            if (cmpOp == MirInstructionOpCode::CMP_EQ)
            {
                MirOperand *imm1 = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(1)));
                ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::SLTIU64ri),
                               inst->getSourceRef(),
                               { dst, tmp, imm1 });
            }
            else
            {
                ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::SLTU64rr),
                               inst->getSourceRef(),
                               { dst, zeroReg, tmp });
            }
            if (foldedMov)
                foldedMov->eraseFromOwner();
            inst->eraseFromOwner();
            return true;
        }
    }

    // Fast path 2: CMP_SLT / CMP_ULT with simm12 rhs (direct or single-use MOV) -> SLTI / SLTIU.
    foldedMov = nullptr;
    if ((cmpOp == MirInstructionOpCode::CMP_SLT || cmpOp == MirInstructionOpCode::CMP_ULT) &&
        lhs->getType() == MirOperandType::Register &&
        findFoldableRvImm(inst, rhs, is64, foldedMov, immVal) && fitsSimm12(immVal))
    {
        MirOperand *cmpLhs = lhs;
        if (!is64)
        {
            // Sign-extend 32-bit lhs to 64 bits so both signed and unsigned 32-bit comparisons
            // match RV64 SLTI/SLTIU's sign-extended simm12 immediate.
            MirOperand *tmp = ob.buildVReg(ctx->getTypeTable()->i64(), "cmp32_sext", nullptr, findClass("GPR64"));
            MirOperand *imm0 = ob.buildInt(ctx->getTypeTable()->i32(), FlexInt(static_cast<int64_t>(0)));
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::ADDI32ri),
                           inst->getSourceRef(),
                           { tmp, lhs, imm0 });
            cmpLhs = tmp;
        }
        auto sltiOp = (cmpOp == MirInstructionOpCode::CMP_SLT) ? riscv64TargetInst::SLTI64ri : riscv64TargetInst::SLTIU64ri;
        ib.buildTarget(riscv64TargetInst::getTargetDesc(sltiOp),
                       inst->getSourceRef(),
                       { dst, cmpLhs, ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(immVal)) });
        if (foldedMov)
            foldedMov->eraseFromOwner();
        inst->eraseFromOwner();
        return true;
    }

    // If rhs is immediate and we need it in register
    MirOperand *effectiveRhs = rhs;
    if (rhs->getType() == MirOperandType::Integer)
    {
        int64_t rawImm = rhs->get<MirInteger>()->getValue().getI64();
        MirType *immTy = is64 ? ctx->getTypeTable()->i64() : ctx->getTypeTable()->i32();
        effectiveRhs = materializeImm(ctx, inst, immTy, rawImm);
    }

    // For 32-bit ordered comparisons, canonicalize non-zero operands via sext.w (ADDI32ri)
    // so upper 32 garbage bits cannot corrupt 64-bit SLT/SLTU.
    MirOperand *effectiveLhs = lhs;
    const bool isOrdered = (cmpOp != MirInstructionOpCode::CMP_EQ && cmpOp != MirInstructionOpCode::CMP_NE);
    if (!is64 && isOrdered)
    {
        auto sext32 = [&](MirOperand *op) -> MirOperand *
        {
            if (op == zeroReg)
                return op;
            MirOperand *tmp = ob.buildVReg(ctx->getTypeTable()->i64(), "cmp32_sext", nullptr, findClass("GPR64"));
            MirOperand *imm0 = ob.buildInt(ctx->getTypeTable()->i32(), FlexInt(static_cast<int64_t>(0)));
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::ADDI32ri),
                           inst->getSourceRef(),
                           { tmp, op, imm0 });
            return tmp;
        };
        effectiveLhs = sext32(effectiveLhs);
        effectiveRhs = sext32(effectiveRhs);
    }

    switch (inst->getOpCode())
    {
        case MirInstructionOpCode::CMP_SLT:
        {
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::SLT64rr),
                           inst->getSourceRef(),
                           { dst, effectiveLhs, effectiveRhs });
            break;
        }
        case MirInstructionOpCode::CMP_ULT:
        {
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::SLTU64rr),
                           inst->getSourceRef(),
                           { dst, effectiveLhs, effectiveRhs });
            break;
        }
        case MirInstructionOpCode::CMP_SGT:
        {
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::SLT64rr),
                           inst->getSourceRef(),
                           { dst, effectiveRhs, effectiveLhs });
            break;
        }
        case MirInstructionOpCode::CMP_UGT:
        {
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::SLTU64rr),
                           inst->getSourceRef(),
                           { dst, effectiveRhs, effectiveLhs });
            break;
        }
        case MirInstructionOpCode::CMP_EQ:
        {
            // sub tmp, lhs, rhs; sltiu dst, tmp, 1
            auto subOp = is64 ? riscv64TargetInst::SUB64rr : riscv64TargetInst::SUB32rr;
            MirOperand *tmp = ob.buildVReg(ctx->getTypeTable()->i64(), "cmp_eq_tmp", nullptr, findClass("GPR64"));
            ib.buildTarget(riscv64TargetInst::getTargetDesc(subOp),
                           inst->getSourceRef(),
                           { tmp, lhs, effectiveRhs });
            MirOperand *imm1 = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(1)));
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::SLTIU64ri),
                           inst->getSourceRef(),
                           { dst, tmp, imm1 });
            break;
        }
        case MirInstructionOpCode::CMP_NE:
        {
            // sub tmp, lhs, rhs; sltu dst, zero, tmp
            auto subOp = is64 ? riscv64TargetInst::SUB64rr : riscv64TargetInst::SUB32rr;
            MirOperand *tmp = ob.buildVReg(ctx->getTypeTable()->i64(), "cmp_ne_tmp", nullptr, findClass("GPR64"));
            ib.buildTarget(riscv64TargetInst::getTargetDesc(subOp),
                           inst->getSourceRef(),
                           { tmp, lhs, effectiveRhs });
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::SLTU64rr),
                           inst->getSourceRef(),
                           { dst, zeroReg, tmp });
            break;
        }
        case MirInstructionOpCode::CMP_SLE:
        {
            // slt tmp, rhs, lhs; xori dst, tmp, 1
            MirOperand *tmp = ob.buildVReg(ctx->getTypeTable()->i64(), "cmp_sle_tmp", nullptr, findClass("GPR64"));
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::SLT64rr),
                           inst->getSourceRef(),
                           { tmp, effectiveRhs, effectiveLhs });
            MirOperand *imm1 = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(1)));
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::XORI64ri),
                           inst->getSourceRef(),
                           { dst, tmp, imm1 });
            break;
        }
        case MirInstructionOpCode::CMP_SGE:
        {
            // slt tmp, lhs, rhs; xori dst, tmp, 1
            MirOperand *tmp = ob.buildVReg(ctx->getTypeTable()->i64(), "cmp_sge_tmp", nullptr, findClass("GPR64"));
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::SLT64rr),
                           inst->getSourceRef(),
                           { tmp, effectiveLhs, effectiveRhs });
            MirOperand *imm1 = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(1)));
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::XORI64ri),
                           inst->getSourceRef(),
                           { dst, tmp, imm1 });
            break;
        }
        case MirInstructionOpCode::CMP_ULE:
        {
            // sltu tmp, rhs, lhs; xori dst, tmp, 1
            MirOperand *tmp = ob.buildVReg(ctx->getTypeTable()->i64(), "cmp_ule_tmp", nullptr, findClass("GPR64"));
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::SLTU64rr),
                           inst->getSourceRef(),
                           { tmp, effectiveRhs, effectiveLhs });
            MirOperand *imm1 = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(1)));
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::XORI64ri),
                           inst->getSourceRef(),
                           { dst, tmp, imm1 });
            break;
        }
        case MirInstructionOpCode::CMP_UGE:
        {
            // sltu tmp, lhs, rhs; xori dst, tmp, 1
            MirOperand *tmp = ob.buildVReg(ctx->getTypeTable()->i64(), "cmp_uge_tmp", nullptr, findClass("GPR64"));
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::SLTU64rr),
                           inst->getSourceRef(),
                           { tmp, effectiveLhs, effectiveRhs });
            MirOperand *imm1 = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(1)));
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::XORI64ri),
                           inst->getSourceRef(),
                           { dst, tmp, imm1 });
            break;
        }
        default:
            return false;
    }

    inst->eraseFromOwner();
    return true;
}

bool RiscV64TargetInstructionSelector::selectLOAD(MirBuilderContext *ctx, MirInstruction *inst)
{
    if (inst->getOperandCount() < 2)
    {
        return false;
    }

    auto *dst = inst->getOperand(0);
    auto *src = inst->getOperand(1);

    MirInstructionBuilder ib(ctx, inst, InsertionType::InsertBefore);
    MirOperandBuilder ob(ctx);

    bool isVector = (dst->getMirType() && dst->getMirType()->getKind() == MirTypeKind::Vector);
    bool isFloat = (dst->getMirType() && dst->getMirType()->getKind() == MirTypeKind::FloatingPoint);
    size_t sizeInBits = dst->getMirType() ? dst->getMirType()->getTotalSizeInBits() : 64;
    riscv64TargetInst::OpCode loadOp = riscv64TargetInst::LD;
    std::string_view dstClass = "GPR64";

    if (isVector)
    {
        std::string_view typeName = dst->getMirType()->getName();
        if (typeName.find("8") != std::string_view::npos && typeName.find("16") == std::string_view::npos)
        {
            loadOp = riscv64TargetInst::VLE8_V;
        }
        else if (typeName.find("16") != std::string_view::npos)
        {
            loadOp = riscv64TargetInst::VLE16_V;
        }
        else if (typeName.find("64") != std::string_view::npos)
        {
            loadOp = riscv64TargetInst::VLE64_V;
        }
        else
        {
            loadOp = riscv64TargetInst::VLE32_V;
        }
        dstClass = (sizeInBits > 128) ? "VR256" : "VR128";
        emitVsetvlIfNeeded(ctx, inst, dst->getMirType());
    }
    else if (isFloat)
    {
        if (sizeInBits == 32)
        {
            loadOp = riscv64TargetInst::FLW;
            dstClass = "FPR32";
        }
        else
        {
            loadOp = riscv64TargetInst::FLD;
            dstClass = "FPR64";
        }
    }
    else
    {
        if (sizeInBits <= 8)
        {
            loadOp = riscv64TargetInst::LB;
            dstClass = "GPR32";
        }
        else if (sizeInBits <= 16)
        {
            loadOp = riscv64TargetInst::LH;
            dstClass = "GPR32";
        }
        else if (sizeInBits <= 32)
        {
            loadOp = riscv64TargetInst::LW;
            dstClass = "GPR32";
        }
    }

    if (auto *r = dst->get<MirRegister>())
    {
        if (!r->getRegClass())
            r->setClass(findClass(dstClass));
    }

    MirOperand *baseOp = src;
    MirOperand *dispOp = nullptr;

    if (auto *r = src->get<MirRegister>())
    {
        if (!r->getRegClass())
            r->setClass(findClass("GPR64"));
        baseOp = r;
        dispOp = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(0)));
    }
    else if (auto *m = src->get<MirMemory>())
    {
        if (m->getBase() && !m->getBase()->getRegClass())
            m->getBase()->setClass(findClass("GPR64"));
        baseOp = m->getBase();
        dispOp = m->getDisplacement() ? static_cast<MirOperand *>(m->getDisplacement())
                                      : ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(0)));
    }
    else if (src->getType() == MirOperandType::Reference)
    {
        // Stack slot reference: base is s0 (FP)
        baseOp = ob.buildPhysReg(ctx->getTypeTable()->i64(), 8, "s0", findClass("GPR64"));
        dispOp = src;
    }

    if (!baseOp || !dispOp)
    {
        return false;
    }

    if (isVector)
    {
        MirOperand *addrOp = baseOp;
        bool hasNonZeroDisp = false;
        if (dispOp->getType() == MirOperandType::Integer)
        {
            if (dispOp->get<MirInteger>()->getValue().getI64() != 0)
                hasNonZeroDisp = true;
        }
        else
        {
            hasNonZeroDisp = true;
        }

        if (hasNonZeroDisp)
        {
            MirOperand *tmpAddr = ob.buildVReg(ctx->getTypeTable()->i64(), "vload_addr", nullptr, findClass("GPR64"));
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::ADDI64ri),
                           inst->getSourceRef(),
                           { tmpAddr, baseOp, dispOp });
            addrOp = tmpAddr;
        }

        ib.buildTarget(riscv64TargetInst::getTargetDesc(loadOp),
                       inst->getSourceRef(),
                       { dst, addrOp });
        inst->eraseFromOwner();
        return true;
    }

    ib.buildTarget(riscv64TargetInst::getTargetDesc(loadOp),
                   inst->getSourceRef(),
                   { dst, baseOp, dispOp });
    inst->eraseFromOwner();
    return true;
}

bool RiscV64TargetInstructionSelector::selectSTORE(MirBuilderContext *ctx, MirInstruction *inst)
{
    if (inst->getOperandCount() < 2)
    {
        return false;
    }

    auto *dest = inst->getOperand(0);
    auto *val = inst->getOperand(1);

    MirInstructionBuilder ib(ctx, inst, InsertionType::InsertBefore);
    MirOperandBuilder ob(ctx);

    bool isVector = (val->getMirType() && val->getMirType()->getKind() == MirTypeKind::Vector);
    bool isFloat = (val->getMirType() && val->getMirType()->getKind() == MirTypeKind::FloatingPoint);
    size_t sizeInBits = val->getMirType() ? val->getMirType()->getTotalSizeInBits() : 64;
    riscv64TargetInst::OpCode storeOp = riscv64TargetInst::SD;
    std::string_view valClass = "GPR64";

    if (isVector)
    {
        std::string_view typeName = val->getMirType()->getName();
        if (typeName.find("8") != std::string_view::npos && typeName.find("16") == std::string_view::npos)
        {
            storeOp = riscv64TargetInst::VSE8_V;
        }
        else if (typeName.find("16") != std::string_view::npos)
        {
            storeOp = riscv64TargetInst::VSE16_V;
        }
        else if (typeName.find("64") != std::string_view::npos)
        {
            storeOp = riscv64TargetInst::VSE64_V;
        }
        else
        {
            storeOp = riscv64TargetInst::VSE32_V;
        }
        valClass = (sizeInBits > 128) ? "VR256" : "VR128";
        emitVsetvlIfNeeded(ctx, inst, val->getMirType());
    }
    else if (isFloat)
    {
        if (sizeInBits == 32)
        {
            storeOp = riscv64TargetInst::FSW;
            valClass = "FPR32";
        }
        else
        {
            storeOp = riscv64TargetInst::FSD;
            valClass = "FPR64";
        }
    }
    else
    {
        if (sizeInBits <= 8)
        {
            storeOp = riscv64TargetInst::SB;
            valClass = "GPR32";
        }
        else if (sizeInBits <= 16)
        {
            storeOp = riscv64TargetInst::SH;
            valClass = "GPR32";
        }
        else if (sizeInBits <= 32)
        {
            storeOp = riscv64TargetInst::SW;
            valClass = "GPR32";
        }
    }

    if (auto *r = val->get<MirRegister>())
    {
        if (!r->getRegClass())
            r->setClass(findClass(valClass));
    }

    MirOperand *baseOp = dest;
    MirOperand *dispOp = nullptr;

    if (auto *r = dest->get<MirRegister>())
    {
        if (!r->getRegClass())
            r->setClass(findClass("GPR64"));
        baseOp = r;
        dispOp = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(0)));
    }
    else if (auto *m = dest->get<MirMemory>())
    {
        if (m->getBase() && !m->getBase()->getRegClass())
            m->getBase()->setClass(findClass("GPR64"));
        baseOp = m->getBase();
        dispOp = m->getDisplacement() ? static_cast<MirOperand *>(m->getDisplacement())
                                      : ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(0)));
    }
    else if (dest->getType() == MirOperandType::Reference)
    {
        baseOp = ob.buildPhysReg(ctx->getTypeTable()->i64(), 8, "s0", findClass("GPR64"));
        dispOp = dest;
    }

    if (!baseOp || !dispOp)
    {
        return false;
    }

    if (isVector)
    {
        MirOperand *addrOp = baseOp;
        bool hasNonZeroDisp = false;
        if (dispOp->getType() == MirOperandType::Integer)
        {
            if (dispOp->get<MirInteger>()->getValue().getI64() != 0)
                hasNonZeroDisp = true;
        }
        else
        {
            hasNonZeroDisp = true;
        }

        if (hasNonZeroDisp)
        {
            MirOperand *tmpAddr = ob.buildVReg(ctx->getTypeTable()->i64(), "vstore_addr", nullptr, findClass("GPR64"));
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::ADDI64ri),
                           inst->getSourceRef(),
                           { tmpAddr, baseOp, dispOp });
            addrOp = tmpAddr;
        }

        ib.buildTarget(riscv64TargetInst::getTargetDesc(storeOp),
                       inst->getSourceRef(),
                       { val, addrOp });
        inst->eraseFromOwner();
        return true;
    }

    ib.buildTarget(riscv64TargetInst::getTargetDesc(storeOp),
                   inst->getSourceRef(),
                   { val, baseOp, dispOp });
    inst->eraseFromOwner();
    return true;
}

bool RiscV64TargetInstructionSelector::selectPHI(MirBuilderContext *ctx, MirInstruction *inst)
{
    if (inst->getOperandCount() < 1)
    {
        return false;
    }

    auto *dst = inst->getOperand(0)->get<MirRegister>();
    if (!dst)
    {
        inst->eraseFromOwner();
        return true;
    }

    MirBlock *currBlock = inst->getOwner();
    MirFunction *func = currBlock ? currBlock->getOwner() : nullptr;
    if (!func)
    {
        inst->eraseFromOwner();
        return true;
    }

    MirFunctionRegisterInfo *regInfo = func->getRegisterInfo();
    bool isUsed = false;
    if (regInfo)
    {
        isUsed = regInfo->getUseCount(dst->getRegId()) > 0;
    }
    else
    {
        for (MirBlock *b : func->getBlocks())
        {
            if (!b)
                continue;
            for (MirInstruction *i : b->getInstructions())
            {
                if (i == inst)
                    continue;
                for (MirOperand *op : i->getOperands())
                {
                    if (op && op->isOfType<MirRegister>() && op->get<MirRegister>()->getRegId() == dst->getRegId())
                    {
                        isUsed = true;
                        break;
                    }
                }
                if (isUsed)
                    break;
            }
            if (isUsed)
                break;
        }
    }

    if (!isUsed)
    {
        inst->eraseFromOwner();
        return true;
    }

    size_t sizeInBits = dst->getMirType() ? dst->getMirType()->getTotalSizeInBits() : 64;
    std::string_view gprClass = (sizeInBits == 64) ? "GPR64" : "GPR32";
    if (dst->getMirType())
    {
        if (dst->getMirType()->getKind() == MirTypeKind::Vector)
            gprClass = (sizeInBits > 128) ? "VR256" : "VR128";
        else if (dst->getMirType()->getKind() == MirTypeKind::FloatingPoint)
            gprClass = (sizeInBits == 32) ? "FPR32" : "FPR64";
    }
    if (!dst->getRegClass())
    {
        dst->setClass(findClass(gprClass));
    }

    const auto &predecessorBlocks = currBlock->getPredecessors();
    size_t predIdx = 0;
    for (MirBlock *predBlock : predecessorBlocks)
    {
        size_t opIdx = 1 + predIdx;
        predIdx++;

        if (!predBlock || opIdx >= inst->getOperandCount())
        {
            continue;
        }

        MirOperand *incoming = inst->getOperand(opIdx);
        auto *inReg = incoming ? incoming->get<MirRegister>() : nullptr;
        if (!inReg)
        {
            continue;
        }

        bool isParam = false;
        if (func)
        {
            for (MirRegister *param : func->getParameters())
            {
                if (param && param->getRegId() == inReg->getRegId())
                {
                    isParam = true;
                    break;
                }
            }
        }
        const bool isUndefined = inReg->getName() == "undef" ||
                (!isParam && inReg->isVirtual() && regInfo && regInfo->getDef(inReg->getRegId()) == nullptr);
        if (isUndefined)
        {
            continue;
        }

        if (!inReg->getRegClass())
        {
            inReg->setClass(findClass(gprClass));
        }

        auto it = predBlock->getInstructions().end();
        for (auto bit = predBlock->getInstructions().begin(); bit != predBlock->getInstructions().end(); ++bit)
        {
            MirInstructionFlags flags = (*bit)->getFlags();
            if ((*bit)->getTargetDesc())
            {
                flags = (*bit)->getTargetDesc()->getTargetFlags();
            }
            bool isBr = bool(flags & MirInstructionFlags::IsBranch) ||
                    bool(flags & MirInstructionFlags::IsTerminator) ||
                    ((*bit)->getOpCode() == MirInstructionOpCode::JMP) ||
                    ((*bit)->getOpCode() == MirInstructionOpCode::BR_COND);
            if (isBr)
            {
                it = bit;
                break;
            }
        }
        MirInstructionBuilder pib(ctx, predBlock, InsertionType::InsertBefore, it);
        pib.MOV(dst, inReg);
    }

    inst->eraseFromOwner();
    return true;
}

bool RiscV64TargetInstructionSelector::selectMOV(MirBuilderContext *ctx, MirInstruction *inst)
{
    if (inst->getOperandCount() < 2)
    {
        return false;
    }

    auto *dst = inst->getOperand(0);
    auto *src = inst->getOperand(1);

    MirInstructionBuilder ib(ctx, inst, InsertionType::InsertBefore);
    MirOperandBuilder ob(ctx);

    if (auto *r = dst->get<MirRegister>())
    {
        if (!r->getRegClass())
            r->setClass(findClass("GPR64"));
    }

    MirOperand *zeroReg = ob.buildPhysReg(ctx->getTypeTable()->i64(), 0, "zero", findClass("GPR64"));

    // 1. Reference (global, stack, function)
    if (src->getType() == MirOperandType::Reference)
    {
        auto *ref = src->get<MirReference>();
        if (ref && ref->isStackFrameObject())
        {
            MirOperand *s0Reg = ob.buildPhysReg(ctx->getTypeTable()->i64(), 8, "s0", findClass("GPR64"));
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::ADDI64ri),
                           inst->getSourceRef(),
                           { dst, s0Reg, src });
            inst->eraseFromOwner();
            return true;
        }
        // Global or function reference: LUI %hi(sym) + ADDI %lo(sym) (medlow 2-insn pair)
        MirOperand *hiTmp = ob.buildVReg(ctx->getTypeTable()->i64(), "hi20", nullptr, findClass("GPR64"));
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::LUI),
                       inst->getSourceRef(),
                       { hiTmp, src });
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::ADDI64ri),
                       inst->getSourceRef(),
                       { dst, hiTmp, src });
        inst->eraseFromOwner();
        return true;
    }

    // 2. Runtime symbol
    if (src->getType() == MirOperandType::RuntimeSymbol)
    {
        auto *rtSym = static_cast<MirRuntimeSymbol *>(src);
        std::string_view symName = rtSym->getSymbolName();
        MirFunction *fn = nullptr;
        for (MirFunction *f : ctx->getFunctions())
        {
            if (f->getName() == symName)
            {
                fn = f;
                break;
            }
        }
        if (!fn)
        {
            MirFunctionBuilder fb(ctx);
            fn = fb.declare(ctx->getTypeTable()->_void(), std::initializer_list<MirType*>{}, symName, MirLinkage::External);
        }
        MirOperand *ref = ob.buildRef(fn);
        MirOperand *hiTmp = ob.buildVReg(ctx->getTypeTable()->i64(), "hi20", nullptr, findClass("GPR64"));
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::LUI),
                       inst->getSourceRef(),
                       { hiTmp, ref });
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::ADDI64ri),
                       inst->getSourceRef(),
                       { dst, hiTmp, ref });
        inst->eraseFromOwner();
        return true;
    }

    // 3. Register to register move
    if (src->getType() == MirOperandType::Register)
    {
        auto *rSrc = src->get<MirRegister>();
        auto *rDst = dst->get<MirRegister>();
        bool isFpr = false;
        bool isVr = false;
        if ((src->getMirType() && src->getMirType()->getKind() == MirTypeKind::Vector) ||
            (dst->getMirType() && dst->getMirType()->getKind() == MirTypeKind::Vector))
        {
            isVr = true;
        }
        else if (rSrc && rSrc->getRegClass())
        {
            std::string_view clsName = rSrc->getRegClass()->getName();
            isVr = (clsName.find("VR") != std::string_view::npos);
            isFpr = (clsName.find("FPR") != std::string_view::npos);
        }
        else if (rDst && rDst->getRegClass())
        {
            std::string_view clsName = rDst->getRegClass()->getName();
            isVr = (clsName.find("VR") != std::string_view::npos);
            isFpr = (clsName.find("FPR") != std::string_view::npos);
        }
        else if (src->getMirType())
        {
            if (src->getMirType()->getKind() == MirTypeKind::Vector)
                isVr = true;
            else if (src->getMirType()->getKind() == MirTypeKind::FloatingPoint)
                isFpr = true;
        }
        else if (dst->getMirType())
        {
            if (dst->getMirType()->getKind() == MirTypeKind::Vector)
                isVr = true;
            else if (dst->getMirType()->getKind() == MirTypeKind::FloatingPoint)
                isFpr = true;
        }

        if (isVr)
        {
            MirType *vecTy = dst->getMirType() ? dst->getMirType() : src->getMirType();
            std::string_view vrClass = (vecTy && vecTy->getTotalSizeInBits() > 128) ? "VR256" : "VR128";
            MirRegisterClass *targetCls = findClass(vrClass);
            if (rDst && rDst->isVirtual() && rDst->getRegClass() != targetCls)
                rDst->setClass(targetCls);
            if (rSrc && rSrc->isVirtual() && rSrc->getRegClass() != targetCls)
                rSrc->setClass(targetCls);
            emitVsetvlIfNeeded(ctx, inst, vecTy);
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::VMV_VV),
                           inst->getSourceRef(),
                           { dst, src });
        }
        else if (isFpr)
        {
            size_t sizeInBits = src->getMirType() ? src->getMirType()->getTotalSizeInBits() :
                               (dst->getMirType() ? dst->getMirType()->getTotalSizeInBits() : 64);
            std::string_view fprClass = (sizeInBits == 32) ? "FPR32" : "FPR64";
            if (rDst && !rDst->getRegClass())
                rDst->setClass(findClass(fprClass));
            if (rSrc && !rSrc->getRegClass())
                rSrc->setClass(findClass(fprClass));

            auto fmvOp = (sizeInBits == 32) ? riscv64TargetInst::FMV_S : riscv64TargetInst::FMV_D;
            ib.buildTarget(riscv64TargetInst::getTargetDesc(fmvOp),
                           inst->getSourceRef(),
                           { dst, src });
        }
        else
        {
            if (rSrc && !rSrc->getRegClass())
                rSrc->setClass(findClass("GPR64"));
            MirOperand *imm0 = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(0)));
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::ADDI64ri),
                           inst->getSourceRef(),
                           { dst, src, imm0 });
        }
        inst->eraseFromOwner();
        return true;
    }

    // 4. Integer immediate
    if (src->getType() == MirOperandType::Integer)
    {
        int64_t val = src->get<MirInteger>()->getValue().getI64();
        if (val >= -2048 && val <= 2047)
        {
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::ADDI64ri),
                           inst->getSourceRef(),
                           { dst, zeroReg, src });
        }
        else
        {
            int32_t val32 = static_cast<int32_t>(val);
            int32_t hi20 = (val32 + 0x800) >> 12;
            int32_t lo12 = val32 - (hi20 << 12);
            MirOperand *hiImm = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(hi20)));
            MirOperand *loImm = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(lo12)));
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::LUI),
                           inst->getSourceRef(),
                           { dst, hiImm });
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::ADDI64ri),
                           inst->getSourceRef(),
                           { dst, dst, loImm });
        }
        inst->eraseFromOwner();
        return true;
    }

    return false;
}

bool RiscV64TargetInstructionSelector::selectFCMP(MirBuilderContext *ctx, MirInstruction *inst)
{
    if (inst->getOperandCount() < 3)
    {
        return false;
    }

    auto *dst = inst->getOperand(0);
    auto *lhs = inst->getOperand(1);
    auto *rhs = inst->getOperand(2);

    MirInstructionBuilder ib(ctx, inst, InsertionType::InsertBefore);

    bool is32 = (lhs->getMirType() && lhs->getMirType()->getTotalSizeInBits() == 32);
    std::string_view fprClass = is32 ? "FPR32" : "FPR64";

    if (auto *r = dst->get<MirRegister>())
    {
        if (!r->getRegClass())
            r->setClass(findClass("GPR64"));
    }
    if (auto *r = lhs->get<MirRegister>())
    {
        if (!r->getRegClass())
            r->setClass(findClass(fprClass));
    }
    if (auto *r = rhs->get<MirRegister>())
    {
        if (!r->getRegClass())
            r->setClass(findClass(fprClass));
    }

    auto fcmpOp = is32 ? riscv64TargetInst::FEQ_S : riscv64TargetInst::FEQ_D;
    ib.buildTarget(riscv64TargetInst::getTargetDesc(fcmpOp),
                   inst->getSourceRef(),
                   { dst, lhs, rhs });
    inst->eraseFromOwner();
    return true;
}

bool RiscV64TargetInstructionSelector::selectShift(MirBuilderContext *ctx, MirInstruction *inst)
{
    if (!ctx || !inst || inst->getOperandCount() < 3)
    {
        return false;
    }

    auto *dst = inst->getOperand(0);
    auto *src1 = inst->getOperand(1);
    auto *src2 = inst->getOperand(2);
    if (!dst || !src1 || !src2)
    {
        return false;
    }

    MirType *ty = dst->getMirType() ? dst->getMirType() : ctx->getTypeTable()->i64();
    bool is32 = (ty->getTotalSizeInBits() == 32);
    MirRegisterClass *cls = findClass(is32 ? "GPR32" : "GPR64");

    if (auto *r = dst->get<MirRegister>(); r && !r->getRegClass())
    {
        r->setClass(cls);
    }

    MirOperandBuilder ob(ctx);
    MirInstructionBuilder ib(ctx, inst, InsertionType::InsertBefore);

    // If src1 is an immediate, materialize it into a register first
    if (src1->getType() == MirOperandType::Integer)
    {
        int64_t val = src1->get<MirInteger>()->getValue().getI64();
        src1 = materializeImm(ctx, inst, ty, val);
    }
    else if (auto *r = src1->get<MirRegister>(); r && !r->getRegClass())
    {
        r->setClass(cls);
    }

    if (src2->getType() == MirOperandType::Integer)
    {
        int64_t shamt = src2->get<MirInteger>()->getValue().getI64() & (is32 ? 31 : 63);
        MirOperand *shImm = ob.buildInt(ty, FlexInt(shamt));
        riscv64TargetInst::OpCode op = riscv64TargetInst::SLLI64ri;
        switch (inst->getOpCode())
        {
            case MirInstructionOpCode::SHL:
                op = is32 ? riscv64TargetInst::SLLI32ri : riscv64TargetInst::SLLI64ri;
                break;
            case MirInstructionOpCode::SHR:
                op = is32 ? riscv64TargetInst::SRLI32ri : riscv64TargetInst::SRLI64ri;
                break;
            case MirInstructionOpCode::SAR:
                op = is32 ? riscv64TargetInst::SRAI32ri : riscv64TargetInst::SRAI64ri;
                break;
            default:
                return false;
        }
        ib.buildTarget(riscv64TargetInst::getTargetDesc(op),
                       inst->getSourceRef(),
                       { dst, src1, shImm });
        inst->eraseFromOwner();
        return true;
    }

    if (auto *r = src2->get<MirRegister>(); r && !r->getRegClass())
    {
        r->setClass(cls);
    }

    riscv64TargetInst::OpCode op = riscv64TargetInst::SLL64rr;
    switch (inst->getOpCode())
    {
        case MirInstructionOpCode::SHL:
            op = is32 ? riscv64TargetInst::SLL32rr : riscv64TargetInst::SLL64rr;
            break;
        case MirInstructionOpCode::SHR:
            op = is32 ? riscv64TargetInst::SRL32rr : riscv64TargetInst::SRL64rr;
            break;
        case MirInstructionOpCode::SAR:
            op = is32 ? riscv64TargetInst::SRA32rr : riscv64TargetInst::SRA64rr;
            break;
        default:
            return false;
    }
    ib.buildTarget(riscv64TargetInst::getTargetDesc(op),
                   inst->getSourceRef(),
                   { dst, src1, src2 });
    inst->eraseFromOwner();
    return true;
}

bool RiscV64TargetInstructionSelector::selectUnary(MirBuilderContext *ctx, MirInstruction *inst)
{
    if (!ctx || !inst || inst->getOperandCount() < 2)
    {
        return false;
    }

    auto *dst = inst->getOperand(0);
    auto *src = inst->getOperand(1);
    if (!dst || !src)
    {
        return false;
    }

    MirType *ty = dst->getMirType() ? dst->getMirType() : ctx->getTypeTable()->i64();
    bool is32 = (ty->getTotalSizeInBits() == 32);
    MirRegisterClass *cls = findClass(is32 ? "GPR32" : "GPR64");

    if (auto *r = dst->get<MirRegister>(); r && !r->getRegClass())
        r->setClass(cls);
    if (auto *r = src->get<MirRegister>(); r && !r->getRegClass())
        r->setClass(cls);

    MirOperandBuilder ob(ctx);
    MirInstructionBuilder ib(ctx, inst, InsertionType::InsertBefore);

    if (inst->getOpCode() == MirInstructionOpCode::NEG)
    {
        MirRegister *zeroReg = ob.buildPhysReg(ty, 0, "zero", cls);
        auto subOp = is32 ? riscv64TargetInst::SUB32rr : riscv64TargetInst::SUB64rr;
        ib.buildTarget(riscv64TargetInst::getTargetDesc(subOp),
                       inst->getSourceRef(),
                       { dst, zeroReg, src });
        inst->eraseFromOwner();
        return true;
    }
    if (inst->getOpCode() == MirInstructionOpCode::NOT)
    {
        MirOperand *negOne = ob.buildInt(ty, FlexInt(static_cast<int64_t>(-1)));
        auto xorOp = is32 ? riscv64TargetInst::XOR32ri : riscv64TargetInst::XORI64ri;
        ib.buildTarget(riscv64TargetInst::getTargetDesc(xorOp),
                       inst->getSourceRef(),
                       { dst, src, negOne });
        inst->eraseFromOwner();
        return true;
    }
    return false;
}

bool RiscV64TargetInstructionSelector::trySelectAluImmFold(MirBuilderContext *ctx, MirInstruction *inst)
{
    if (!ctx || !inst || inst->getOperandCount() < 3)
    {
        return false;
    }

    auto *dst = inst->getOperand(0);
    auto *lhs = inst->getOperand(1);
    auto *rhs = inst->getOperand(2);
    if (!dst || !lhs || !rhs)
    {
        return false;
    }

    MirType *ty = dst->getMirType();
    if (!ty || ty->getKind() == MirTypeKind::FloatingPoint || ty->getKind() == MirTypeKind::Vector)
    {
        return false;
    }

    const size_t bits = ty->getTotalSizeInBits();
    if (bits != 32 && bits != 64)
    {
        return false;
    }
    const bool is64 = (bits == 64);
    const std::string_view gprClass = is64 ? "GPR64" : "GPR32";
    const auto op = inst->getOpCode();
    const bool isCommutative = (op == MirInstructionOpCode::ADD || op == MirInstructionOpCode::AND ||
                                op == MirInstructionOpCode::OR || op == MirInstructionOpCode::XOR);

    MirInstruction *foldedMov = nullptr;
    int64_t immVal = 0;
    MirOperand *regSrc = nullptr;

    auto fitsForOp = [op](int64_t v) -> bool
    {
        if (op == MirInstructionOpCode::SUB)
        {
            return v >= -2047 && v <= 2048; // -v fits in simm12 [-2048, 2047]
        }
        return fitsSimm12(v);
    };

    if (lhs->getType() == MirOperandType::Register &&
        findFoldableRvImm(inst, rhs, is64, foldedMov, immVal) && fitsForOp(immVal))
    {
        regSrc = lhs;
    }
    else if (isCommutative && rhs->getType() == MirOperandType::Register &&
             findFoldableRvImm(inst, lhs, is64, foldedMov, immVal) && fitsForOp(immVal))
    {
        regSrc = rhs;
    }
    else
    {
        return false;
    }

    riscv64TargetInst::OpCode targetOp = riscv64TargetInst::ADDI64ri;
    int64_t encodedImm = immVal;
    MirType *immTy = is64 ? ctx->getTypeTable()->i64() : ctx->getTypeTable()->i32();
    switch (op)
    {
        case MirInstructionOpCode::ADD:
            targetOp = is64 ? riscv64TargetInst::ADDI64ri : riscv64TargetInst::ADDI32ri;
            break;
        case MirInstructionOpCode::SUB:
            targetOp = is64 ? riscv64TargetInst::ADDI64ri : riscv64TargetInst::ADDI32ri;
            encodedImm = -immVal;
            break;
        case MirInstructionOpCode::AND:
            targetOp = riscv64TargetInst::ANDI64ri;
            immTy = ctx->getTypeTable()->i64();
            break;
        case MirInstructionOpCode::OR:
            targetOp = riscv64TargetInst::ORI64ri;
            immTy = ctx->getTypeTable()->i64();
            break;
        case MirInstructionOpCode::XOR:
            targetOp = riscv64TargetInst::XORI64ri;
            immTy = ctx->getTypeTable()->i64();
            break;
        default:
            return false;
    }

    if (auto *r = dst->get<MirRegister>(); r && !r->getRegClass())
        r->setClass(findClass(gprClass));
    if (auto *r = regSrc->get<MirRegister>(); r && !r->getRegClass())
        r->setClass(findClass(gprClass));

    MirOperandBuilder ob(ctx);
    MirInstructionBuilder ib(ctx, inst, InsertionType::InsertBefore);
    MirOperand *immOp = ob.buildInt(immTy, FlexInt(encodedImm));
    ib.buildTarget(riscv64TargetInst::getTargetDesc(targetOp),
                   inst->getSourceRef(),
                   { dst, regSrc, immOp });
    if (foldedMov)
    {
        foldedMov->eraseFromOwner();
    }
    inst->eraseFromOwner();
    return true;
}

bool RiscV64TargetInstructionSelector::selectImmFallback(MirBuilderContext *ctx, MirInstruction *inst)
{
    if (!ctx || !inst || inst->getOperandCount() < 2)
    {
        return false;
    }

    // Fast path: SUB dst, src1, imm where -imm fits in simm12 -> ADDI dst, src1, -imm
    if (inst->getOpCode() == MirInstructionOpCode::SUB && inst->getOperandCount() >= 3)
    {
        auto *dst = inst->getOperand(0);
        auto *src1 = inst->getOperand(1);
        auto *src2 = inst->getOperand(2);
        if (src1 && src1->getType() == MirOperandType::Register &&
            src2 && src2->getType() == MirOperandType::Integer)
        {
            int64_t val = src2->get<MirInteger>()->getValue().getI64();
            if (val >= -2047 && val <= 2048)
            {
                bool is32 = (dst && dst->getMirType() && dst->getMirType()->getTotalSizeInBits() == 32);
                auto *cls = findClass(is32 ? "GPR32" : "GPR64");
                if (auto *r = dst->get<MirRegister>(); r && !r->getRegClass())
                    r->setClass(cls);
                if (auto *r = src1->get<MirRegister>(); r && !r->getRegClass())
                    r->setClass(cls);

                MirOperandBuilder ob(ctx);
                MirInstructionBuilder ib(ctx, inst, InsertionType::InsertBefore);
                MirType *immTy = is32 ? ctx->getTypeTable()->i32() : ctx->getTypeTable()->i64();
                MirOperand *negImm = ob.buildInt(immTy, FlexInt(-val));
                auto addiOp = is32 ? riscv64TargetInst::ADDI32ri : riscv64TargetInst::ADDI64ri;
                ib.buildTarget(riscv64TargetInst::getTargetDesc(addiOp),
                               inst->getSourceRef(),
                               { dst, src1, negImm });
                inst->eraseFromOwner();
                return true;
            }
        }
    }

    // Generic fallback: materialize any immediate source operand into a register of matching type
    // and retry generated pattern selection.
    bool materializedAny = false;
    MirOperandBuilder ob(ctx);
    MirInstructionBuilder ib(ctx, inst, InsertionType::InsertBefore);

    for (size_t i = 1; i < inst->getOperandCount(); ++i)
    {
        MirOperand *op = inst->getOperand(i);
        if (!op || op->getType() != MirOperandType::Integer)
        {
            continue;
        }

        MirType *ty = op->getMirType() ? op->getMirType() : ctx->getTypeTable()->i64();
        int64_t val = op->get<MirInteger>()->getValue().getI64();
        MirOperand *reg = materializeImm(ctx, inst, ty, val);
        ib.setOperand(inst, i, reg);
        materializedAny = true;
    }

    if (materializedAny)
    {
        return riscv64InstructionSelector::select(ctx, inst);
    }

    return false;
}

MirOperand *RiscV64TargetInstructionSelector::materializeImm(MirBuilderContext *ctx,
                                                             MirInstruction *anchor,
                                                             MirType *ty,
                                                             int64_t val)
{
    MirType *effTy = ty ? ty : ctx->getTypeTable()->i64();
    bool is32 = (effTy->getTotalSizeInBits() == 32);
    MirRegisterClass *cls = findClass(is32 ? "GPR32" : "GPR64");
    MirOperandBuilder ob(ctx);
    MirInstructionBuilder ib(ctx, anchor, InsertionType::InsertBefore);

    MirRegister *zeroReg = ob.buildPhysReg(effTy, 0, "zero", cls);
    if (val == 0)
    {
        return zeroReg;
    }

    MirRegister *tmp = ob.buildVReg(effTy, "", nullptr, cls);
    auto addiOp = is32 ? riscv64TargetInst::ADDI32ri : riscv64TargetInst::ADDI64ri;

    if (val >= -2048 && val <= 2047)
    {
        ib.buildTarget(riscv64TargetInst::getTargetDesc(addiOp),
                       anchor->getSourceRef(),
                       { tmp, zeroReg, ob.buildInt(effTy, FlexInt(val)) });
    }
    else if (is32 || (val >= INT32_MIN && val <= 0x7FFFF7FFLL))
    {
        // Note: on RV64, LUI sign-extends bit 31. Values in [0x7FFFF800, 0x7FFFFFFF]
        // have negative lo12 and hi20 == 0x80000, which would sign-extend negatively
        // with LUI+ADDI64ri, so 64-bit values above 0x7FFFF7FF use the full 64-bit path.
        int32_t val32 = static_cast<int32_t>(val);
        int32_t lo12 = static_cast<int32_t>(static_cast<uint32_t>(val32) << 20) >> 20;
        uint32_t hi20 = ((static_cast<uint32_t>(val32) - static_cast<uint32_t>(lo12)) >> 12) & 0xFFFFFu;
        MirOperand *hiOp = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(hi20)));
        MirOperand *loOp = ob.buildInt(effTy, FlexInt(static_cast<int64_t>(lo12)));
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::LUI),
                       anchor->getSourceRef(),
                       { tmp, hiOp });
        if (lo12 != 0)
        {
            ib.buildTarget(riscv64TargetInst::getTargetDesc(addiOp),
                           anchor->getSourceRef(),
                           { tmp, tmp, loOp });
        }
    }
    else
    {
        // Full 64-bit immediate materialization
        int64_t lo0 = static_cast<int64_t>(static_cast<uint64_t>(val) << 52) >> 52;
        int64_t v1 = (val >> 12) + ((val & 0x800) ? 1 : 0);
        int64_t lo1 = static_cast<int64_t>(static_cast<uint64_t>(v1) << 52) >> 52;
        int64_t v2 = (v1 >> 12) + ((v1 & 0x800) ? 1 : 0);
        int64_t lo2 = static_cast<int64_t>(static_cast<uint64_t>(v2) << 52) >> 52;
        int64_t v3 = (v2 >> 12) + ((v2 & 0x800) ? 1 : 0);

        MirType *i64Ty = ctx->getTypeTable()->i64();
        if (v3 >= -2048 && v3 <= 2047)
        {
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::ADDI64ri),
                           anchor->getSourceRef(),
                           { tmp, zeroReg, ob.buildInt(i64Ty, FlexInt(v3)) });
        }
        else
        {
            int32_t v3_32 = static_cast<int32_t>(v3);
            int32_t v3_lo = static_cast<int32_t>(static_cast<uint32_t>(v3_32) << 20) >> 20;
            uint32_t v3_hi = ((static_cast<uint32_t>(v3_32) - static_cast<uint32_t>(v3_lo)) >> 12) & 0xFFFFFu;
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::LUI),
                           anchor->getSourceRef(),
                           { tmp, ob.buildInt(i64Ty, FlexInt(static_cast<int64_t>(v3_hi))) });
            if (v3_lo != 0)
            {
                ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::ADDI64ri),
                               anchor->getSourceRef(),
                               { tmp, tmp, ob.buildInt(i64Ty, FlexInt(static_cast<int64_t>(v3_lo))) });
            }
        }

        MirOperand *sh12 = ob.buildInt(i64Ty, FlexInt(static_cast<int64_t>(12)));
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::SLLI64ri),
                       anchor->getSourceRef(),
                       { tmp, tmp, sh12 });
        if (lo2 != 0)
        {
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::ADDI64ri),
                           anchor->getSourceRef(),
                           { tmp, tmp, ob.buildInt(i64Ty, FlexInt(lo2)) });
        }
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::SLLI64ri),
                       anchor->getSourceRef(),
                       { tmp, tmp, sh12 });
        if (lo1 != 0)
        {
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::ADDI64ri),
                           anchor->getSourceRef(),
                           { tmp, tmp, ob.buildInt(i64Ty, FlexInt(lo1)) });
        }
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::SLLI64ri),
                       anchor->getSourceRef(),
                       { tmp, tmp, sh12 });
        if (lo0 != 0)
        {
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::ADDI64ri),
                           anchor->getSourceRef(),
                           { tmp, tmp, ob.buildInt(i64Ty, FlexInt(lo0)) });
        }
    }

    return tmp;
}

namespace
{

void parseVectorType(MirType *vecType, uint32_t &outVl, uint32_t &outSewBits, bool &outIsFloat, bool &outIs256)
{
    outVl = 4;
    outSewBits = 32;
    outIsFloat = false;
    outIs256 = false;
    if (!vecType)
        return;

    size_t totalBits = vecType->getTotalSizeInBits();
    outIs256 = (totalBits > 128);
    std::string_view name = vecType->getName();
    outIsFloat = (name.find('f') != std::string_view::npos);
    if (name.find("i8") != std::string_view::npos)
        outSewBits = 8;
    else if (name.find("i16") != std::string_view::npos)
        outSewBits = 16;
    else if (name.find("64") != std::string_view::npos)
        outSewBits = 64;
    else
        outSewBits = 32;

    outVl = static_cast<uint32_t>(totalBits / outSewBits);
    if (outVl == 0)
        outVl = 1;
}

uint32_t computeVtypei(uint32_t sewBits, bool is256, bool tailUndisturbed)
{
    uint32_t vsew = 0x10u; // e32
    if (sewBits == 8)
        vsew = 0x00u;
    else if (sewBits == 16)
        vsew = 0x08u;
    else if (sewBits == 64)
        vsew = 0x18u;

    uint32_t vlmul = is256 ? 0x01u : 0x00u; // m2 vs m1
    uint32_t policy = tailUndisturbed ? 0x80u : 0xC0u; // tu,ma vs ta,ma
    return policy | vsew | vlmul;
}

MirOperand *materializeScalarInt(MirBuilderContext *ctx,
                                 MirInstruction *anchor,
                                 const std::function<MirRegisterClass *(std::string_view)> &findCls,
                                 MirOperand *val)
{
    if (!val || val->getType() == MirOperandType::Register)
        return val;
    if (val->getType() != MirOperandType::Integer)
        return val;

    int64_t imm = val->get<MirInteger>()->getValue().getI64();
    MirOperandBuilder ob(ctx);
    MirRegister *zeroReg = ob.buildPhysReg(ctx->getTypeTable()->i64(), 0, "zero", findCls("GPR64"));
    if (imm == 0)
        return zeroReg;

    MirInstructionBuilder ib(ctx, anchor, InsertionType::InsertBefore);
    MirRegister *tmp = ob.buildVReg(ctx->getTypeTable()->i64(), "", nullptr, findCls("GPR64"));
    if (imm >= -2048 && imm <= 2047)
    {
        MirOperand *immOp = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(imm));
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::ADDI64ri),
                       anchor->getSourceRef(),
                       { tmp, zeroReg, immOp });
    }
    else
    {
        int64_t lo = (imm << 52) >> 52;
        int64_t hi = ((imm - lo) >> 12) & 0xFFFFF;
        MirOperand *hiOp = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(hi));
        MirOperand *loOp = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(lo));
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::LUI),
                       anchor->getSourceRef(),
                       { tmp, hiOp });
        if (lo != 0)
        {
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::ADDI64ri),
                           anchor->getSourceRef(),
                           { tmp, tmp, loOp });
        }
    }
    return tmp;
}

} // namespace

void RiscV64TargetInstructionSelector::emitVsetvlIfNeeded(MirBuilderContext *ctx,
                                                          MirInstruction *inst,
                                                          MirType *vecType,
                                                          bool tailUndisturbed)
{
    uint32_t vl = 4;
    uint32_t sewBits = 32;
    bool isFloat = false;
    bool is256 = false;
    parseVectorType(vecType, vl, sewBits, isFloat, is256);

    uint32_t vtypei = computeVtypei(sewBits, is256, tailUndisturbed);
    MirBlock *block = inst ? inst->getOwner() : nullptr;

    // Walk backwards in the current block to see if the most recent vsetvl already matches (vl, vtypei).
    // This is immune to ISel iteration order.
    if (block)
    {
        auto hasTargetId = [](const MirInstruction *m, riscv64TargetInst::OpCode op) -> bool
        {
            return m && m->getTargetDesc() && m->getTargetDesc()->getId() == static_cast<size_t>(op);
        };
        auto &instrs = block->getInstructions();
        auto it = instrs.begin();
        while (it != instrs.end() && *it != inst)
            ++it;
        if (it != instrs.end())
        {
            while (it != instrs.begin())
            {
                --it;
                MirInstruction *prev = *it;
                if (!prev)
                    continue;
                if ((!prev->getTargetDesc() && prev->getOpCode() == MirInstructionOpCode::CALL) ||
                    hasTargetId(prev, riscv64TargetInst::CALL))
                {
                    break;
                }
                if (hasTargetId(prev, riscv64TargetInst::VSETIVLI) && prev->getOperandCount() >= 3)
                {
                    auto *pVl = prev->getOperand(1)->get<MirInteger>();
                    auto *pVt = prev->getOperand(2)->get<MirInteger>();
                    if (pVl && pVt &&
                        static_cast<uint32_t>(pVl->getValue().getI64()) == vl &&
                        static_cast<uint32_t>(pVt->getValue().getI64()) == vtypei)
                    {
                        return;
                    }
                    break;
                }
                if (hasTargetId(prev, riscv64TargetInst::VSETVLI) && prev->getOperandCount() >= 3)
                {
                    auto *pVt = prev->getOperand(2)->get<MirInteger>();
                    if (pVt && static_cast<uint32_t>(pVt->getValue().getI64()) == vtypei && vl > 31 &&
                        it != instrs.begin())
                    {
                        auto it2 = it;
                        --it2;
                        MirInstruction *prev2 = *it2;
                        if (hasTargetId(prev2, riscv64TargetInst::ADDI64ri) && prev2->getOperandCount() >= 3)
                        {
                            auto *imm = prev2->getOperand(2)->get<MirInteger>();
                            if (imm && static_cast<uint32_t>(imm->getValue().getI64()) == vl)
                                return;
                        }
                    }
                    break;
                }
            }
        }
    }

    MirInstructionBuilder ib(ctx, inst, InsertionType::InsertBefore);
    MirOperandBuilder ob(ctx);
    MirRegister *zeroReg = ob.buildPhysReg(ctx->getTypeTable()->i64(), 0, "zero", findClass("GPR64"));
    MirOperand *vtypeOp = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(vtypei)));

    if (vl <= 31)
    {
        MirOperand *vlOp = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(vl)));
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::VSETIVLI),
                       inst->getSourceRef(),
                       { zeroReg, vlOp, vtypeOp });
    }
    else
    {
        MirRegister *tmpVl = ob.buildVReg(ctx->getTypeTable()->i64(), "", nullptr, findClass("GPR64"));
        MirOperand *vlOp = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(vl)));
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::ADDI64ri),
                       inst->getSourceRef(),
                       { tmpVl, zeroReg, vlOp });
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::VSETVLI),
                       inst->getSourceRef(),
                       { zeroReg, tmpVl, vtypeOp });
    }

    m_lastVsetBlock = block;
    m_lastVl = vl;
    m_lastVtype = vtypei;
    m_hasValidVtype = true;
}

bool RiscV64TargetInstructionSelector::selectVectorALU(MirBuilderContext *ctx, MirInstruction *inst)
{
    if (inst->getOperandCount() < 3)
    {
        return false;
    }

    auto *dst = inst->getOperand(0);
    auto *lhs = inst->getOperand(1);
    auto *rhs = inst->getOperand(2);

    MirType *vecTy = dst->getMirType() ? dst->getMirType() : lhs->getMirType();
    std::string_view vrClass = (vecTy && vecTy->getTotalSizeInBits() > 128) ? "VR256" : "VR128";

    MirRegisterClass *targetCls = findClass(vrClass);
    if (auto *r = dst->get<MirRegister>())
    {
        if (r->isVirtual() && r->getRegClass() != targetCls)
            r->setClass(targetCls);
    }
    if (auto *r = lhs->get<MirRegister>())
    {
        if (r->isVirtual() && r->getRegClass() != targetCls)
            r->setClass(targetCls);
    }
    if (auto *r = rhs->get<MirRegister>())
    {
        if (r->isVirtual() && r->getRegClass() != targetCls)
            r->setClass(targetCls);
    }

    uint32_t vl = 4, sewBits = 32;
    bool isFloat = false, is256 = false;
    parseVectorType(vecTy, vl, sewBits, isFloat, is256);

    riscv64TargetInst::OpCode op = riscv64TargetInst::VADD_VV;
    switch (inst->getOpCode())
    {
        case MirInstructionOpCode::VADD:
            op = isFloat ? riscv64TargetInst::VFADD_VV : riscv64TargetInst::VADD_VV;
            break;
        case MirInstructionOpCode::VSUB:
            op = isFloat ? riscv64TargetInst::VFSUB_VV : riscv64TargetInst::VSUB_VV;
            break;
        case MirInstructionOpCode::VMUL:
            op = isFloat ? riscv64TargetInst::VFMUL_VV : riscv64TargetInst::VMUL_VV;
            break;
        case MirInstructionOpCode::VDIV:
            op = isFloat ? riscv64TargetInst::VFDIV_VV : riscv64TargetInst::VDIV_VV;
            break;
        case MirInstructionOpCode::VAND:
            op = riscv64TargetInst::VAND_VV;
            break;
        case MirInstructionOpCode::VOR:
            op = riscv64TargetInst::VOR_VV;
            break;
        case MirInstructionOpCode::VXOR:
            op = riscv64TargetInst::VXOR_VV;
            break;
        case MirInstructionOpCode::VMIN:
            op = isFloat ? riscv64TargetInst::VFMIN_VV : riscv64TargetInst::VMIN_VV;
            break;
        case MirInstructionOpCode::VMAX:
            op = isFloat ? riscv64TargetInst::VFMAX_VV : riscv64TargetInst::VMAX_VV;
            break;
        default:
            return false;
    }

    emitVsetvlIfNeeded(ctx, inst, vecTy);

    MirInstructionBuilder ib(ctx, inst, InsertionType::InsertBefore);
    ib.buildTarget(riscv64TargetInst::getTargetDesc(op),
                   inst->getSourceRef(),
                   { dst, lhs, rhs });
    inst->eraseFromOwner();
    return true;
}

bool RiscV64TargetInstructionSelector::selectVNEG(MirBuilderContext *ctx, MirInstruction *inst)
{
    if (inst->getOperandCount() < 2)
        return false;

    auto *dst = inst->getOperand(0);
    auto *src = inst->getOperand(1);
    MirType *vecTy = dst->getMirType() ? dst->getMirType() : src->getMirType();
    std::string_view vrClass = (vecTy && vecTy->getTotalSizeInBits() > 128) ? "VR256" : "VR128";

    if (auto *r = dst->get<MirRegister>(); r && !r->getRegClass())
        r->setClass(findClass(vrClass));
    if (auto *r = src->get<MirRegister>(); r && !r->getRegClass())
        r->setClass(findClass(vrClass));

    uint32_t vl = 4, sewBits = 32;
    bool isFloat = false, is256 = false;
    parseVectorType(vecTy, vl, sewBits, isFloat, is256);

    emitVsetvlIfNeeded(ctx, inst, vecTy);
    MirInstructionBuilder ib(ctx, inst, InsertionType::InsertBefore);
    if (isFloat)
    {
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::VFNEG_V),
                       inst->getSourceRef(),
                       { dst, src });
    }
    else
    {
        MirOperandBuilder ob(ctx);
        MirOperand *imm0 = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(0)));
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::VRSUB_VI),
                       inst->getSourceRef(),
                       { dst, src, imm0 });
    }
    inst->eraseFromOwner();
    return true;
}

bool RiscV64TargetInstructionSelector::selectVNOT(MirBuilderContext *ctx, MirInstruction *inst)
{
    if (inst->getOperandCount() < 2)
        return false;

    auto *dst = inst->getOperand(0);
    auto *src = inst->getOperand(1);
    MirType *vecTy = dst->getMirType() ? dst->getMirType() : src->getMirType();
    std::string_view vrClass = (vecTy && vecTy->getTotalSizeInBits() > 128) ? "VR256" : "VR128";

    if (auto *r = dst->get<MirRegister>(); r && !r->getRegClass())
        r->setClass(findClass(vrClass));
    if (auto *r = src->get<MirRegister>(); r && !r->getRegClass())
        r->setClass(findClass(vrClass));

    emitVsetvlIfNeeded(ctx, inst, vecTy);
    MirInstructionBuilder ib(ctx, inst, InsertionType::InsertBefore);
    MirOperandBuilder ob(ctx);
    MirOperand *immNeg1 = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(31)));
    ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::VXOR_VI),
                   inst->getSourceRef(),
                   { dst, src, immNeg1 });
    inst->eraseFromOwner();
    return true;
}

bool RiscV64TargetInstructionSelector::selectVANDN(MirBuilderContext *ctx, MirInstruction *inst)
{
    if (inst->getOperandCount() < 3)
        return false;

    auto *dst = inst->getOperand(0);
    auto *src1 = inst->getOperand(1);
    auto *src2 = inst->getOperand(2);
    MirType *vecTy = dst->getMirType() ? dst->getMirType() : src1->getMirType();
    std::string_view vrClass = (vecTy && vecTy->getTotalSizeInBits() > 128) ? "VR256" : "VR128";

    if (auto *r = dst->get<MirRegister>(); r && !r->getRegClass())
        r->setClass(findClass(vrClass));
    if (auto *r = src1->get<MirRegister>(); r && !r->getRegClass())
        r->setClass(findClass(vrClass));
    if (auto *r = src2->get<MirRegister>(); r && !r->getRegClass())
        r->setClass(findClass(vrClass));

    emitVsetvlIfNeeded(ctx, inst, vecTy);
    MirInstructionBuilder ib(ctx, inst, InsertionType::InsertBefore);
    MirOperandBuilder ob(ctx);
    MirRegister *notSrc1 = ob.buildVReg(vecTy, "", nullptr, findClass(vrClass));
    MirOperand *immNeg1 = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(31)));
    ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::VXOR_VI),
                   inst->getSourceRef(),
                   { notSrc1, src1, immNeg1 });
    ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::VAND_VV),
                   inst->getSourceRef(),
                   { dst, notSrc1, src2 });
    inst->eraseFromOwner();
    return true;
}

bool RiscV64TargetInstructionSelector::selectVBROADCAST(MirBuilderContext *ctx, MirInstruction *inst)
{
    if (inst->getOperandCount() < 2)
        return false;

    auto *dst = inst->getOperand(0);
    auto *scalar = inst->getOperand(1);
    MirType *vecTy = dst->getMirType();
    std::string_view vrClass = (vecTy && vecTy->getTotalSizeInBits() > 128) ? "VR256" : "VR128";

    if (auto *r = dst->get<MirRegister>(); r && !r->getRegClass())
        r->setClass(findClass(vrClass));

    uint32_t vl = 4, sewBits = 32;
    bool isFloat = false, is256 = false;
    parseVectorType(vecTy, vl, sewBits, isFloat, is256);

    emitVsetvlIfNeeded(ctx, inst, vecTy);
    MirInstructionBuilder ib(ctx, inst, InsertionType::InsertBefore);

    if (isFloat)
    {
        if (auto *r = scalar->get<MirRegister>(); r && !r->getRegClass())
            r->setClass(findClass(sewBits == 32 ? "FPR32" : "FPR64"));
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::VFMV_V_F),
                       inst->getSourceRef(),
                       { dst, scalar });
    }
    else
    {
        MirOperand *effScalar = materializeScalarInt(
                ctx, inst, [&](std::string_view n) { return findClass(n); }, scalar);
        if (auto *r = effScalar->get<MirRegister>(); r && !r->getRegClass())
            r->setClass(findClass(sewBits <= 32 ? "GPR32" : "GPR64"));
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::VMV_V_X),
                       inst->getSourceRef(),
                       { dst, effScalar });
    }
    inst->eraseFromOwner();
    return true;
}

bool RiscV64TargetInstructionSelector::selectVEXTRACT(MirBuilderContext *ctx, MirInstruction *inst)
{
    if (inst->getOperandCount() < 3)
        return false;

    auto *dst = inst->getOperand(0);
    auto *src = inst->getOperand(1);
    auto *idxOp = inst->getOperand(2);
    if (idxOp->getType() != MirOperandType::Integer)
        return false;

    int64_t idx = idxOp->get<MirInteger>()->getValue().getI64();
    MirType *vecTy = src->getMirType();
    std::string_view vrClass = (vecTy && vecTy->getTotalSizeInBits() > 128) ? "VR256" : "VR128";
    uint32_t vl = 4, sewBits = 32;
    bool isFloat = false, is256 = false;
    parseVectorType(vecTy, vl, sewBits, isFloat, is256);

    if (auto *r = src->get<MirRegister>(); r && !r->getRegClass())
        r->setClass(findClass(vrClass));
    if (auto *r = dst->get<MirRegister>(); r && !r->getRegClass())
    {
        if (isFloat)
            r->setClass(findClass(sewBits == 32 ? "FPR32" : "FPR64"));
        else
            r->setClass(findClass(sewBits <= 32 ? "GPR32" : "GPR64"));
    }

    emitVsetvlIfNeeded(ctx, inst, vecTy);
    MirInstructionBuilder ib(ctx, inst, InsertionType::InsertBefore);
    MirOperandBuilder ob(ctx);

    MirOperand *extractSrc = src;
    if (idx > 0)
    {
        MirRegister *tmp = ob.buildVReg(vecTy, "", nullptr, findClass(vrClass));
        MirOperand *immIdx = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(idx & 0x1F));
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::VSLIDEDOWN_VI),
                       inst->getSourceRef(),
                       { tmp, src, immIdx });
        extractSrc = tmp;
    }

    ib.buildTarget(riscv64TargetInst::getTargetDesc(
                           isFloat ? riscv64TargetInst::VFMV_F_S : riscv64TargetInst::VMV_X_S),
                   inst->getSourceRef(),
                   { dst, extractSrc });
    inst->eraseFromOwner();
    return true;
}

bool RiscV64TargetInstructionSelector::selectVINSERT(MirBuilderContext *ctx, MirInstruction *inst)
{
    if (inst->getOperandCount() < 4)
        return false;

    auto *dst = inst->getOperand(0);
    auto *src = inst->getOperand(1);
    auto *val = inst->getOperand(2);
    auto *idxOp = inst->getOperand(3);
    if (idxOp->getType() != MirOperandType::Integer)
        return false;

    int64_t idx = idxOp->get<MirInteger>()->getValue().getI64();
    MirType *vecTy = dst->getMirType() ? dst->getMirType() : src->getMirType();
    std::string_view vrClass = (vecTy && vecTy->getTotalSizeInBits() > 128) ? "VR256" : "VR128";
    uint32_t vl = 4, sewBits = 32;
    bool isFloat = false, is256 = false;
    parseVectorType(vecTy, vl, sewBits, isFloat, is256);

    if (auto *r = dst->get<MirRegister>(); r && !r->getRegClass())
        r->setClass(findClass(vrClass));
    if (auto *r = src->get<MirRegister>(); r && !r->getRegClass())
        r->setClass(findClass(vrClass));

    // Step 1: copy full source vector into dst with ta, ma
    emitVsetvlIfNeeded(ctx, inst, vecTy);
    MirInstructionBuilder ib(ctx, inst, InsertionType::InsertBefore);
    MirOperandBuilder ob(ctx);
    ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::VMV_VV),
                   inst->getSourceRef(),
                   { dst, src });

    MirOperand *effVal = isFloat ? val
                                 : materializeScalarInt(
                                           ctx, inst, [&](std::string_view n) { return findClass(n); }, val);
    if (auto *r = effVal->get<MirRegister>(); r && !r->getRegClass())
    {
        if (isFloat)
            r->setClass(findClass(sewBits == 32 ? "FPR32" : "FPR64"));
        else
            r->setClass(findClass(sewBits <= 32 ? "GPR32" : "GPR64"));
    }

    MirRegister *zeroReg = ob.buildPhysReg(ctx->getTypeTable()->i64(), 0, "zero", findClass("GPR64"));
    uint32_t tuVtypei = computeVtypei(sewBits, is256, /*tailUndisturbed=*/true);
    MirOperand *tuVtypeOp = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(tuVtypei)));

    if (idx == 0)
    {
        MirOperand *vl1 = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(1)));
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::VSETIVLI),
                       inst->getSourceRef(),
                       { zeroReg, vl1, tuVtypeOp });
        ib.buildTarget(riscv64TargetInst::getTargetDesc(
                               isFloat ? riscv64TargetInst::VFMV_S_F : riscv64TargetInst::VMV_S_X),
                       inst->getSourceRef(),
                       { dst, effVal });
        m_lastVsetBlock = inst->getOwner();
        m_lastVl = 1;
        m_lastVtype = tuVtypei;
        m_hasValidVtype = true;
    }
    else
    {
        MirRegister *tmp = ob.buildVReg(vecTy, "", nullptr, findClass(vrClass));
        ib.buildTarget(riscv64TargetInst::getTargetDesc(
                               isFloat ? riscv64TargetInst::VFMV_S_F : riscv64TargetInst::VMV_S_X),
                       inst->getSourceRef(),
                       { tmp, effVal });

        uint32_t targetVl = static_cast<uint32_t>(idx + 1);
        if (targetVl <= 31)
        {
            MirOperand *vlOp = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(targetVl)));
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::VSETIVLI),
                           inst->getSourceRef(),
                           { zeroReg, vlOp, tuVtypeOp });
        }
        else
        {
            MirRegister *tmpVl = ob.buildVReg(ctx->getTypeTable()->i64(), "", nullptr, findClass("GPR64"));
            MirOperand *vlOp = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(targetVl)));
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::ADDI64ri),
                           inst->getSourceRef(),
                           { tmpVl, zeroReg, vlOp });
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::VSETVLI),
                           inst->getSourceRef(),
                           { zeroReg, tmpVl, tuVtypeOp });
        }
        MirOperand *immIdx = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(idx & 0x1F));
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::VSLIDEUP_VI),
                       inst->getSourceRef(),
                       { dst, tmp, immIdx });
        m_lastVsetBlock = inst->getOwner();
        m_lastVl = targetVl;
        m_lastVtype = tuVtypei;
        m_hasValidVtype = true;
    }

    inst->eraseFromOwner();
    return true;
}

bool RiscV64TargetInstructionSelector::selectVSHUFFLE(MirBuilderContext *ctx, MirInstruction *inst)
{
    if (inst->getOperandCount() < 4)
        return false;

    auto *dst = inst->getOperand(0);
    auto *src1 = inst->getOperand(1);
    auto *src2 = inst->getOperand(2);
    auto *maskOp = inst->getOperand(3);
    if (maskOp->getType() != MirOperandType::Integer)
        return false;

    int64_t mask = maskOp->get<MirInteger>()->getValue().getI64();
    MirType *vecTy = dst->getMirType() ? dst->getMirType() : src1->getMirType();
    std::string_view vrClass = (vecTy && vecTy->getTotalSizeInBits() > 128) ? "VR256" : "VR128";
    uint32_t vl = 4, sewBits = 32;
    bool isFloat = false, is256 = false;
    parseVectorType(vecTy, vl, sewBits, isFloat, is256);

    if (auto *r = dst->get<MirRegister>(); r && !r->getRegClass())
        r->setClass(findClass(vrClass));
    if (auto *r = src1->get<MirRegister>(); r && !r->getRegClass())
        r->setClass(findClass(vrClass));
    if (auto *r = src2->get<MirRegister>(); r && !r->getRegClass())
        r->setClass(findClass(vrClass));

    emitVsetvlIfNeeded(ctx, inst, vecTy);
    MirInstructionBuilder ib(ctx, inst, InsertionType::InsertBefore);
    MirOperandBuilder ob(ctx);

    if (mask >= 0 && mask < static_cast<int64_t>(vl) && mask < 32)
    {
        MirOperand *immIdx = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(mask));
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::VRGATHER_VI),
                       inst->getSourceRef(),
                       { dst, src1, immIdx });
        inst->eraseFromOwner();
        return true;
    }

    // Build per-lane index vector in tmpIdx and emit VRGATHER_VV
    MirRegister *tmpIdx = ob.buildVReg(vecTy, "", nullptr, findClass(vrClass));
    MirRegister *zeroReg = ob.buildPhysReg(ctx->getTypeTable()->i64(), 0, "zero", findClass("GPR64"));
    uint32_t tuVtypei = computeVtypei(sewBits, is256, /*tailUndisturbed=*/true);
    MirOperand *tuVtypeOp = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(tuVtypei)));

    uint32_t bitsPerLane = (vl <= 2) ? 1 : (vl <= 4) ? 2 : (vl <= 8) ? 3 : (vl <= 16) ? 4 : 5;
    uint64_t laneMask = (1ULL << bitsPerLane) - 1ULL;

    MirOperand *idx0 = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(static_cast<uint64_t>(mask) & laneMask)));
    MirOperand *reg0 = materializeScalarInt(ctx, inst, [&](std::string_view n) { return findClass(n); }, idx0);
    ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::VMV_V_X),
                   inst->getSourceRef(),
                   { tmpIdx, reg0 });

    for (uint32_t lane = 1; lane < vl; ++lane)
    {
        uint32_t shift = lane * bitsPerLane;
        uint64_t laneIdx = (shift < 64) ? ((static_cast<uint64_t>(mask) >> shift) & laneMask) : 0ULL;
        MirOperand *immLane = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(laneIdx)));
        MirOperand *regLane = materializeScalarInt(ctx, inst, [&](std::string_view n) { return findClass(n); }, immLane);
        MirRegister *elemVec = ob.buildVReg(vecTy, "", nullptr, findClass(vrClass));
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::VMV_S_X),
                       inst->getSourceRef(),
                       { elemVec, regLane });

        uint32_t curVl = lane + 1;
        if (curVl <= 31)
        {
            MirOperand *vlOp = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(curVl)));
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::VSETIVLI),
                           inst->getSourceRef(),
                           { zeroReg, vlOp, tuVtypeOp });
        }
        else
        {
            MirRegister *tmpVl = ob.buildVReg(ctx->getTypeTable()->i64(), "", nullptr, findClass("GPR64"));
            MirOperand *vlOp = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(curVl)));
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::ADDI64ri),
                           inst->getSourceRef(),
                           { tmpVl, zeroReg, vlOp });
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::VSETVLI),
                           inst->getSourceRef(),
                           { zeroReg, tmpVl, tuVtypeOp });
        }
        MirOperand *slideAmt = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(lane & 0x1F)));
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::VSLIDEUP_VI),
                       inst->getSourceRef(),
                       { tmpIdx, elemVec, slideAmt });
    }

    m_hasValidVtype = false;
    emitVsetvlIfNeeded(ctx, inst, vecTy);
    ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::VRGATHER_VV),
                   inst->getSourceRef(),
                   { dst, src1, tmpIdx });
    inst->eraseFromOwner();
    return true;
}

bool RiscV64TargetInstructionSelector::selectPUSH_REGS(MirBuilderContext *ctx, MirInstruction *inst)
{
    MirInstructionBuilder ib(ctx, inst, InsertionType::InsertBefore);
    MirOperandBuilder ob(ctx);
    const auto *descAddi = riscv64TargetInst::getTargetDesc(riscv64TargetInst::ADDI64ri);
    const auto *descSd = riscv64TargetInst::getTargetDesc(riscv64TargetInst::SD);

    MirRegister *spReg = ob.buildPhysReg(ctx->getTypeTable()->i64(), 2, "sp", findClass("GPR64"));
    MirInteger *neg16 = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(-16)));
    MirInteger *off0 = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(0)));

    if (inst->getOperandCount() == 0)
    {
        // Target-agnostic lowering: query calling convention descriptor dynamically
        MirFunction *func = (inst->getOwner() ? inst->getOwner()->getOwner() : nullptr);
        CallingConvDesc *cc = func ? func->getCallingConv() : nullptr;
        if (cc)
        {
            const auto &callees = cc->getAllCalleeSavedRegs();
            for (const auto &regRef : callees)
            {
                MirRegister *reg = ob.buildPhysReg(ctx->getTypeTable()->i64(), regRef.getId(), "", regRef.getClass());
                ib.buildTarget(descAddi, inst->getSourceRef(), { spReg, spReg, neg16 });
                ib.buildTarget(descSd, inst->getSourceRef(), { reg, spReg, off0 });
            }
        }
    }
    else
    {
        for (size_t i = 0; i < inst->getOperandCount(); ++i)
        {
            auto *op = inst->getOperand(i);
            if (auto *r = op->get<MirRegister>())
            {
                if (!r->getRegClass())
                    r->setClass(findClass("GPR64"));
            }
            ib.buildTarget(descAddi, inst->getSourceRef(), { spReg, spReg, neg16 });
            ib.buildTarget(descSd, inst->getSourceRef(), { op, spReg, off0 });
        }
    }

    inst->eraseFromOwner();
    return true;
}

bool RiscV64TargetInstructionSelector::selectPOP_REGS(MirBuilderContext *ctx, MirInstruction *inst)
{
    MirInstructionBuilder ib(ctx, inst, InsertionType::InsertBefore);
    MirOperandBuilder ob(ctx);
    const auto *descAddi = riscv64TargetInst::getTargetDesc(riscv64TargetInst::ADDI64ri);
    const auto *descLd = riscv64TargetInst::getTargetDesc(riscv64TargetInst::LD);

    MirRegister *spReg = ob.buildPhysReg(ctx->getTypeTable()->i64(), 2, "sp", findClass("GPR64"));
    MirInteger *pos16 = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(16)));
    MirInteger *off0 = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(0)));

    if (inst->getOperandCount() == 0)
    {
        // Target-agnostic lowering: pop in reverse order of callee-saved registers
        MirFunction *func = (inst->getOwner() ? inst->getOwner()->getOwner() : nullptr);
        CallingConvDesc *cc = func ? func->getCallingConv() : nullptr;
        if (cc)
        {
            const auto &callees = cc->getAllCalleeSavedRegs();
            for (auto it = callees.rbegin(); it != callees.rend(); ++it)
            {
                MirRegister *reg = ob.buildPhysReg(ctx->getTypeTable()->i64(), it->getId(), "", it->getClass());
                ib.buildTarget(descLd, inst->getSourceRef(), { reg, spReg, off0 });
                ib.buildTarget(descAddi, inst->getSourceRef(), { spReg, spReg, pos16 });
            }
        }
    }
    else
    {
        for (size_t i = 0; i < inst->getOperandCount(); ++i)
        {
            auto *op = inst->getOperand(i);
            if (auto *r = op->get<MirRegister>())
            {
                if (!r->getRegClass())
                    r->setClass(findClass("GPR64"));
            }
            ib.buildTarget(descLd, inst->getSourceRef(), { op, spReg, off0 });
            ib.buildTarget(descAddi, inst->getSourceRef(), { spReg, spReg, pos16 });
        }
    }

    inst->eraseFromOwner();
    return true;
}

bool RiscV64TargetInstructionSelector::selectTRUNC(MirBuilderContext *ctx, MirInstruction *inst)
{
    if (inst->getOperandCount() < 2)
        return false;

    auto *dst = inst->getOperand(0);
    auto *src = inst->getOperand(1);

    MirInstructionBuilder ib(ctx, inst, InsertionType::InsertBefore);
    MirOperandBuilder ob(ctx);

    if (auto *r = dst->get<MirRegister>())
    {
        if (!r->getRegClass())
            r->setClass(findClass("GPR64"));
    }

    if (src->getType() == MirOperandType::Integer)
    {
        MirRegister *zeroReg = ob.buildPhysReg(ctx->getTypeTable()->i64(), 0, "zero", findClass("GPR64"));
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::ADDI64ri),
                       inst->getSourceRef(),
                       { dst, zeroReg, src });
        inst->eraseFromOwner();
        return true;
    }

    if (auto *r = src->get<MirRegister>())
    {
        if (!r->getRegClass())
            r->setClass(findClass("GPR64"));
    }

    MirOperand *imm0 = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(0)));
    ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::ADDI64ri),
                   inst->getSourceRef(),
                   { dst, src, imm0 });
    inst->eraseFromOwner();
    return true;
}

namespace
{

MirFunctionRegisterInfo *getRegInfo(MirInstruction *inst)
{
    MirBlock *block = inst ? inst->getOwner() : nullptr;
    MirFunction *func = block ? block->getOwner() : nullptr;
    return func ? func->getRegisterInfo() : nullptr;
}

bool isTargetOp(const MirInstruction *inst, riscv64TargetInst::OpCode op)
{
    return inst && inst->getTargetDesc() &&
           inst->getTargetDesc()->getId() == static_cast<size_t>(op);
}

MirInstruction *getUniqueProducer(MirFunctionRegisterInfo *regInfo, MirOperand *op, bool &isOneUse)
{
    isOneUse = false;
    if (!regInfo || !op || op->getType() != MirOperandType::Register)
        return nullptr;
    auto *reg = op->get<MirRegister>();
    if (!reg)
        return nullptr;
    MirInstruction *def = regInfo->getDef(static_cast<MirId>(reg->getRegId()));
    if (!def)
        return nullptr;
    isOneUse = regInfo->hasOneUse(static_cast<MirId>(reg->getRegId()));
    return def;
}

bool getConstInt(MirFunctionRegisterInfo *regInfo, MirOperand *op, int64_t &outVal)
{
    if (!op)
        return false;
    if (op->getType() == MirOperandType::Integer)
    {
        if (auto *imm = op->get<MirInteger>())
        {
            outVal = imm->getValue().getI64();
            return true;
        }
        return false;
    }
    if (regInfo && op->getType() == MirOperandType::Register)
    {
        if (auto *reg = op->get<MirRegister>())
        {
            MirInstruction *def = regInfo->getDef(static_cast<MirId>(reg->getRegId()));
            if (isTargetOp(def, riscv64TargetInst::ADDI64ri) && def->getOperandCount() >= 3)
            {
                auto *rs1 = def->getOperand(1)->get<MirRegister>();
                auto *imm = def->getOperand(2)->get<MirInteger>();
                if (rs1 && rs1->isPhysical() && rs1->getRegId() == 0 && imm)
                {
                    outVal = imm->getValue().getI64();
                    return true;
                }
            }
            else if (def && !def->getTargetDesc() && def->getOpCode() == MirInstructionOpCode::MOV &&
                     def->getOperandCount() >= 2)
            {
                if (auto *imm = def->getOperand(1)->get<MirInteger>())
                {
                    outVal = imm->getValue().getI64();
                    return true;
                }
            }
        }
    }
    return false;
}

bool matchShiftLeftImm(MirFunctionRegisterInfo *regInfo,
                       MirInstruction *prod,
                       MirOperand *&outBase,
                       int64_t &outShamt)
{
    if (!prod || prod->getOperandCount() < 3)
        return false;
    if ((!prod->getTargetDesc() && prod->getOpCode() == MirInstructionOpCode::SHL) ||
        isTargetOp(prod, riscv64TargetInst::SLLI64ri) ||
        isTargetOp(prod, riscv64TargetInst::SLLI32ri))
    {
        if (getConstInt(regInfo, prod->getOperand(2), outShamt))
        {
            outBase = prod->getOperand(1);
            return true;
        }
    }
    return false;
}

bool matchShiftRightUnsignedImm(MirFunctionRegisterInfo *regInfo,
                                MirInstruction *prod,
                                MirOperand *&outBase,
                                int64_t &outShamt)
{
    if (!prod || prod->getOperandCount() < 3)
        return false;
    if ((!prod->getTargetDesc() && prod->getOpCode() == MirInstructionOpCode::SHR) ||
        isTargetOp(prod, riscv64TargetInst::SRLI64ri) ||
        isTargetOp(prod, riscv64TargetInst::SRLI32ri))
    {
        if (getConstInt(regInfo, prod->getOperand(2), outShamt))
        {
            outBase = prod->getOperand(1);
            return true;
        }
    }
    return false;
}

bool matchShiftRightUnsignedReg(MirInstruction *prod, MirOperand *&outBase, MirOperand *&outAmt)
{
    if (!prod || prod->getOperandCount() < 3)
        return false;
    if ((!prod->getTargetDesc() && prod->getOpCode() == MirInstructionOpCode::SHR) ||
        isTargetOp(prod, riscv64TargetInst::SRL64rr) ||
        isTargetOp(prod, riscv64TargetInst::SRL32rr))
    {
        if (prod->getOperand(2)->getType() == MirOperandType::Register)
        {
            outBase = prod->getOperand(1);
            outAmt = prod->getOperand(2);
            return true;
        }
    }
    return false;
}

bool matchShiftLeftReg(MirInstruction *prod, MirOperand *&outBase, MirOperand *&outAmt)
{
    if (!prod || prod->getOperandCount() < 3)
        return false;
    if ((!prod->getTargetDesc() && prod->getOpCode() == MirInstructionOpCode::SHL) ||
        isTargetOp(prod, riscv64TargetInst::SLL64rr) ||
        isTargetOp(prod, riscv64TargetInst::SLL32rr))
    {
        if (prod->getOperand(2)->getType() == MirOperandType::Register)
        {
            outBase = prod->getOperand(1);
            outAmt = prod->getOperand(2);
            return true;
        }
    }
    return false;
}

bool matchNot(MirFunctionRegisterInfo *regInfo, MirInstruction *prod, MirOperand *&outInner)
{
    if (!prod || prod->getOperandCount() < 3)
        return false;
    const bool isGenericXor = (!prod->getTargetDesc() && prod->getOpCode() == MirInstructionOpCode::XOR);
    if (isGenericXor ||
        isTargetOp(prod, riscv64TargetInst::XORI64ri) ||
        isTargetOp(prod, riscv64TargetInst::XOR32ri))
    {
        int64_t imm = 0;
        if (getConstInt(regInfo, prod->getOperand(2), imm) && imm == -1)
        {
            outInner = prod->getOperand(1);
            return true;
        }
        if (isGenericXor && getConstInt(regInfo, prod->getOperand(1), imm) && imm == -1)
        {
            outInner = prod->getOperand(2);
            return true;
        }
    }
    return false;
}

bool matchZextI32(MirInstruction *prod, MirOperand *&outSrc)
{
    if (!prod || prod->getOperandCount() < 2)
        return false;
    if (!prod->getTargetDesc() && prod->getOpCode() == MirInstructionOpCode::ZEXT)
    {
        MirType *srcTy = prod->getOperand(1)->getMirType();
        MirType *dstTy = prod->getOperand(0)->getMirType();
        if (srcTy && dstTy && srcTy->getTotalSizeInBits() == 32 && dstTy->getTotalSizeInBits() == 64)
        {
            outSrc = prod->getOperand(1);
            return true;
        }
    }
    else if (isTargetOp(prod, riscv64TargetInst::ADD_UW) && prod->getOperandCount() >= 3)
    {
        auto *rs2 = prod->getOperand(2)->get<MirRegister>();
        if (rs2 && rs2->isPhysical() && rs2->getRegId() == 0)
        {
            outSrc = prod->getOperand(1);
            return true;
        }
    }
    return false;
}

void eraseIfDead(MirInstruction *prod, bool wasOneUse)
{
    if (prod && wasOneUse)
    {
        prod->eraseFromOwner();
    }
}

} // namespace

bool RiscV64TargetInstructionSelector::selectZEXT(MirBuilderContext *ctx, MirInstruction *inst)
{
    if (inst->getOperandCount() < 2)
        return false;

    auto *dst = inst->getOperand(0);
    auto *src = inst->getOperand(1);
    MirType *srcTy = src->getMirType();
    MirType *dstTy = dst->getMirType();
    size_t srcBits = srcTy ? srcTy->getTotalSizeInBits() : 32;
    size_t dstBits = dstTy ? dstTy->getTotalSizeInBits() : 64;

    if (auto *r = dst->get<MirRegister>())
    {
        if (!r->getRegClass())
            r->setClass(findClass(dstBits <= 32 ? "GPR32" : "GPR64"));
    }
    if (auto *r = src->get<MirRegister>())
    {
        if (!r->getRegClass())
            r->setClass(findClass(srcBits <= 32 ? "GPR32" : "GPR64"));
    }
    src = materializeScalarInt(ctx, inst, [&](std::string_view n) { return findClass(n); }, src);

    MirInstructionBuilder ib(ctx, inst, InsertionType::InsertBefore);
    MirOperandBuilder ob(ctx);

    // Fold single-use same-block LOAD + ZEXT directly into LBU/LHU/LWU,
    // eliminating redundant slli+srli / andi 255 sequences.
    if ((srcBits == 8 || srcBits == 16 || (srcBits == 32 && dstBits == 64)))
    {
        if (MirInstruction *loadInst = findFoldableRvSingleUseLoad(inst, src))
        {
            MirOperand *addrSrc = loadInst->getOperand(1);
            MirOperand *baseOp = nullptr;
            MirOperand *dispOp = nullptr;
            if (auto *r = addrSrc->get<MirRegister>())
            {
                if (!r->getRegClass())
                    r->setClass(findClass("GPR64"));
                baseOp = r;
                dispOp = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(0)));
            }
            else if (auto *m = addrSrc->get<MirMemory>())
            {
                if (m->getBase() && !m->getBase()->getRegClass())
                    m->getBase()->setClass(findClass("GPR64"));
                baseOp = m->getBase();
                dispOp = m->getDisplacement() ? static_cast<MirOperand *>(m->getDisplacement())
                                              : ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(0)));
            }
            else if (addrSrc->getType() == MirOperandType::Reference)
            {
                baseOp = ob.buildPhysReg(ctx->getTypeTable()->i64(), 8, "s0", findClass("GPR64"));
                dispOp = addrSrc;
            }

            bool dispOk = (baseOp && dispOp);
            if (dispOk && dispOp->getType() == MirOperandType::Integer)
            {
                dispOk = fitsSimm12(dispOp->get<MirInteger>()->getValue().getI64());
            }
            if (dispOk)
            {
                riscv64TargetInst::OpCode loadOp = riscv64TargetInst::LWU;
                if (srcBits == 8)
                    loadOp = riscv64TargetInst::LBU;
                else if (srcBits == 16)
                    loadOp = riscv64TargetInst::LHU;

                ib.buildTarget(riscv64TargetInst::getTargetDesc(loadOp),
                               inst->getSourceRef(),
                               { dst, baseOp, dispOp });
                loadInst->eraseFromOwner();
                inst->eraseFromOwner();
                return true;
            }
        }
    }

    if (srcBits == 16 && m_targetDesc && m_targetDesc->hasExtension("zbb"))
    {
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::ZEXT_H),
                       inst->getSourceRef(),
                       { dst, src });
        inst->eraseFromOwner();
        return true;
    }

    if (srcBits == 32 && dstBits == 64 && m_targetDesc && m_targetDesc->hasExtension("zba"))
    {
        MirRegister *zeroReg = ob.buildPhysReg(ctx->getTypeTable()->i64(), 0, "zero", findClass("GPR64"));
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::ADD_UW),
                       inst->getSourceRef(),
                       { dst, src, zeroReg });
        inst->eraseFromOwner();
        return true;
    }

    if (srcBits <= 8)
    {
        uint64_t mask = (srcBits == 1) ? 1ULL : 0xFFULL;
        MirOperand *imm = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(mask)));
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::ANDI64ri),
                       inst->getSourceRef(),
                       { dst, src, imm });
        inst->eraseFromOwner();
        return true;
    }

    uint64_t shift = 64 - srcBits;
    MirRegister *tmp = ob.buildVReg(ctx->getTypeTable()->i64(), "", nullptr, findClass("GPR64"));
    MirOperand *shAmt = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(shift)));
    ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::SLLI64ri),
                   inst->getSourceRef(),
                   { tmp, src, shAmt });
    ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::SRLI64ri),
                   inst->getSourceRef(),
                   { dst, tmp, shAmt });
    inst->eraseFromOwner();
    return true;
}

bool RiscV64TargetInstructionSelector::selectSEXT(MirBuilderContext *ctx, MirInstruction *inst)
{
    if (inst->getOperandCount() < 2)
        return false;

    auto *dst = inst->getOperand(0);
    auto *src = inst->getOperand(1);
    MirType *srcTy = src->getMirType();
    MirType *dstTy = dst->getMirType();
    size_t srcBits = srcTy ? srcTy->getTotalSizeInBits() : 32;
    size_t dstBits = dstTy ? dstTy->getTotalSizeInBits() : 64;

    if (auto *r = dst->get<MirRegister>())
    {
        if (!r->getRegClass())
            r->setClass(findClass(dstBits <= 32 ? "GPR32" : "GPR64"));
    }
    if (auto *r = src->get<MirRegister>())
    {
        if (!r->getRegClass())
            r->setClass(findClass(srcBits <= 32 ? "GPR32" : "GPR64"));
    }
    src = materializeScalarInt(ctx, inst, [&](std::string_view n) { return findClass(n); }, src);

    MirInstructionBuilder ib(ctx, inst, InsertionType::InsertBefore);
    MirOperandBuilder ob(ctx);

    // Fold single-use same-block LOAD + SEXT directly into LB/LH/LW, which already
    // sign-extend to 64 bits on RV64 (eliminating redundant slli+srai / addiw 0).
    if ((srcBits == 8 || srcBits == 16 || (srcBits == 32 && dstBits == 64)))
    {
        if (MirInstruction *loadInst = findFoldableRvSingleUseLoad(inst, src))
        {
            MirOperand *addrSrc = loadInst->getOperand(1);
            MirOperand *baseOp = nullptr;
            MirOperand *dispOp = nullptr;
            if (auto *r = addrSrc->get<MirRegister>())
            {
                if (!r->getRegClass())
                    r->setClass(findClass("GPR64"));
                baseOp = r;
                dispOp = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(0)));
            }
            else if (auto *m = addrSrc->get<MirMemory>())
            {
                if (m->getBase() && !m->getBase()->getRegClass())
                    m->getBase()->setClass(findClass("GPR64"));
                baseOp = m->getBase();
                dispOp = m->getDisplacement() ? static_cast<MirOperand *>(m->getDisplacement())
                                              : ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(0)));
            }
            else if (addrSrc->getType() == MirOperandType::Reference)
            {
                baseOp = ob.buildPhysReg(ctx->getTypeTable()->i64(), 8, "s0", findClass("GPR64"));
                dispOp = addrSrc;
            }

            bool dispOk = (baseOp && dispOp);
            if (dispOk && dispOp->getType() == MirOperandType::Integer)
            {
                dispOk = fitsSimm12(dispOp->get<MirInteger>()->getValue().getI64());
            }
            if (dispOk)
            {
                riscv64TargetInst::OpCode loadOp = riscv64TargetInst::LW;
                if (srcBits == 8)
                    loadOp = riscv64TargetInst::LB;
                else if (srcBits == 16)
                    loadOp = riscv64TargetInst::LH;

                ib.buildTarget(riscv64TargetInst::getTargetDesc(loadOp),
                               inst->getSourceRef(),
                               { dst, baseOp, dispOp });
                loadInst->eraseFromOwner();
                inst->eraseFromOwner();
                return true;
            }
        }
    }

    if (m_targetDesc && m_targetDesc->hasExtension("zbb"))
    {
        if (srcBits == 8)
        {
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::SEXT_B),
                           inst->getSourceRef(),
                           { dst, src });
            inst->eraseFromOwner();
            return true;
        }
        if (srcBits == 16)
        {
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::SEXT_H),
                           inst->getSourceRef(),
                           { dst, src });
            inst->eraseFromOwner();
            return true;
        }
    }

    if (srcBits == 32 && dstBits == 64)
    {
        MirOperand *imm0 = ob.buildInt(ctx->getTypeTable()->i32(), FlexInt(static_cast<int64_t>(0)));
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::ADDI32ri),
                       inst->getSourceRef(),
                       { dst, src, imm0 });
        inst->eraseFromOwner();
        return true;
    }

    uint64_t shift = 64 - srcBits;
    MirRegister *tmp = ob.buildVReg(ctx->getTypeTable()->i64(), "", nullptr, findClass("GPR64"));
    MirOperand *shAmt = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(static_cast<int64_t>(shift)));
    ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::SLLI64ri),
                   inst->getSourceRef(),
                   { tmp, src, shAmt });
    ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::SRAI64ri),
                   inst->getSourceRef(),
                   { dst, tmp, shAmt });
    inst->eraseFromOwner();
    return true;
}

bool RiscV64TargetInstructionSelector::selectSELECT(MirBuilderContext *ctx, MirInstruction *inst)
{
    if (inst->getOperandCount() < 4)
        return false;

    auto *dst = inst->getOperand(0);
    auto *cond = inst->getOperand(1);
    auto *trueVal = inst->getOperand(2);
    auto *falseVal = inst->getOperand(3);

    MirType *dstTy = dst->getMirType();
    if (!dstTy || dstTy->getKind() != MirTypeKind::Integer || dstTy->getTotalSizeInBits() != 64)
        return false;

    if (!m_targetDesc || !m_targetDesc->hasExtension("zbb"))
        return false;

    MirFunctionRegisterInfo *regInfo = getRegInfo(inst);
    bool condOneUse = false;
    MirInstruction *cmp = getUniqueProducer(regInfo, cond, condOneUse);
    if (!cmp || cmp->getOperandCount() < 3)
        return false;

    auto sameReg = [](MirOperand *a, MirOperand *b) -> bool
    {
        auto *ra = a ? a->get<MirRegister>() : nullptr;
        auto *rb = b ? b->get<MirRegister>() : nullptr;
        return ra && rb && ra->getRegId() == rb->getRegId();
    };

    auto *lhs = cmp->getOperand(1);
    auto *rhs = cmp->getOperand(2);

    bool isNormal = sameReg(lhs, trueVal) && sameReg(rhs, falseVal);
    bool isSwapped = sameReg(lhs, falseVal) && sameReg(rhs, trueVal);
    if (!isNormal && !isSwapped)
        return false;

    riscv64TargetInst::OpCode targetOp{};
    if ((!cmp->getTargetDesc() && cmp->getOpCode() == MirInstructionOpCode::CMP_SLT) ||
        isTargetOp(cmp, riscv64TargetInst::SLT64rr))
        targetOp = isNormal ? riscv64TargetInst::MIN : riscv64TargetInst::MAX;
    else if ((!cmp->getTargetDesc() && cmp->getOpCode() == MirInstructionOpCode::CMP_ULT) ||
             isTargetOp(cmp, riscv64TargetInst::SLTU64rr))
        targetOp = isNormal ? riscv64TargetInst::MINU : riscv64TargetInst::MAXU;
    else if (!cmp->getTargetDesc() && cmp->getOpCode() == MirInstructionOpCode::CMP_SGT)
        targetOp = isNormal ? riscv64TargetInst::MAX : riscv64TargetInst::MIN;
    else if (!cmp->getTargetDesc() && cmp->getOpCode() == MirInstructionOpCode::CMP_UGT)
        targetOp = isNormal ? riscv64TargetInst::MAXU : riscv64TargetInst::MINU;
    else
        return false;

    if (auto *r = dst->get<MirRegister>())
    {
        if (!r->getRegClass())
            r->setClass(findClass("GPR64"));
    }

    MirInstructionBuilder ib(ctx, inst, InsertionType::InsertBefore);
    ib.buildTarget(riscv64TargetInst::getTargetDesc(targetOp), inst->getSourceRef(), { dst, lhs, rhs });
    inst->eraseFromOwner();
    eraseIfDead(cmp, condOneUse);
    return true;
}

bool RiscV64TargetInstructionSelector::trySelectBitmanip(MirBuilderContext *ctx, MirInstruction *inst)
{
    if (!m_targetDesc || inst->getTargetDesc() || inst->getOperandCount() < 3)
        return false;

    const bool hasZba = m_targetDesc->hasExtension("zba");
    const bool hasZbb = m_targetDesc->hasExtension("zbb");
    const bool hasZbs = m_targetDesc->hasExtension("zbs");
    if (!hasZba && !hasZbb && !hasZbs)
        return false;

    const MirInstructionOpCode opc = inst->getOpCode();
    if (opc != MirInstructionOpCode::ADD && opc != MirInstructionOpCode::AND &&
        opc != MirInstructionOpCode::OR && opc != MirInstructionOpCode::XOR &&
        opc != MirInstructionOpCode::SHL)
    {
        return false;
    }

    MirOperand *dst = inst->getOperand(0);
    MirOperand *lhs = inst->getOperand(1);
    MirOperand *rhs = inst->getOperand(2);
    MirType *dstTy = dst->getMirType();
    if (!dstTy || (dstTy->getKind() != MirTypeKind::Integer && dstTy->getKind() != MirTypeKind::Pointer))
        return false;

    const size_t bits = (dstTy->getKind() == MirTypeKind::Pointer) ? 64 : dstTy->getTotalSizeInBits();
    if (bits != 32 && bits != 64)
        return false;

    auto ensureClass = [&](MirOperand *op, const char *cls)
    {
        if (auto *r = op ? op->get<MirRegister>() : nullptr)
        {
            if (!r->getRegClass())
                r->setClass(findClass(cls));
        }
    };

    MirFunctionRegisterInfo *regInfo = getRegInfo(inst);
    MirInstructionBuilder ib(ctx, inst, InsertionType::InsertBefore);
    MirOperandBuilder ob(ctx);

    auto emitBinary = [&](riscv64TargetInst::OpCode targetOp, MirOperand *a, MirOperand *b, const char *cls,
                          MirInstruction *dead1 = nullptr, bool oneUse1 = false,
                          MirInstruction *dead2 = nullptr, bool oneUse2 = false) -> bool
    {
        ensureClass(dst, cls);
        ensureClass(a, cls);
        ensureClass(b, cls);
        ib.buildTarget(riscv64TargetInst::getTargetDesc(targetOp), inst->getSourceRef(), { dst, a, b });
        inst->eraseFromOwner();
        eraseIfDead(dead1, oneUse1);
        eraseIfDead(dead2, oneUse2);
        return true;
    };

    // 1. SHL(ZEXT(y:i32), k) -> SLLI_UW
    if (opc == MirInstructionOpCode::SHL && bits == 64 && hasZba)
    {
        bool lhsOneUse = false;
        MirInstruction *prod = getUniqueProducer(regInfo, lhs, lhsOneUse);
        MirOperand *inner = nullptr;
        int64_t shamt = 0;
        if (matchZextI32(prod, inner) && getConstInt(regInfo, rhs, shamt) && shamt >= 0 && shamt < 64)
        {
            ensureClass(dst, "GPR64");
            ensureClass(inner, "GPR64");
            MirOperand *immOp = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(shamt));
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::SLLI_UW),
                           inst->getSourceRef(),
                           { dst, inner, immOp });
            inst->eraseFromOwner();
            eraseIfDead(prod, lhsOneUse);
            return true;
        }
    }

    // 2. ADD patterns (Zba)
    if (opc == MirInstructionOpCode::ADD && bits == 64 && hasZba)
    {
        auto tryAddSide = [&](MirOperand *candSide, MirOperand *otherSide) -> bool
        {
            bool sideOneUse = false;
            MirInstruction *prod = getUniqueProducer(regInfo, candSide, sideOneUse);
            if (!prod)
                return false;

            MirOperand *base = nullptr;
            int64_t shamt = 0;
            const bool is64BitShift = isTargetOp(prod, riscv64TargetInst::SLLI64ri) ||
                                      (!prod->getTargetDesc() && prod->getOpCode() == MirInstructionOpCode::SHL &&
                                       prod->getOperand(0)->getMirType() &&
                                       prod->getOperand(0)->getMirType()->getTotalSizeInBits() == 64);
            if (is64BitShift && matchShiftLeftImm(regInfo, prod, base, shamt) && shamt >= 1 && shamt <= 3)
            {
                bool baseOneUse = false;
                MirInstruction *zextProd = getUniqueProducer(regInfo, base, baseOneUse);
                MirOperand *zextInner = nullptr;
                if (matchZextI32(zextProd, zextInner))
                {
                    riscv64TargetInst::OpCode op = (shamt == 1) ? riscv64TargetInst::SH1ADD_UW
                                                 : (shamt == 2) ? riscv64TargetInst::SH2ADD_UW
                                                                : riscv64TargetInst::SH3ADD_UW;
                    return emitBinary(op, zextInner, otherSide, "GPR64", prod, sideOneUse, zextProd, sideOneUse && baseOneUse);
                }
                riscv64TargetInst::OpCode op = (shamt == 1) ? riscv64TargetInst::SH1ADD
                                             : (shamt == 2) ? riscv64TargetInst::SH2ADD
                                                            : riscv64TargetInst::SH3ADD;
                return emitBinary(op, base, otherSide, "GPR64", prod, sideOneUse);
            }

            MirOperand *zextInner = nullptr;
            if (matchZextI32(prod, zextInner))
            {
                return emitBinary(riscv64TargetInst::ADD_UW, zextInner, otherSide, "GPR64", prod, sideOneUse);
            }
            return false;
        };

        if (tryAddSide(rhs, lhs) || tryAddSide(lhs, rhs))
            return true;
    }

    // 3. AND patterns (Zbb ANDN, Zbs BCLRI/BCLR/BEXTI/BEXT)
    if (opc == MirInstructionOpCode::AND)
    {
        if (hasZbs && bits == 64)
        {
            auto tryAndZbsImm = [&](MirOperand *regSide, MirOperand *immSide) -> bool
            {
                int64_t c = 0;
                if (!getConstInt(regInfo, immSide, c))
                    return false;
                uint64_t uc = static_cast<uint64_t>(c);
                uint64_t inv = ~uc;
                if (inv != 0 && std::has_single_bit(inv))
                {
                    int64_t k = std::countr_zero(inv);
                    MirOperand *immOp = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(k));
                    return emitBinary(riscv64TargetInst::BCLRI, regSide, immOp, "GPR64");
                }
                if (uc == 1ULL)
                {
                    bool regOneUse = false;
                    MirInstruction *shrProd = getUniqueProducer(regInfo, regSide, regOneUse);
                    MirOperand *base = nullptr;
                    MirOperand *amt = nullptr;
                    int64_t shamt = 0;
                    if (matchShiftRightUnsignedImm(regInfo, shrProd, base, shamt) && shamt >= 0 && shamt < 64)
                    {
                        MirOperand *immOp = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(shamt));
                        return emitBinary(riscv64TargetInst::BEXTI, base, immOp, "GPR64", shrProd, regOneUse);
                    }
                    if (matchShiftRightUnsignedReg(shrProd, base, amt))
                    {
                        return emitBinary(riscv64TargetInst::BEXT, base, amt, "GPR64", shrProd, regOneUse);
                    }
                }
                return false;
            };

            if (tryAndZbsImm(lhs, rhs) || tryAndZbsImm(rhs, lhs))
                return true;
        }

        auto tryAndNot = [&](MirOperand *notSide, MirOperand *otherSide) -> bool
        {
            bool notOneUse = false;
            MirInstruction *notProd = getUniqueProducer(regInfo, notSide, notOneUse);
            MirOperand *inner = nullptr;
            if (!matchNot(regInfo, notProd, inner))
                return false;

            if (hasZbs && bits == 64)
            {
                bool innerOneUse = false;
                MirInstruction *shlProd = getUniqueProducer(regInfo, inner, innerOneUse);
                MirOperand *base = nullptr;
                MirOperand *amt = nullptr;
                int64_t oneVal = 0;
                if (matchShiftLeftReg(shlProd, base, amt) && getConstInt(regInfo, base, oneVal) && oneVal == 1)
                {
                    return emitBinary(riscv64TargetInst::BCLR, otherSide, amt, "GPR64", notProd, notOneUse, shlProd, notOneUse && innerOneUse);
                }
            }
            if (hasZbb && bits == 64)
            {
                return emitBinary(riscv64TargetInst::ANDN, otherSide, inner, "GPR64", notProd, notOneUse);
            }
            return false;
        };

        if (tryAndNot(rhs, lhs) || tryAndNot(lhs, rhs))
            return true;
    }

    // 4. OR patterns (Zbb ORN/ROR/ROL/RORI/RORIW, Zbs BSET/BSETI)
    if (opc == MirInstructionOpCode::OR)
    {
        if (hasZbs && bits == 64)
        {
            auto tryOrZbs = [&](MirOperand *candSide, MirOperand *otherSide) -> bool
            {
                int64_t c = 0;
                if (getConstInt(regInfo, candSide, c))
                {
                    uint64_t uc = static_cast<uint64_t>(c);
                    if (uc != 0 && std::has_single_bit(uc))
                    {
                        int64_t k = std::countr_zero(uc);
                        MirOperand *immOp = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(k));
                        return emitBinary(riscv64TargetInst::BSETI, otherSide, immOp, "GPR64");
                    }
                }
                bool sideOneUse = false;
                MirInstruction *shlProd = getUniqueProducer(regInfo, candSide, sideOneUse);
                MirOperand *base = nullptr;
                MirOperand *amt = nullptr;
                int64_t oneVal = 0;
                if (matchShiftLeftReg(shlProd, base, amt) && getConstInt(regInfo, base, oneVal) && oneVal == 1)
                {
                    return emitBinary(riscv64TargetInst::BSET, otherSide, amt, "GPR64", shlProd, sideOneUse);
                }
                return false;
            };

            if (tryOrZbs(rhs, lhs) || tryOrZbs(lhs, rhs))
                return true;
        }

        if (hasZbb)
        {
            if (bits == 64)
            {
                auto tryOrn = [&](MirOperand *notSide, MirOperand *otherSide) -> bool
                {
                    bool notOneUse = false;
                    MirInstruction *notProd = getUniqueProducer(regInfo, notSide, notOneUse);
                    MirOperand *inner = nullptr;
                    if (matchNot(regInfo, notProd, inner))
                        return emitBinary(riscv64TargetInst::ORN, otherSide, inner, "GPR64", notProd, notOneUse);
                    return false;
                };
                if (tryOrn(rhs, lhs) || tryOrn(lhs, rhs))
                    return true;
            }

            // Rotate by constant: OR(SHL(x, k), SHR(x, W - k))
            bool lOneUse = false;
            bool rOneUse = false;
            MirInstruction *lProd = getUniqueProducer(regInfo, lhs, lOneUse);
            MirInstruction *rProd = getUniqueProducer(regInfo, rhs, rOneUse);
            if (lProd && rProd)
            {
                auto tryRotateImm = [&](MirInstruction *shlP, bool shl1, MirInstruction *shrP, bool shr1) -> bool
                {
                    MirOperand *x1 = nullptr;
                    MirOperand *x2 = nullptr;
                    int64_t k1 = 0;
                    int64_t k2 = 0;
                    if (!matchShiftLeftImm(regInfo, shlP, x1, k1) || !matchShiftRightUnsignedImm(regInfo, shrP, x2, k2))
                        return false;
                    auto *rx1 = x1 ? x1->get<MirRegister>() : nullptr;
                    auto *rx2 = x2 ? x2->get<MirRegister>() : nullptr;
                    if (!rx1 || !rx2 || rx1->getRegId() != rx2->getRegId())
                        return false;
                    if (k1 <= 0 || k2 <= 0 || static_cast<size_t>(k1 + k2) != bits)
                        return false;

                    if (bits == 64)
                    {
                        MirOperand *immOp = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(k2));
                        return emitBinary(riscv64TargetInst::RORI, x1, immOp, "GPR64", shlP, shl1, shrP, shr1);
                    }
                    MirOperand *immOp = ob.buildInt(ctx->getTypeTable()->i32(), FlexInt(k2));
                    return emitBinary(riscv64TargetInst::RORIW, x1, immOp, "GPR32", shlP, shl1, shrP, shr1);
                };

                if (tryRotateImm(lProd, lOneUse, rProd, rOneUse) || tryRotateImm(rProd, rOneUse, lProd, lOneUse))
                    return true;
            }
        }
    }

    // 5. XOR patterns (Zbb XNOR, Zbs BINV/BINVI)
    if (opc == MirInstructionOpCode::XOR)
    {
        if (hasZbs && bits == 64)
        {
            auto tryXorZbs = [&](MirOperand *candSide, MirOperand *otherSide) -> bool
            {
                int64_t c = 0;
                if (getConstInt(regInfo, candSide, c))
                {
                    uint64_t uc = static_cast<uint64_t>(c);
                    if (uc != 0 && std::has_single_bit(uc))
                    {
                        int64_t k = std::countr_zero(uc);
                        MirOperand *immOp = ob.buildInt(ctx->getTypeTable()->i64(), FlexInt(k));
                        return emitBinary(riscv64TargetInst::BINVI, otherSide, immOp, "GPR64");
                    }
                }
                bool sideOneUse = false;
                MirInstruction *shlProd = getUniqueProducer(regInfo, candSide, sideOneUse);
                MirOperand *base = nullptr;
                MirOperand *amt = nullptr;
                int64_t oneVal = 0;
                if (matchShiftLeftReg(shlProd, base, amt) && getConstInt(regInfo, base, oneVal) && oneVal == 1)
                {
                    return emitBinary(riscv64TargetInst::BINV, otherSide, amt, "GPR64", shlProd, sideOneUse);
                }
                return false;
            };

            if (tryXorZbs(rhs, lhs) || tryXorZbs(lhs, rhs))
                return true;
        }

        if (hasZbb && bits == 64)
        {
            int64_t c = 0;
            auto tryNotXor = [&](MirOperand *xorSide, MirOperand *immSide) -> bool
            {
                if (!getConstInt(regInfo, immSide, c) || c != -1)
                    return false;
                bool xorOneUse = false;
                MirInstruction *xorProd = getUniqueProducer(regInfo, xorSide, xorOneUse);
                if (xorProd && !xorProd->getTargetDesc() && xorProd->getOpCode() == MirInstructionOpCode::XOR && xorProd->getOperandCount() >= 3)
                {
                    return emitBinary(riscv64TargetInst::XNOR,
                                      xorProd->getOperand(1),
                                      xorProd->getOperand(2),
                                      "GPR64",
                                      xorProd,
                                      xorOneUse);
                }
                return false;
            };
            if (tryNotXor(lhs, rhs) || tryNotXor(rhs, lhs))
                return true;

            auto tryXorNot = [&](MirOperand *notSide, MirOperand *otherSide) -> bool
            {
                bool notOneUse = false;
                MirInstruction *notProd = getUniqueProducer(regInfo, notSide, notOneUse);
                MirOperand *inner = nullptr;
                if (matchNot(regInfo, notProd, inner))
                    return emitBinary(riscv64TargetInst::XNOR, otherSide, inner, "GPR64", notProd, notOneUse);
                return false;
            };
            if (tryXorNot(rhs, lhs) || tryXorNot(lhs, rhs))
                return true;
        }
    }

    return false;
}

} // namespace EzTargets::RiscV64
