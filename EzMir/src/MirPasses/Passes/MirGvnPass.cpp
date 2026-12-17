#include "MirPasses/Passes/MirGvnPass.h"
#include "Target/IMirTargetTransformInfo.h"
#include "Block/MirBlock.h"
#include "Builder/MirBuilderContext.h"
#include "Diagnostics/DiagnosticCollector.h"
#include "Function/MirFunction.h"
#include "Function/MirFunctionRegisterInfo.h"
#include "Function/MirFunctionStackFrame.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionBuilder.h"
#include "Instruction/MirInstructionMetadata.h"
#include "Instruction/MirTargetInstructionDesc.h"
#include "MirPasses/MirPassManager.h"
#include "MirPasses/Passes/CodeFlowAnalysisPass.h"
#include "MirPasses/Passes/MirAliasAnalysisPass.h"
#include "Operand/MirOperandBuilder.h"
#include "Operand/MirOperands.h"
#include "Type/MirType.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace
{

struct OperandKey
{
    MirOperandType kind{ MirOperandType::Invalid };
    uint64_t val1{ 0 };
    uint64_t val2{ 0 };
    const MirType *type{ nullptr };

    bool operator==(const OperandKey &other) const
    {
        return kind == other.kind && val1 == other.val1 && val2 == other.val2 && type == other.type;
    }

    bool operator<(const OperandKey &other) const
    {
        if (kind != other.kind)
            return static_cast<uint8_t>(kind) < static_cast<uint8_t>(other.kind);
        if (val1 != other.val1)
            return val1 < other.val1;
        if (val2 != other.val2)
            return val2 < other.val2;
        return type < other.type;
    }
};

struct ExprKey
{
    static constexpr size_t kInlineOps = 4;

    MirInstructionOpCode opcode{ MirInstructionOpCode::NOP };
    uint8_t opCount{ 0 };
    const MirType *dstType{ nullptr };
    std::array<OperandKey, kInlineOps> inlineOps{};
    std::vector<OperandKey> overflowOps;

    void pushOp(const OperandKey &k)
    {
        if (opCount < kInlineOps)
        {
            inlineOps[opCount] = k;
        }
        else
        {
            overflowOps.push_back(k);
        }
        ++opCount;
    }

    size_t size() const noexcept { return opCount; }

    OperandKey &operator[](size_t idx) noexcept
    {
        return idx < kInlineOps ? inlineOps[idx] : overflowOps[idx - kInlineOps];
    }

    const OperandKey &operator[](size_t idx) const noexcept
    {
        return idx < kInlineOps ? inlineOps[idx] : overflowOps[idx - kInlineOps];
    }

    bool operator==(const ExprKey &other) const
    {
        if (opcode != other.opcode || dstType != other.dstType || opCount != other.opCount)
            return false;
        const size_t inlineN = std::min<size_t>(opCount, kInlineOps);
        for (size_t i = 0; i < inlineN; ++i)
        {
            if (!(inlineOps[i] == other.inlineOps[i]))
                return false;
        }
        return opCount <= kInlineOps || overflowOps == other.overflowOps;
    }
};

struct ExprKeyHash
{
    size_t operator()(const ExprKey &k) const noexcept
    {
        size_t h = static_cast<size_t>(k.opcode) * 0x9e3779b97f4a7c15ULL;
        h ^= reinterpret_cast<uintptr_t>(k.dstType) + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
        const size_t n = k.size();
        for (size_t i = 0; i < n; ++i)
        {
            const OperandKey &op = k[i];
            size_t oh = static_cast<size_t>(op.kind);
            oh ^= op.val1 + 0x9e3779b97f4a7c15ULL + (oh << 6) + (oh >> 2);
            oh ^= op.val2 + 0x9e3779b97f4a7c15ULL + (oh << 6) + (oh >> 2);
            oh ^= reinterpret_cast<uintptr_t>(op.type) + 0x9e3779b97f4a7c15ULL + (oh << 6) + (oh >> 2);
            h ^= oh + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
        }
        return h;
    }
};

uint64_t typeSizeBytes(const MirType *type)
{
    if (!type)
        return 0;
    const size_t bits = type->getTotalSizeInBits();
    return bits == 0 ? 0 : static_cast<uint64_t>((bits + 7) / 8);
}

bool isCommutativeCseOp(MirInstructionOpCode op)
{
    switch (op)
    {
        case MirInstructionOpCode::ADD:
        case MirInstructionOpCode::MUL:
        case MirInstructionOpCode::IMUL:
        case MirInstructionOpCode::AND:
        case MirInstructionOpCode::OR:
        case MirInstructionOpCode::XOR:
        case MirInstructionOpCode::CMP_EQ:
        case MirInstructionOpCode::CMP_NE:
        case MirInstructionOpCode::FADD:
        case MirInstructionOpCode::FMUL:
        case MirInstructionOpCode::VADD:
        case MirInstructionOpCode::VMUL:
        case MirInstructionOpCode::VAND:
        case MirInstructionOpCode::VOR:
        case MirInstructionOpCode::VXOR:
            return true;
        default:
            return false;
    }
}

bool isPureCseCandidate(MirInstructionOpCode op)
{
    switch (op)
    {
        case MirInstructionOpCode::ADD:
        case MirInstructionOpCode::SUB:
        case MirInstructionOpCode::MUL:
        case MirInstructionOpCode::IMUL:
        case MirInstructionOpCode::DIV:
        case MirInstructionOpCode::IDIV:
        case MirInstructionOpCode::SDIV:
        case MirInstructionOpCode::UDIV:
        case MirInstructionOpCode::REM:
        case MirInstructionOpCode::NEG:
        case MirInstructionOpCode::AND:
        case MirInstructionOpCode::OR:
        case MirInstructionOpCode::XOR:
        case MirInstructionOpCode::NOT:
        case MirInstructionOpCode::SHL:
        case MirInstructionOpCode::SHR:
        case MirInstructionOpCode::SAR:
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
        case MirInstructionOpCode::FADD:
        case MirInstructionOpCode::FSUB:
        case MirInstructionOpCode::FMUL:
        case MirInstructionOpCode::FDIV:
        case MirInstructionOpCode::FCMP:
        case MirInstructionOpCode::TRUNC:
        case MirInstructionOpCode::ZEXT:
        case MirInstructionOpCode::SEXT:
        case MirInstructionOpCode::FPEXT:
        case MirInstructionOpCode::FPTRUNC:
        case MirInstructionOpCode::SITOFP:
        case MirInstructionOpCode::FPTOSI:
        case MirInstructionOpCode::BITCAST:
        case MirInstructionOpCode::SELECT:
        case MirInstructionOpCode::MOV_ADDR:
        case MirInstructionOpCode::VADD:
        case MirInstructionOpCode::VSUB:
        case MirInstructionOpCode::VMUL:
        case MirInstructionOpCode::VDIV:
        case MirInstructionOpCode::VNEG:
        case MirInstructionOpCode::VAND:
        case MirInstructionOpCode::VOR:
        case MirInstructionOpCode::VXOR:
        case MirInstructionOpCode::VNOT:
        case MirInstructionOpCode::VANDN:
        case MirInstructionOpCode::VMIN:
        case MirInstructionOpCode::VMAX:
        case MirInstructionOpCode::VHADD:
        case MirInstructionOpCode::VHSUB:
        case MirInstructionOpCode::VBROADCAST:
            return true;
        default:
            return false;
    }
}

OperandKey makeOperandKey(const MirOperand *op)
{
    OperandKey k;
    if (!op)
        return k;
    k.kind = op->getType();
    k.type = op->getMirType();

    switch (op->getType())
    {
        case MirOperandType::Register:
        {
            const auto *r = op->get<MirRegister>();
            k.val1 = r->isVirtual() ? r->getRegId() : r->getRegId();
            k.val2 = r->isVirtual() ? 1 : 2;
            break;
        }
        case MirOperandType::Integer:
        {
            const auto *i = op->get<MirInteger>();
            const size_t bits = i->getValue().getBitSize();
            if (bits > 64)
            {
                // Avoid colliding >64-bit integer constants that share low 64 bits.
                k.val1 = reinterpret_cast<uintptr_t>(op);
                k.val2 = bits;
            }
            else
            {
                k.val1 = i->getValue().getU64();
                k.val2 = bits;
            }
            break;
        }
        case MirOperandType::FloatingPoint:
        {
            const auto *f = op->get<MirFloat>();
            const size_t bits = f->getMirType() ? f->getMirType()->getTotalSizeInBits() : 64;
            if (bits > 64)
            {
                // Avoid narrowing f80/f128 constants to host double.
                k.val1 = reinterpret_cast<uintptr_t>(op);
                k.val2 = bits;
            }
            else
            {
                const double d = f->getValue().getDouble();
                std::memcpy(&k.val1, &d, sizeof(double));
                k.val2 = bits;
            }
            break;
        }
        case MirOperandType::Reference:
        {
            const auto *ref = op->get<MirReference>();
            k.val1 = ref->getRefId();
            k.val2 = (static_cast<uint64_t>(ref->getRefType()) << 48) ^ ref->getOffset();
            break;
        }
        default:
        {
            k.val1 = reinterpret_cast<uintptr_t>(op);
            break;
        }
    }
    return k;
}

bool areSameVReg(const MirOperand *a, const MirOperand *b)
{
    if (!a || !b || a->getType() != MirOperandType::Register || b->getType() != MirOperandType::Register)
        return false;
    const auto *ra = a->get<MirRegister>();
    const auto *rb = b->get<MirRegister>();
    return ra->isVirtual() && rb->isVirtual() && ra->getRegId() == rb->getRegId();
}

bool areOperandsEqual(const MirOperand *a, const MirOperand *b)
{
    if (a == b)
        return true;
    if (!a || !b || a->getType() != b->getType())
        return false;
    return makeOperandKey(a) == makeOperandKey(b);
}

FlexInt resizeFlexInt(FlexInt v, size_t bits, bool isSigned)
{
    if (bits == 0)
        return v;
    if (bits < v.getBitSize())
    {
        if (bits <= 64)
        {
            const uint64_t mask = (bits == 64) ? ~uint64_t{ 0 } : ((uint64_t{ 1 } << bits) - 1);
            const uint64_t raw = v.getU64() & mask;
            if (isSigned && (raw & (uint64_t{ 1 } << (bits - 1))))
            {
                const int64_t sext = static_cast<int64_t>(raw | ~mask);
                return FlexInt(sext, bits);
            }
            return FlexInt(raw, bits);
        }
        return FlexInt(v.getU64(), bits);
    }
    v.extend(bits, isSigned);
    return v;
}

bool canMaterializeImmediateInSlot(const IMirTargetTransformInfo *tti,
                                   const MirInstruction *inst,
                                   size_t opIdx,
                                   const MirInteger *imm)
{
    if (!inst || !imm)
        return false;

    const MirInstructionMetadata &meta = inst->getMetadata();
    if (opIdx >= meta.m_operandMeta.m_count)
        return false;
    if (!(meta.m_operandMeta.m_slots[opIdx].type & ExpectedOperandType::Integer))
        return false;

    const MirInstructionOpCode op = inst->getOpCode();
    if (op == MirInstructionOpCode::MOV && opIdx == 1)
    {
        return true;
    }

    const size_t immBits = imm->getValue().getBitSize();
    if (immBits == 0 || immBits > 64)
        return false;

    size_t opBits = immBits;
    if (inst->getOperandCount() > 0 && inst->getOperand(0) && inst->getOperand(0)->getMirType())
    {
        const size_t dstBits = inst->getOperand(0)->getMirType()->getTotalSizeInBits();
        if (dstBits > 0)
            opBits = dstBits;
    }

    int64_t signedVal = 0;
    if (op == MirInstructionOpCode::SHL || op == MirInstructionOpCode::SHR || op == MirInstructionOpCode::SAR)
    {
        const uint64_t uval = imm->getValue().getU64();
        if (uval > static_cast<uint64_t>(std::numeric_limits<int64_t>::max()))
            return false;
        signedVal = static_cast<int64_t>(uval);
    }
    else
    {
        FlexInt s = resizeFlexInt(imm->getValue(), immBits, true);
        signedVal = s.getI64();
    }

    return tti && tti->isLegalImmediate(op, opIdx, signedVal, opBits);
}

void replaceAllVRegUses(MirBuilderContext *ctx, MirFunction *func, MirRegister *oldReg, MirRegister *newReg)
{
    if (!oldReg || !newReg || oldReg->getRegId() == newReg->getRegId())
        return;

    MirFunctionRegisterInfo *regInfo = func->getRegisterInfo();
    const auto *usesPtr = regInfo->getUses(oldReg->getRegId());
    if (!usesPtr || usesPtr->empty())
        return;

    std::vector<MirVRegUse> usesSnapshot(usesPtr->begin(), usesPtr->end());
    MirInstructionBuilder instBuilder(ctx, static_cast<MirBlock *>(nullptr), InsertionType::Append);
    MirOperandBuilder opBuilder(ctx);

    for (const MirVRegUse &use : usesSnapshot)
    {
        MirInstruction *userInst = use.m_userInst;
        const size_t opIdx = use.m_operandIndex;
        if (!userInst || opIdx >= userInst->getOperandCount())
            continue;

        MirOperand *curOp = userInst->getOperand(opIdx);
        if (!curOp)
            continue;

        if (curOp->getType() == MirOperandType::Register)
        {
            const auto *r = curOp->get<MirRegister>();
            if (r->isVirtual() && r->getRegId() == oldReg->getRegId())
            {
                instBuilder.setOperand(userInst, opIdx, newReg);
            }
        }
        else if (curOp->getType() == MirOperandType::Memory)
        {
            const auto *mem = curOp->get<MirMemory>();
            MirRegister *base = mem->getBase();
            MirRegister *index = mem->getIndex();
            bool changed = false;
            if (base && base->isVirtual() && base->getRegId() == oldReg->getRegId())
            {
                base = newReg;
                changed = true;
            }
            if (index && index->isVirtual() && index->getRegId() == oldReg->getRegId())
            {
                index = newReg;
                changed = true;
            }
            if (changed)
            {
                MirMemory *newMem = opBuilder.buildMem(
                        mem->getMirType(), base, mem->getDisplacement(), index, mem->getScale(), mem->getSourceRef());
                instBuilder.setOperand(userInst, opIdx, newMem);
            }
        }
    }
}

bool isSignedMin(const FlexInt &val, size_t bits)
{
    if (bits == 0 || bits > 64)
        return false;
    if (bits == 64)
        return val.getI64() == std::numeric_limits<int64_t>::min();
    const int64_t minVal = -(int64_t{ 1 } << (bits - 1));
    FlexInt s = resizeFlexInt(val, bits, true);
    return s.getI64() == minVal;
}

bool tryFoldIntBinary(MirInstructionOpCode op,
                      const MirInteger *lhsInt,
                      const MirInteger *rhsInt,
                      MirType *dstType,
                      FlexInt &outVal)
{
    if (!lhsInt || !rhsInt || !dstType || dstType->getKind() != MirTypeKind::Integer)
        return false;

    const size_t bits = dstType->getTotalSizeInBits();
    if (bits == 0)
        return false;

    FlexInt a = resizeFlexInt(lhsInt->getValue(), bits, false);
    FlexInt b = resizeFlexInt(rhsInt->getValue(), bits, false);

    switch (op)
    {
        case MirInstructionOpCode::ADD:
            outVal = resizeFlexInt(a + b, bits, false);
            return true;
        case MirInstructionOpCode::SUB:
            outVal = resizeFlexInt(a - b, bits, false);
            return true;
        case MirInstructionOpCode::MUL:
        case MirInstructionOpCode::IMUL:
            outVal = resizeFlexInt(a * b, bits, false);
            return true;
        case MirInstructionOpCode::AND:
            outVal = resizeFlexInt(a & b, bits, false);
            return true;
        case MirInstructionOpCode::OR:
            outVal = resizeFlexInt(a | b, bits, false);
            return true;
        case MirInstructionOpCode::XOR:
            outVal = resizeFlexInt(a ^ b, bits, false);
            return true;
        case MirInstructionOpCode::SHL:
        {
            if (b.getU64() >= bits)
                return false;
            outVal = resizeFlexInt(a.shl(static_cast<size_t>(b.getU64())), bits, false);
            return true;
        }
        case MirInstructionOpCode::SHR:
        {
            if (b.getU64() >= bits)
                return false;
            outVal = resizeFlexInt(a.lshr(static_cast<size_t>(b.getU64())), bits, false);
            return true;
        }
        case MirInstructionOpCode::SAR:
        {
            if (b.getU64() >= bits)
                return false;
            a = resizeFlexInt(a, bits, true);
            outVal = resizeFlexInt(a.ashr(static_cast<size_t>(b.getU64())), bits, false);
            return true;
        }
        case MirInstructionOpCode::DIV:
        case MirInstructionOpCode::UDIV:
        {
            if (b.isZero())
                return false;
            outVal = resizeFlexInt(a / b, bits, false);
            return true;
        }
        case MirInstructionOpCode::IDIV:
        case MirInstructionOpCode::SDIV:
        {
            if (bits > 64)
                return false;
            b = resizeFlexInt(b, bits, true);
            if (b.isZero())
                return false;
            a = resizeFlexInt(a, bits, true);
            if (b.getI64() == -1 && isSignedMin(a, bits))
                return false;
            outVal = resizeFlexInt(a / b, bits, false);
            return true;
        }
        case MirInstructionOpCode::REM:
        {
            if (bits > 64)
                return false;
            b = resizeFlexInt(b, bits, true);
            if (b.isZero())
                return false;
            a = resizeFlexInt(a, bits, true);
            if (b.getI64() == -1 && isSignedMin(a, bits))
                return false;
            outVal = resizeFlexInt(a % b, bits, false);
            return true;
        }
        default:
            return false;
    }
}

bool tryFoldIntCompare(MirInstructionOpCode op,
                       const MirInteger *lhsInt,
                       const MirInteger *rhsInt,
                       bool &outBool)
{
    if (!lhsInt || !rhsInt)
        return false;

    const size_t bits = std::max(lhsInt->getValue().getBitSize(), rhsInt->getValue().getBitSize());
    if (bits == 0)
        return false;

    FlexInt sa = resizeFlexInt(lhsInt->getValue(), bits, true);
    FlexInt sb = resizeFlexInt(rhsInt->getValue(), bits, true);

    FlexInt ua = resizeFlexInt(lhsInt->getValue(), bits, false);
    FlexInt ub = resizeFlexInt(rhsInt->getValue(), bits, false);

    switch (op)
    {
        case MirInstructionOpCode::CMP_EQ:
            outBool = (ua == ub);
            return true;
        case MirInstructionOpCode::CMP_NE:
            outBool = (ua != ub);
            return true;
        case MirInstructionOpCode::CMP_SLT:
            outBool = (sa < sb);
            return true;
        case MirInstructionOpCode::CMP_SLE:
            outBool = (sa <= sb);
            return true;
        case MirInstructionOpCode::CMP_SGT:
            outBool = (sa > sb);
            return true;
        case MirInstructionOpCode::CMP_SGE:
            outBool = (sa >= sb);
            return true;
        case MirInstructionOpCode::CMP_ULT:
            outBool = (ua < ub);
            return true;
        case MirInstructionOpCode::CMP_ULE:
            outBool = (ua <= ub);
            return true;
        case MirInstructionOpCode::CMP_UGT:
            outBool = (ua > ub);
            return true;
        case MirInstructionOpCode::CMP_UGE:
            outBool = (ua >= ub);
            return true;
        default:
            return false;
    }
}

bool isDceEligible(const MirInstruction *inst, const IMirTargetTransformInfo *tti)
{
    if (!inst)
        return false;

    const MirInstructionOpCode op = inst->getOpCode();
    switch (op)
    {
        case MirInstructionOpCode::ALLOC:
        case MirInstructionOpCode::DALLOC:
        case MirInstructionOpCode::CATCH:
        case MirInstructionOpCode::PUSH:
        case MirInstructionOpCode::POP:
        case MirInstructionOpCode::PUSH_ARG:
        case MirInstructionOpCode::PUSH_RET:
        case MirInstructionOpCode::POP_ARG:
        case MirInstructionOpCode::POP_RET:
        case MirInstructionOpCode::END_ARG:
        case MirInstructionOpCode::PUSH_REGS:
        case MirInstructionOpCode::POP_REGS:
        case MirInstructionOpCode::SYSCALL:
        case MirInstructionOpCode::THROW:
        case MirInstructionOpCode::TARGET_INST:
        case MirInstructionOpCode::NOP:
        case MirInstructionOpCode::HALT:
            return false;
        default:
            break;
    }

    MirInstructionFlags flags = inst->getFlags();
    if (inst->getTargetDesc())
    {
        flags = flags | inst->getTargetDesc()->getTargetFlags();
    }

    if (flags & (MirInstructionFlags::WritesMemory | MirInstructionFlags::IsTerminator | MirInstructionFlags::IsBranch |
                 MirInstructionFlags::IsCall | MirInstructionFlags::IsReturn | MirInstructionFlags::HasSideEffect))
    {
        return false;
    }

    if (flags & MirInstructionFlags::MayTrap)
    {
        if (op == MirInstructionOpCode::LOAD || op == MirInstructionOpCode::VLOAD)
        {
            if (tti && tti->isStrictAlignment())
                return false;
        }
        else if (op == MirInstructionOpCode::DIV || op == MirInstructionOpCode::IDIV ||
                 op == MirInstructionOpCode::SDIV || op == MirInstructionOpCode::UDIV ||
                 op == MirInstructionOpCode::REM)
        {
            if (!tti || tti->doesIntDivTrap())
            {
                bool provenSafeDiv = false;
                if (inst->getOperandCount() >= 3 && inst->getOperand(2) &&
                    inst->getOperand(2)->getType() == MirOperandType::Integer)
                {
                    const auto *divImm = inst->getOperand(2)->get<MirInteger>();
                    const size_t bits = divImm->getValue().getBitSize();
                    if (!divImm->getValue().isZero())
                    {
                        if (!(flags & MirInstructionFlags::TreatAsSigned) && op != MirInstructionOpCode::REM)
                        {
                            provenSafeDiv = true;
                        }
                        else if (bits > 0 && bits <= 64)
                        {
                            FlexInt s = resizeFlexInt(divImm->getValue(), bits, true);
                            if (s.getI64() != -1)
                                provenSafeDiv = true;
                        }
                    }
                }
                if (!provenSafeDiv)
                    return false;
            }
        }
    }

    if (inst->getOperandCount() == 0)
        return false;

    const MirOperand *dst = inst->getOperand(0);
    if (!dst || dst->getType() != MirOperandType::Register)
        return false;

    return dst->get<MirRegister>()->isVirtual();
}

} // namespace

MirGvnPass::MirGvnPass(MirBuilderContext *ctx) : m_ctx(ctx) {}

const char *MirGvnPass::getName() const { return "MirGvnPass"; }

MirPassIterationPlace MirGvnPass::getIterationPlace() const { return MirPassIterationPlace::Function; }

void MirGvnPass::reset() { m_result.reset(); }

void MirGvnPass::printResult()
{
    auto diag = m_ctx->getDiagCollector();
    diag->trace(getName(),
                "GVN: {} const-folded, {} algebraic, {} cse, {} loads-forwarded, {} dce",
                m_result.m_constantsFolded,
                m_result.m_algebraicSimplified,
                m_result.m_cseEliminated,
                m_result.m_loadsForwarded,
                m_result.m_deadInstsEliminated);
}

MirPassResult MirGvnPass::run(IntrusiveLinkedList<MirFunction>::const_iterator it, MirPassManager *passManager)
{
    MirFunction *func = *it;
    if (!func || func->getBlocks().empty() || !func->getEntryPoint())
    {
        return { .m_modifiedMir = false, .m_executed = true, .m_succeeded = true };
    }

    CodeFlowAnalysisPass *cfgPass = passManager ? passManager->getAnalysis<CodeFlowAnalysisPass>(m_ctx) : nullptr;
    MirAliasAnalysisPass *aaPass =
            (passManager && passManager->hasPass<MirAliasAnalysisPass>())
            ? passManager->getAnalysis<MirAliasAnalysisPass>(m_ctx)
            : nullptr;

    if (!cfgPass)
    {
        return { .m_modifiedMir = false, .m_executed = true, .m_succeeded = true };
    }

    const CodeFlowResult *cfg = cfgPass->getResult();
    MirFunctionRegisterInfo *regInfo = func->getRegisterInfo();
    MirOperandBuilder opBuilder(m_ctx);
    bool modified = false;

    // Scoped value tables with undo logs for iterative dominator-tree preorder traversal.
    std::unordered_map<MirId, MirRegister *> regLeader;
    std::unordered_map<MirId, MirInteger *> constInt;
    std::unordered_map<ExprKey, MirRegister *, ExprKeyHash> exprTable;

    struct LeaderUndo
    {
        MirId regId;
        bool hadPrev;
        MirRegister *prev;
    };
    struct ConstUndo
    {
        MirId regId;
        bool hadPrev;
        MirInteger *prev;
    };
    struct ExprUndo
    {
        ExprKey key;
        bool hadPrev;
        MirRegister *prev;
    };

    std::vector<LeaderUndo> leaderUndo;
    std::vector<ConstUndo> constUndo;
    std::vector<ExprUndo> exprUndo;

    auto setLeader = [&](MirId regId, MirRegister *leader)
    {
        auto [itL, inserted] = regLeader.emplace(regId, leader);
        if (inserted)
        {
            leaderUndo.push_back({ regId, false, nullptr });
        }
        else
        {
            leaderUndo.push_back({ regId, true, itL->second });
            itL->second = leader;
        }
    };

    auto setConst = [&](MirId regId, MirInteger *imm)
    {
        auto [itC, inserted] = constInt.emplace(regId, imm);
        if (inserted)
        {
            constUndo.push_back({ regId, false, nullptr });
        }
        else
        {
            constUndo.push_back({ regId, true, itC->second });
            itC->second = imm;
        }
    };

    auto setExpr = [&](const ExprKey &key, MirRegister *leader)
    {
        auto [itE, inserted] = exprTable.emplace(key, leader);
        if (inserted)
        {
            exprUndo.push_back({ key, false, nullptr });
        }
        else
        {
            exprUndo.push_back({ key, true, itE->second });
            itE->second = leader;
        }
    };

    auto getLeader = [&](MirRegister *r) -> MirRegister *
    {
        if (!r || !r->isVirtual())
            return r;
        auto itL = regLeader.find(r->getRegId());
        return itL != regLeader.end() ? itL->second : r;
    };

    auto getKnownInt = [&](const MirOperand *op) -> MirInteger *
    {
        if (!op)
            return nullptr;
        if (op->getType() == MirOperandType::Integer)
            return const_cast<MirInteger *>(op->get<MirInteger>());
        if (op->getType() == MirOperandType::Register)
        {
            const auto *r = op->get<MirRegister>();
            if (r->isVirtual())
            {
                auto itC = constInt.find(r->getRegId());
                if (itC != constInt.end())
                    return itC->second;
            }
        }
        return nullptr;
    };

    struct LoadEntry
    {
        MemoryLocation loc;
        MirType *valType;
        MirOperand *val;
    };

    auto processBlock = [&](MirBlock *block)
    {
        if (!block)
            return;

        std::vector<LoadEntry> blockLoads;
        std::vector<MirInstruction *> instSnapshot;
        for (MirInstruction *inst : block->getInstructions())
        {
            instSnapshot.push_back(inst);
        }

        MirInstructionBuilder instBuilder(m_ctx, block, InsertionType::Append);

        for (MirInstruction *inst : instSnapshot)
        {
            if (!inst || inst->getOwner() != block)
                continue;

            const MirInstructionOpCode op = inst->getOpCode();

            // 1. Normalize read operands (skip PHI to preserve predecessor-block dominance invariants).
            if (op != MirInstructionOpCode::PHI)
            {
                const size_t nOps = inst->getOperandCount();
                for (size_t i = 0; i < nOps; ++i)
                {
                    if (!(inst->getOperandFlag(i) & MirOperandFlag::Read))
                        continue;

                    MirOperand *curOp = inst->getOperand(i);
                    if (!curOp)
                        continue;

                    if (curOp->getType() == MirOperandType::Register)
                    {
                        auto *r = curOp->get<MirRegister>();
                        if (!r->isVirtual())
                            continue;

                        if (auto itC = constInt.find(r->getRegId()); itC != constInt.end())
                        {
                            MirInteger *imm = itC->second;
                            if (canMaterializeImmediateInSlot(m_ctx->getTargetTransformInfo(), inst, i, imm) &&
                                (!(inst->getFlags() & MirInstructionFlags::SizeMatch) ||
                                 imm->getMirType() == r->getMirType()))
                            {
                                instBuilder.setOperand(inst, i, imm);
                                modified = true;
                                continue;
                            }
                        }

                        if (MirRegister *leader = getLeader(r);
                            leader != r && leader->getMirType() == r->getMirType())
                        {
                            instBuilder.setOperand(inst, i, leader);
                            modified = true;
                        }
                    }
                    else if (curOp->getType() == MirOperandType::Memory)
                    {
                        const auto *mem = curOp->get<MirMemory>();
                        MirRegister *base = mem->getBase();
                        MirRegister *index = mem->getIndex();
                        bool memChanged = false;
                        if (base && base->isVirtual())
                        {
                            if (MirRegister *l = getLeader(base); l != base && l->getMirType() == base->getMirType())
                            {
                                base = l;
                                memChanged = true;
                            }
                        }
                        if (index && index->isVirtual())
                        {
                            if (MirRegister *l = getLeader(index);
                                l != index && l->getMirType() == index->getMirType())
                            {
                                index = l;
                                memChanged = true;
                            }
                        }
                        if (memChanged)
                        {
                            MirMemory *newMem = opBuilder.buildMem(mem->getMirType(),
                                                                   base,
                                                                   mem->getDisplacement(),
                                                                   index,
                                                                   mem->getScale(),
                                                                   mem->getSourceRef());
                            instBuilder.setOperand(inst, i, newMem);
                            modified = true;
                        }
                    }
                }
            }

            // Helper to rewrite `inst` (which defines `dst`) to `MOV dst, imm`.
            auto rewriteToMovImm = [&](MirRegister *dst, MirInteger *imm, bool isConstFold)
            {
                SourceReference *srcRef = inst->getSourceRef();
                MirInstructionBuilder insertB(m_ctx, inst, InsertionType::InsertBefore);
                insertB.MOV(srcRef, dst, imm);
                instBuilder.erase(inst);
                setConst(dst->getRegId(), imm);
                if (isConstFold)
                    ++m_result.m_constantsFolded;
                else
                    ++m_result.m_algebraicSimplified;
                modified = true;
            };

            // Helper to alias `dst` to `valReg` and erase `inst`.
            auto aliasAndErase = [&](MirRegister *dst, MirRegister *valReg, bool isCse)
            {
                MirRegister *leader = getLeader(valReg);
                setLeader(dst->getRegId(), leader);
                if (auto itC = constInt.find(leader->getRegId()); itC != constInt.end())
                {
                    setConst(dst->getRegId(), itC->second);
                }
                replaceAllVRegUses(m_ctx, func, dst, leader);
                instBuilder.erase(inst);
                if (isCse)
                    ++m_result.m_cseEliminated;
                else
                    ++m_result.m_algebraicSimplified;
                modified = true;
            };

            // 2. MOV copy & constant propagation.
            if (op == MirInstructionOpCode::MOV && inst->getOperandCount() >= 2)
            {
                auto *dst = inst->getOperand(0) ? inst->getOperand(0)->get<MirRegister>() : nullptr;
                MirOperand *src = inst->getOperand(1);
                if (dst && dst->isVirtual() && src)
                {
                    if (src->getType() == MirOperandType::Integer)
                    {
                        auto *imm = src->get<MirInteger>();
                        if (imm->getMirType() == dst->getMirType())
                        {
                            setConst(dst->getRegId(), imm);
                        }
                    }
                    else if (src->getType() == MirOperandType::Register)
                    {
                        auto *srcReg = src->get<MirRegister>();
                        if (srcReg->isVirtual() && srcReg->getMirType() == dst->getMirType())
                        {
                            aliasAndErase(dst, srcReg, false);
                            continue;
                        }
                    }
                }
                continue;
            }

            // 3. Per-block Load / Store-to-Load forwarding.
            if ((op == MirInstructionOpCode::STORE || op == MirInstructionOpCode::VSTORE) &&
                inst->getOperandCount() >= 2 && aaPass)
            {
                MirOperand *addrOp = inst->getOperand(0);
                MirOperand *valOp = inst->getOperand(1);
                const uint64_t sz = valOp ? typeSizeBytes(valOp->getMirType()) : 0;
                const MemoryLocation storeLoc = aaPass->getLocation(func, addrOp, sz);

                blockLoads.erase(std::remove_if(blockLoads.begin(),
                                                blockLoads.end(),
                                                [&](const LoadEntry &e)
                                                { return aaPass->alias(func, e.loc, storeLoc) != AliasResult::NoAlias; }),
                                 blockLoads.end());

                bool canForwardStore =
                        (storeLoc.m_kind == MemoryLocation::BaseKind::StackObject ||
                         storeLoc.m_kind == MemoryLocation::BaseKind::AllocaReg) &&
                        !aaPass->isEscaped(func->getId(), storeLoc.m_kind, storeLoc.m_baseId) &&
                        storeLoc.m_offsetKnown && storeLoc.m_sizeBytes > 0 && valOp && valOp->getMirType();
                if (canForwardStore && storeLoc.m_kind == MemoryLocation::BaseKind::StackObject)
                {
                    canForwardStore = false;
                    if (storeLoc.m_offset == 0 && func->getStackFrame())
                    {
                        for (const StackFrameObject *obj : func->getStackFrame()->getObjects())
                        {
                            if (obj && static_cast<MirId>(obj->m_id) == storeLoc.m_baseId && obj->m_type)
                            {
                                const MirTypeKind k = obj->m_type->getKind();
                                canForwardStore = (k == MirTypeKind::Integer || k == MirTypeKind::FloatingPoint ||
                                                   k == MirTypeKind::Pointer);
                                break;
                            }
                        }
                    }
                }
                if (canForwardStore)
                {
                    if (valOp->getType() == MirOperandType::Register)
                    {
                        if (auto *vr = valOp->get<MirRegister>(); vr && vr->isVirtual())
                        {
                            blockLoads.push_back({ storeLoc, valOp->getMirType(), valOp });
                        }
                    }
                    else if (valOp->getType() == MirOperandType::Integer)
                    {
                        blockLoads.push_back({ storeLoc, valOp->getMirType(), valOp });
                    }
                }
                continue;
            }

            if ((op == MirInstructionOpCode::LOAD || op == MirInstructionOpCode::VLOAD) &&
                inst->getOperandCount() >= 2 && aaPass)
            {
                auto *dst = inst->getOperand(0) ? inst->getOperand(0)->get<MirRegister>() : nullptr;
                MirOperand *addrOp = inst->getOperand(1);
                if (dst && dst->isVirtual() && dst->getMirType())
                {
                    const uint64_t sz = typeSizeBytes(dst->getMirType());
                    const MemoryLocation loadLoc = aaPass->getLocation(func, addrOp, sz);
                    if (loadLoc.m_kind != MemoryLocation::BaseKind::Unknown && loadLoc.m_offsetKnown &&
                        loadLoc.m_sizeBytes > 0)
                    {
                        bool forwarded = false;
                        for (const LoadEntry &e : blockLoads)
                        {
                            if (e.loc == loadLoc && e.valType == dst->getMirType())
                            {
                                if (e.val && e.val->getType() == MirOperandType::Register)
                                {
                                    auto *vr = e.val->get<MirRegister>();
                                    if (vr->isVirtual() && vr->getMirType() == dst->getMirType())
                                    {
                                        MirRegister *leader = getLeader(vr);
                                        setLeader(dst->getRegId(), leader);
                                        replaceAllVRegUses(m_ctx, func, dst, leader);
                                        instBuilder.erase(inst);
                                        ++m_result.m_loadsForwarded;
                                        modified = true;
                                        forwarded = true;
                                        break;
                                    }
                                }
                                else if (e.val && e.val->getType() == MirOperandType::Integer)
                                {
                                    auto *imm = e.val->get<MirInteger>();
                                    if (imm->getMirType() == dst->getMirType())
                                    {
                                        SourceReference *srcRef = inst->getSourceRef();
                                        MirInstructionBuilder insertB(m_ctx, inst, InsertionType::InsertBefore);
                                        insertB.MOV(srcRef, dst, imm);
                                        instBuilder.erase(inst);
                                        setConst(dst->getRegId(), imm);
                                        ++m_result.m_loadsForwarded;
                                        modified = true;
                                        forwarded = true;
                                        break;
                                    }
                                }
                            }
                        }
                        if (!forwarded)
                        {
                            blockLoads.push_back({ loadLoc, dst->getMirType(), dst });
                        }
                    }
                }
                continue;
            }

            if (aaPass)
            {
                MirInstructionFlags flags = inst->getFlags();
                if (inst->getTargetDesc())
                    flags = flags | inst->getTargetDesc()->getTargetFlags();

                if ((flags & (MirInstructionFlags::WritesMemory | MirInstructionFlags::IsCall |
                              MirInstructionFlags::HasSideEffect)) ||
                    op == MirInstructionOpCode::CALL || op == MirInstructionOpCode::SYSCALL ||
                    op == MirInstructionOpCode::THROW || op == MirInstructionOpCode::TARGET_INST)
                {
                    blockLoads.erase(std::remove_if(blockLoads.begin(),
                                                    blockLoads.end(),
                                                    [&](const LoadEntry &e)
                                                    {
                                                        const ModRefInfo mr = aaPass->getModRefInfo(func, inst, e.loc);
                                                        return mr == ModRefInfo::Mod || mr == ModRefInfo::ModRef;
                                                    }),
                                     blockLoads.end());
                }
            }

            // 4. Constant folding & algebraic identities for pure virtual-def instructions.
            if (inst->getOperandCount() == 0)
                continue;
            auto *dst = inst->getOperand(0) ? inst->getOperand(0)->get<MirRegister>() : nullptr;
            if (!dst || !dst->isVirtual())
                continue;
            MirType *dstType = dst->getMirType();

            // 4a. Integer binary ops.
            if (inst->getOperandCount() >= 3 &&
                (op == MirInstructionOpCode::ADD || op == MirInstructionOpCode::SUB || op == MirInstructionOpCode::MUL ||
                 op == MirInstructionOpCode::IMUL || op == MirInstructionOpCode::DIV ||
                 op == MirInstructionOpCode::IDIV || op == MirInstructionOpCode::SDIV ||
                 op == MirInstructionOpCode::UDIV || op == MirInstructionOpCode::REM || op == MirInstructionOpCode::AND ||
                 op == MirInstructionOpCode::OR || op == MirInstructionOpCode::XOR || op == MirInstructionOpCode::SHL ||
                 op == MirInstructionOpCode::SHR || op == MirInstructionOpCode::SAR))
            {
                MirOperand *lhs = inst->getOperand(1);
                MirOperand *rhs = inst->getOperand(2);
                MirInteger *kLhs = getKnownInt(lhs);
                MirInteger *kRhs = getKnownInt(rhs);

                FlexInt folded(int64_t{ 0 }, dstType ? dstType->getTotalSizeInBits() : 64);
                if (kLhs && kRhs && tryFoldIntBinary(op, kLhs, kRhs, dstType, folded))
                {
                    rewriteToMovImm(dst, opBuilder.buildInt(dstType, folded, inst->getSourceRef()), true);
                    continue;
                }

                // Algebraic identities.
                auto isZero = [](const MirInteger *i) { return i && i->getValue().isZero(); };
                auto isOne = [](const MirInteger *i)
                {
                    if (!i)
                        return false;
                    const size_t bits = i->getValue().getBitSize();
                    if (bits == 0 || bits > 64)
                        return false;
                    return i->getValue().getU64() == 1;
                };
                auto isAllOnes = [dstType](const MirInteger *i)
                {
                    if (!i || !dstType)
                        return false;
                    const size_t bits = dstType->getTotalSizeInBits();
                    if (bits == 0 || bits > 64)
                        return false;
                    FlexInt v = resizeFlexInt(i->getValue(), bits, true);
                    return v.getI64() == -1;
                };
                auto tryAliasOperand = [&](MirOperand *opnd) -> bool
                {
                    if (opnd && opnd->getType() == MirOperandType::Register)
                    {
                        auto *r = opnd->get<MirRegister>();
                        if (r->isVirtual() && r->getMirType() == dstType)
                        {
                            aliasAndErase(dst, r, false);
                            return true;
                        }
                    }
                    return false;
                };
                auto foldToZero = [&]()
                {
                    FlexInt z(int64_t{ 0 }, dstType->getTotalSizeInBits());
                    rewriteToMovImm(dst, opBuilder.buildInt(dstType, z, inst->getSourceRef()), false);
                };

                if (op == MirInstructionOpCode::ADD)
                {
                    if (isZero(kRhs) && tryAliasOperand(lhs))
                        continue;
                    if (isZero(kLhs) && tryAliasOperand(rhs))
                        continue;
                }
                else if (op == MirInstructionOpCode::SUB)
                {
                    if (isZero(kRhs) && tryAliasOperand(lhs))
                        continue;
                    if (areSameVReg(lhs, rhs))
                    {
                        foldToZero();
                        continue;
                    }
                }
                else if (op == MirInstructionOpCode::MUL || op == MirInstructionOpCode::IMUL)
                {
                    if (isZero(kRhs) || isZero(kLhs))
                    {
                        foldToZero();
                        continue;
                    }
                    if (isOne(kRhs) && tryAliasOperand(lhs))
                        continue;
                    if (isOne(kLhs) && tryAliasOperand(rhs))
                        continue;
                }
                else if (op == MirInstructionOpCode::AND)
                {
                    if (isZero(kRhs) || isZero(kLhs))
                    {
                        foldToZero();
                        continue;
                    }
                    if (isAllOnes(kRhs) && tryAliasOperand(lhs))
                        continue;
                    if (isAllOnes(kLhs) && tryAliasOperand(rhs))
                        continue;
                    if (areSameVReg(lhs, rhs) && tryAliasOperand(lhs))
                        continue;
                }
                else if (op == MirInstructionOpCode::OR)
                {
                    if (isZero(kRhs) && tryAliasOperand(lhs))
                        continue;
                    if (isZero(kLhs) && tryAliasOperand(rhs))
                        continue;
                    if (areSameVReg(lhs, rhs) && tryAliasOperand(lhs))
                        continue;
                }
                else if (op == MirInstructionOpCode::XOR)
                {
                    if (isZero(kRhs) && tryAliasOperand(lhs))
                        continue;
                    if (isZero(kLhs) && tryAliasOperand(rhs))
                        continue;
                    if (areSameVReg(lhs, rhs))
                    {
                        foldToZero();
                        continue;
                    }
                }
                else if (op == MirInstructionOpCode::SHL || op == MirInstructionOpCode::SHR ||
                         op == MirInstructionOpCode::SAR)
                {
                    if (isZero(kRhs) && tryAliasOperand(lhs))
                        continue;
                }
            }

            // 4b. Integer comparisons.
            if (inst->getOperandCount() >= 3 &&
                (op == MirInstructionOpCode::CMP_EQ || op == MirInstructionOpCode::CMP_NE ||
                 op == MirInstructionOpCode::CMP_SLT || op == MirInstructionOpCode::CMP_SLE ||
                 op == MirInstructionOpCode::CMP_SGT || op == MirInstructionOpCode::CMP_SGE ||
                 op == MirInstructionOpCode::CMP_ULT || op == MirInstructionOpCode::CMP_ULE ||
                 op == MirInstructionOpCode::CMP_UGT || op == MirInstructionOpCode::CMP_UGE))
            {
                MirOperand *lhs = inst->getOperand(1);
                MirOperand *rhs = inst->getOperand(2);
                MirInteger *kLhs = getKnownInt(lhs);
                MirInteger *kRhs = getKnownInt(rhs);

                bool cmpRes = false;
                if (kLhs && kRhs && tryFoldIntCompare(op, kLhs, kRhs, cmpRes))
                {
                    FlexInt v(uint64_t{ cmpRes ? 1ULL : 0ULL }, dstType->getTotalSizeInBits());
                    rewriteToMovImm(dst, opBuilder.buildInt(dstType, v, inst->getSourceRef()), true);
                    continue;
                }
                if (areSameVReg(lhs, rhs))
                {
                    const bool isReflexiveTrue =
                            (op == MirInstructionOpCode::CMP_EQ || op == MirInstructionOpCode::CMP_SLE ||
                             op == MirInstructionOpCode::CMP_SGE || op == MirInstructionOpCode::CMP_ULE ||
                             op == MirInstructionOpCode::CMP_UGE);
                    FlexInt v(uint64_t{ isReflexiveTrue ? 1ULL : 0ULL }, dstType->getTotalSizeInBits());
                    rewriteToMovImm(dst, opBuilder.buildInt(dstType, v, inst->getSourceRef()), false);
                    continue;
                }
            }

            // 4c. Unary ops & casts.
            if (inst->getOperandCount() >= 2 &&
                (op == MirInstructionOpCode::NEG || op == MirInstructionOpCode::NOT ||
                 op == MirInstructionOpCode::TRUNC || op == MirInstructionOpCode::ZEXT ||
                 op == MirInstructionOpCode::SEXT))
            {
                if (MirInteger *kSrc = getKnownInt(inst->getOperand(1));
                    kSrc && dstType && dstType->getKind() == MirTypeKind::Integer)
                {
                    const size_t bits = dstType->getTotalSizeInBits();
                    if (bits > 0)
                    {
                        FlexInt v = kSrc->getValue();
                        if (op == MirInstructionOpCode::NEG)
                        {
                            FlexInt zero(int64_t{ 0 }, bits);
                            v = resizeFlexInt(zero - resizeFlexInt(v, bits, false), bits, false);
                        }
                        else if (op == MirInstructionOpCode::NOT)
                        {
                            v = resizeFlexInt(~resizeFlexInt(v, bits, false), bits, false);
                        }
                        else if (op == MirInstructionOpCode::TRUNC || op == MirInstructionOpCode::ZEXT)
                        {
                            v = resizeFlexInt(v, bits, false);
                        }
                        else if (op == MirInstructionOpCode::SEXT)
                        {
                            const size_t srcBits = kSrc->getValue().getBitSize();
                            if (srcBits > 0)
                                v = resizeFlexInt(v, srcBits, true);
                            v = resizeFlexInt(v, bits, true);
                            v = resizeFlexInt(v, bits, false);
                        }
                        rewriteToMovImm(dst, opBuilder.buildInt(dstType, v, inst->getSourceRef()), true);
                        continue;
                    }
                }
            }

            // 4d. SELECT.
            if (op == MirInstructionOpCode::SELECT && inst->getOperandCount() >= 4)
            {
                MirOperand *chosen = nullptr;
                bool wasConst = false;
                if (MirInteger *kCond = getKnownInt(inst->getOperand(1)))
                {
                    chosen = !kCond->getValue().isZero() ? inst->getOperand(2) : inst->getOperand(3);
                    wasConst = true;
                }
                else if (areOperandsEqual(inst->getOperand(2), inst->getOperand(3)))
                {
                    chosen = inst->getOperand(2);
                }

                if (chosen)
                {
                    if (chosen->getType() == MirOperandType::Register)
                    {
                        auto *r = chosen->get<MirRegister>();
                        if (r->isVirtual() && r->getMirType() == dstType)
                        {
                            aliasAndErase(dst, r, false);
                            continue;
                        }
                    }
                    else if (chosen->getType() == MirOperandType::Integer)
                    {
                        auto *imm = chosen->get<MirInteger>();
                        if (imm->getMirType() == dstType)
                        {
                            rewriteToMovImm(dst, imm, wasConst);
                            continue;
                        }
                    }
                }
            }

            // 5. Pure Expression CSE.
            if (isPureCseCandidate(op))
            {
                ExprKey key;
                key.opcode = op;
                key.dstType = dstType;
                for (size_t i = 1; i < inst->getOperandCount(); ++i)
                {
                    key.pushOp(makeOperandKey(inst->getOperand(i)));
                }
                if (isCommutativeCseOp(op) && key.size() == 2 && key[1] < key[0])
                {
                    std::swap(key[0], key[1]);
                }

                if (auto itE = exprTable.find(key); itE != exprTable.end())
                {
                    MirRegister *leader = itE->second;
                    if (leader && leader->getMirType() == dstType)
                    {
                        aliasAndErase(dst, leader, true);
                        continue;
                    }
                }
                else
                {
                    setExpr(key, dst);
                }
            }
        }
    };

    // Iterative dominator-tree preorder walk.
    struct DomWalkFrame
    {
        MirBlock *block;
        bool entering;
        size_t savedLeaderUndo{ 0 };
        size_t savedConstUndo{ 0 };
        size_t savedExprUndo{ 0 };
    };

    std::vector<DomWalkFrame> domStack;
    domStack.push_back({ func->getEntryPoint(), true, 0, 0, 0 });

    while (!domStack.empty())
    {
        DomWalkFrame frame = domStack.back();
        domStack.pop_back();

        if (!frame.block)
            continue;

        if (frame.entering)
        {
            const size_t lMark = leaderUndo.size();
            const size_t cMark = constUndo.size();
            const size_t eMark = exprUndo.size();

            processBlock(frame.block);

            domStack.push_back({ frame.block, false, lMark, cMark, eMark });

            const std::span<const MirId> children = cfg->getDomTreeChildren(frame.block->getId());
            for (auto rIt = children.rbegin(); rIt != children.rend(); ++rIt)
            {
                if (MirBlock *child = func->getBlock(*rIt))
                {
                    domStack.push_back({ child, true, 0, 0, 0 });
                }
            }
        }
        else
        {
            while (leaderUndo.size() > frame.savedLeaderUndo)
            {
                const LeaderUndo &u = leaderUndo.back();
                if (u.hadPrev)
                    regLeader[u.regId] = u.prev;
                else
                    regLeader.erase(u.regId);
                leaderUndo.pop_back();
            }
            while (constUndo.size() > frame.savedConstUndo)
            {
                const ConstUndo &u = constUndo.back();
                if (u.hadPrev)
                    constInt[u.regId] = u.prev;
                else
                    constInt.erase(u.regId);
                constUndo.pop_back();
            }
            while (exprUndo.size() > frame.savedExprUndo)
            {
                const ExprUndo &u = exprUndo.back();
                if (u.hadPrev)
                    exprTable[u.key] = u.prev;
                else
                    exprTable.erase(u.key);
                exprUndo.pop_back();
            }
        }
    }

    // 6. Worklist SSA Dead Code Elimination (DCE).
    std::vector<MirInstruction *> dceWorklist;
    std::unordered_set<MirInstruction *> inWorklist;
    for (MirBlock *block : func->getBlocks())
    {
        for (MirInstruction *inst : block->getInstructions())
        {
            if (isDceEligible(inst, m_ctx->getTargetTransformInfo()))
            {
                dceWorklist.push_back(inst);
                inWorklist.insert(inst);
            }
        }
    }

    MirInstructionBuilder dceBuilder(m_ctx, static_cast<MirBlock *>(nullptr), InsertionType::Append);
    while (!dceWorklist.empty())
    {
        MirInstruction *inst = dceWorklist.back();
        dceWorklist.pop_back();
        inWorklist.erase(inst);

        if (!inst || !inst->getOwner() || !isDceEligible(inst, m_ctx->getTargetTransformInfo()))
            continue;

        bool anyDefUsed = false;
        for (size_t i = 0; i < inst->getOperandCount(); ++i)
        {
            if (inst->getOperandFlag(i) & MirOperandFlag::Write)
            {
                MirOperand *op = inst->getOperand(i);
                if (op && op->getType() == MirOperandType::Register)
                {
                    const auto *r = op->get<MirRegister>();
                    if (!r->isVirtual() || regInfo->getUseCount(r->getRegId()) > 0)
                    {
                        anyDefUsed = true;
                        break;
                    }
                }
            }
        }

        if (anyDefUsed)
            continue;

        // Collect operand def instructions before erasing.
        std::vector<MirInstruction *> candidateDefs;
        for (size_t i = 0; i < inst->getOperandCount(); ++i)
        {
            if (!(inst->getOperandFlag(i) & MirOperandFlag::Read))
                continue;
            MirOperand *op = inst->getOperand(i);
            if (!op)
                continue;
            MirInstruction::visitOperandRegisters(op,
                                                  MirOperandFlag::Read,
                                                  [&](MirRegister *r, MirOperandFlag)
                                                  {
                                                      if (r && r->isVirtual())
                                                      {
                                                          if (MirInstruction *def = regInfo->getDef(r->getRegId()))
                                                          {
                                                              candidateDefs.push_back(def);
                                                          }
                                                      }
                                                  });
        }

        dceBuilder.erase(inst);
        ++m_result.m_deadInstsEliminated;
        modified = true;

        for (MirInstruction *def : candidateDefs)
        {
            if (def && def->getOwner() && isDceEligible(def, m_ctx->getTargetTransformInfo()) && inWorklist.insert(def).second)
            {
                dceWorklist.push_back(def);
            }
        }
    }

    return { .m_modifiedMir = modified, .m_executed = true, .m_succeeded = true };
}
