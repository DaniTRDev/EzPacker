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

    // 1. Try base generated instruction selector first
    if (riscv64InstructionSelector::select(ctx, inst))
    {
        return true;
    }

    switch (inst->getOpCode())
    {
        case MirInstructionOpCode::MOV:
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
        case MirInstructionOpCode::RET:
            return selectRET(ctx, inst);
        default:
            break;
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

    if (auto *r = cond->get<MirRegister>())
    {
        if (!r->getRegClass())
        {
            r->setClass(findClass("GPR64"));
        }
    }

    MirOperand *zeroReg = ob.buildPhysReg(ctx->getTypeTable()->i64(), 0, "zero", findClass("GPR64"));

    // BNE %cond, zero, %trueBlock
    ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::BNE),
                   inst->getSourceRef(),
                   { cond, zeroReg, trueBlock });

    // JAL zero, %falseBlock
    ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::JAL),
                   inst->getSourceRef(),
                   { zeroReg, falseBlock });

    inst->eraseFromOwner();
    return true;
}

bool RiscV64TargetInstructionSelector::selectCALL(MirBuilderContext *ctx, MirInstruction *inst)
{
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

    // If rhs is immediate and we need it in register
    MirOperand *effectiveRhs = rhs;
    if (rhs->getType() == MirOperandType::Integer)
    {
        int64_t immVal = rhs->get<MirInteger>()->getValue().getI64();
        if (inst->getOpCode() == MirInstructionOpCode::CMP_SLT && immVal >= -2048 && immVal <= 2047)
        {
            // Direct SLTI
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::SLTI64ri),
                           inst->getSourceRef(),
                           { dst, lhs, rhs });
            inst->eraseFromOwner();
            return true;
        }
        if (inst->getOpCode() == MirInstructionOpCode::CMP_ULT && immVal >= -2048 && immVal <= 2047)
        {
            // Direct SLTIU
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::SLTIU64ri),
                           inst->getSourceRef(),
                           { dst, lhs, rhs });
            inst->eraseFromOwner();
            return true;
        }

        // Materialize immediate into temp register
        MirOperand *tmpRhs = ob.buildVReg(ctx->getTypeTable()->i64(), "rhs_imm", nullptr, findClass("GPR64"));
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::ADDI64ri),
                       inst->getSourceRef(),
                       { tmpRhs, zeroReg, rhs });
        effectiveRhs = tmpRhs;
    }

    switch (inst->getOpCode())
    {
        case MirInstructionOpCode::CMP_SLT:
        {
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::SLT64rr),
                           inst->getSourceRef(),
                           { dst, lhs, effectiveRhs });
            break;
        }
        case MirInstructionOpCode::CMP_ULT:
        {
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::SLTU64rr),
                           inst->getSourceRef(),
                           { dst, lhs, effectiveRhs });
            break;
        }
        case MirInstructionOpCode::CMP_SGT:
        {
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::SLT64rr),
                           inst->getSourceRef(),
                           { dst, effectiveRhs, lhs });
            break;
        }
        case MirInstructionOpCode::CMP_UGT:
        {
            ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::SLTU64rr),
                           inst->getSourceRef(),
                           { dst, effectiveRhs, lhs });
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
                           { tmp, effectiveRhs, lhs });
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
                           { tmp, lhs, effectiveRhs });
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
                           { tmp, effectiveRhs, lhs });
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
                           { tmp, lhs, effectiveRhs });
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
        dstClass = "VR128";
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
        valClass = "VR128";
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
            gprClass = "VR128";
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
        // Global or function reference: addi dst, zero, ref
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::ADDI64ri),
                           inst->getSourceRef(),
                           { dst, zeroReg, src });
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
        ib.buildTarget(riscv64TargetInst::getTargetDesc(riscv64TargetInst::ADDI64ri),
                       inst->getSourceRef(),
                       { dst, zeroReg, ref });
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
        if (rSrc && rSrc->getRegClass())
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
            if (rDst && !rDst->getRegClass())
                rDst->setClass(findClass("VR128"));
            if (rSrc && !rSrc->getRegClass())
                rSrc->setClass(findClass("VR128"));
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

bool RiscV64TargetInstructionSelector::selectVectorALU(MirBuilderContext *ctx, MirInstruction *inst)
{
    if (inst->getOperandCount() < 3)
    {
        return false;
    }

    auto *dst = inst->getOperand(0);
    auto *lhs = inst->getOperand(1);
    auto *rhs = inst->getOperand(2);

    if (auto *r = dst->get<MirRegister>())
    {
        if (!r->getRegClass())
            r->setClass(findClass("VR128"));
    }
    if (auto *r = lhs->get<MirRegister>())
    {
        if (!r->getRegClass())
            r->setClass(findClass("VR128"));
    }
    if (auto *r = rhs->get<MirRegister>())
    {
        if (!r->getRegClass())
            r->setClass(findClass("VR128"));
    }

    bool isFloat = false;
    if (dst->getMirType())
    {
        std::string_view typeName = dst->getMirType()->getName();
        isFloat = (typeName.find("f") != std::string_view::npos);
    }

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
            op = riscv64TargetInst::VMIN_VV;
            break;
        case MirInstructionOpCode::VMAX:
            op = riscv64TargetInst::VMAX_VV;
            break;
        default:
            return false;
    }

    MirInstructionBuilder ib(ctx, inst, InsertionType::InsertBefore);
    ib.buildTarget(riscv64TargetInst::getTargetDesc(op),
                   inst->getSourceRef(),
                   { dst, lhs, rhs });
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

    MirInstructionBuilder ib(ctx, inst, InsertionType::InsertBefore);
    MirOperandBuilder ob(ctx);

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

    MirInstructionBuilder ib(ctx, inst, InsertionType::InsertBefore);
    MirOperandBuilder ob(ctx);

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
            if (matchShiftLeftImm(regInfo, prod, base, shamt) && shamt >= 1 && shamt <= 3)
            {
                bool baseOneUse = false;
                MirInstruction *zextProd = getUniqueProducer(regInfo, base, baseOneUse);
                MirOperand *zextInner = nullptr;
                if (matchZextI32(zextProd, zextInner))
                {
                    riscv64TargetInst::OpCode op = (shamt == 1) ? riscv64TargetInst::SH1ADD_UW
                                                 : (shamt == 2) ? riscv64TargetInst::SH2ADD_UW
                                                                : riscv64TargetInst::SH3ADD_UW;
                    return emitBinary(op, zextInner, otherSide, "GPR64", prod, sideOneUse, zextProd, baseOneUse);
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
                    return emitBinary(riscv64TargetInst::BCLR, otherSide, amt, "GPR64", notProd, notOneUse, shlProd, innerOneUse);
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
