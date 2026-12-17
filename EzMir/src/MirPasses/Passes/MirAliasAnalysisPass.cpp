#include "MirPasses/Passes/MirAliasAnalysisPass.h"
#include "Target/IMirTargetTransformInfo.h"
#include "Block/MirBlock.h"
#include "Builder/MirBuilderContext.h"
#include "Diagnostics/DiagnosticCollector.h"
#include "Function/MirFunction.h"
#include "Function/MirFunctionRegisterInfo.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionSet.h"
#include "Instruction/MirTargetInstructionDesc.h"
#include "Operand/MirOperands.h"
#include "Type/MirType.h"
#include <limits>

namespace
{

constexpr int MaxTraceDepth = 16;

uint64_t typeSizeBytes(const MirType *type)
{
    if (!type)
        return 0;
    const size_t bits = type->getTotalSizeInBits();
    return bits == 0 ? 0 : static_cast<uint64_t>((bits + 7) / 8);
}

bool fitsSignedPtrWidth(int64_t val, size_t ptrBits)
{
    if (ptrBits == 0 || ptrBits >= 64)
        return true;
    const int64_t minVal = -(int64_t{ 1 } << (ptrBits - 1));
    const int64_t maxVal = (int64_t{ 1 } << (ptrBits - 1)) - 1;
    return val >= minVal && val <= maxVal;
}

int64_t signExtendFlexOffset(const FlexInt &v, size_t ptrBits)
{
    size_t bits = v.getBitSize();
    if (bits == 0 || (ptrBits > 0 && bits > ptrBits))
    {
        bits = (ptrBits > 0 && ptrBits <= 64) ? ptrBits : 64;
    }
    if (bits >= 64)
    {
        return v.getI64();
    }
    const uint64_t mask = (uint64_t{ 1 } << bits) - 1;
    const uint64_t raw = v.getU64() & mask;
    if (raw & (uint64_t{ 1 } << (bits - 1)))
    {
        return static_cast<int64_t>(raw | ~mask);
    }
    return static_cast<int64_t>(raw);
}

bool addOffsetChecked(int64_t a, int64_t b, int64_t &out, size_t ptrBits = 64)
{
    if ((b > 0 && a > std::numeric_limits<int64_t>::max() - b) ||
        (b < 0 && a < std::numeric_limits<int64_t>::min() - b))
    {
        return false;
    }
    const int64_t sum = a + b;
    if (!fitsSignedPtrWidth(sum, ptrBits))
    {
        return false;
    }
    out = sum;
    return true;
}

bool subOffsetChecked(int64_t a, int64_t b, int64_t &out, size_t ptrBits = 64)
{
    if (b == std::numeric_limits<int64_t>::min())
    {
        return false;
    }
    return addOffsetChecked(a, -b, out, ptrBits);
}

} // namespace

MirAliasAnalysisPass::MirAliasAnalysisPass(MirBuilderContext *ctx) :
    m_ctx(ctx), m_localPool(), m_escapedStackObjects(&m_localPool), m_escapedAllocaRegs(&m_localPool)
{
}

const char *MirAliasAnalysisPass::getName() const { return "MirAliasAnalysisPass"; }

MirPassIterationPlace MirAliasAnalysisPass::getIterationPlace() const { return MirPassIterationPlace::Function; }

void MirAliasAnalysisPass::reset()
{
    m_escapedStackObjects.clear();
    m_escapedAllocaRegs.clear();
}

void MirAliasAnalysisPass::printResult()
{
    auto diag = m_ctx->getDiagCollector();
    diag->trace(getName(),
                "AliasAnalysis: {} functions analyzed ({} stack-object maps, {} alloca-reg maps)",
                m_escapedStackObjects.size(),
                m_escapedStackObjects.size(),
                m_escapedAllocaRegs.size());
}

void MirAliasAnalysisPass::markEscapedOperand(const MirFunction *func, const MirOperand *op)
{
    if (!func || !op)
        return;

    const MemoryLocation loc = getLocation(func, op, 0);
    if (loc.m_kind == MemoryLocation::BaseKind::StackObject)
    {
        m_escapedStackObjects[func->getId()].insert(loc.m_baseId);
    }
    else if (loc.m_kind == MemoryLocation::BaseKind::AllocaReg)
    {
        m_escapedAllocaRegs[func->getId()].insert(loc.m_baseId);
    }
}

MirPassResult MirAliasAnalysisPass::run(IntrusiveLinkedList<MirFunction>::const_iterator it,
                                        MirPassManager * /*passManager*/)
{
    MirFunction *func = *it;
    if (!func)
    {
        return { .m_modifiedMir = false, .m_executed = true, .m_succeeded = true };
    }

    const MirId funcId = func->getId();
    auto &escStack = m_escapedStackObjects.try_emplace(funcId, std::pmr::unordered_set<MirId>(&m_localPool)).first->second;
    auto &escAlloca = m_escapedAllocaRegs.try_emplace(funcId, std::pmr::unordered_set<MirId>(&m_localPool)).first->second;
    escStack.clear();
    escAlloca.clear();

    struct TrackedPtr
    {
        MirId regId;
        MemoryLocation::BaseKind kind;
        MirId baseId;
    };

    std::vector<TrackedPtr> worklist;
    std::unordered_set<uint64_t> visitedTracked;
    MirFunctionRegisterInfo *regInfo = func->getRegisterInfo();

    auto markBaseEscaped = [&](MemoryLocation::BaseKind kind, MirId baseId)
    {
        if (kind == MemoryLocation::BaseKind::StackObject)
            escStack.insert(baseId);
        else if (kind == MemoryLocation::BaseKind::AllocaReg)
            escAlloca.insert(baseId);
    };

    auto enqueueVReg = [&](MirRegister *reg, MemoryLocation::BaseKind kind, MirId baseId)
    {
        if (!reg || !reg->isVirtual())
            return;
        const uint64_t key = (static_cast<uint64_t>(reg->getRegId()) * 0x9e3779b97f4a7c15ULL) ^
                (static_cast<uint64_t>(kind) << 56) ^ baseId;
        if (visitedTracked.insert(key).second)
        {
            worklist.push_back({ reg->getRegId(), kind, baseId });
        }
    };

    auto processPointerUse = [&](MirInstruction *inst,
                                 size_t opIdx,
                                 MirId trackedRegId,
                                 MemoryLocation::BaseKind kind,
                                 MirId baseId)
    {
        if (!inst)
            return;

        const MirInstructionOpCode op = inst->getOpCode();
        const MirOperand *opnd = inst->getOperand(opIdx);

        // If the pointer is inside a MirMemory operand as the index register, mark escaped.
        if (opnd && opnd->getType() == MirOperandType::Memory && trackedRegId != MIRID_INVALID)
        {
            const auto *mem = opnd->get<MirMemory>();
            if (mem && mem->getIndex() && mem->getIndex()->isVirtual() && mem->getIndex()->getRegId() == trackedRegId)
            {
                markBaseEscaped(kind, baseId);
                return;
            }
        }

        if ((op == MirInstructionOpCode::LOAD || op == MirInstructionOpCode::VLOAD) && opIdx == 1)
        {
            return; // Safe dereference.
        }
        if ((op == MirInstructionOpCode::STORE || op == MirInstructionOpCode::VSTORE) && opIdx == 0)
        {
            return; // Safe store address (opIdx 1 is stored value, which escapes).
        }
        if ((op == MirInstructionOpCode::CMP_EQ || op == MirInstructionOpCode::CMP_NE ||
             op == MirInstructionOpCode::CMP_SLT || op == MirInstructionOpCode::CMP_SLE ||
             op == MirInstructionOpCode::CMP_SGT || op == MirInstructionOpCode::CMP_SGE ||
             op == MirInstructionOpCode::CMP_ULT || op == MirInstructionOpCode::CMP_ULE ||
             op == MirInstructionOpCode::CMP_UGT || op == MirInstructionOpCode::CMP_UGE) &&
            (opIdx == 1 || opIdx == 2))
        {
            return; // Safe pointer comparison.
        }

        if ((op == MirInstructionOpCode::MOV || op == MirInstructionOpCode::MOV_ADDR ||
             op == MirInstructionOpCode::BITCAST) &&
            opIdx == 1 && inst->getOperandCount() >= 1)
        {
            MirOperand *dst = inst->getOperand(0);
            if (dst && dst->getType() == MirOperandType::Register)
            {
                enqueueVReg(dst->get<MirRegister>(), kind, baseId);
                return;
            }
        }

        if ((op == MirInstructionOpCode::ADD || op == MirInstructionOpCode::SUB) && inst->getOperandCount() >= 3 &&
            (opIdx == 1 || (op == MirInstructionOpCode::ADD && opIdx == 2)))
        {
            const size_t otherIdx = (opIdx == 1) ? 2 : 1;
            const MirOperand *other = inst->getOperand(otherIdx);
            if (other && other->getType() == MirOperandType::Integer)
            {
                MirOperand *dst = inst->getOperand(0);
                if (dst && dst->getType() == MirOperandType::Register)
                {
                    enqueueVReg(dst->get<MirRegister>(), kind, baseId);
                    return;
                }
            }
        }

        // Any other use (CALL, PUSH_ARG, STORE value, RET, SYSCALL, THROW, PHI, SELECT,
        // non-constant pointer arithmetic, etc.) conservatively marks the base as escaped.
        markBaseEscaped(kind, baseId);
    };

    // Seed worklist from ALLOC instructions and StackFrameObject references.
    for (MirBlock *block : func->getBlocks())
    {
        for (MirInstruction *inst : block->getInstructions())
        {
            const MirInstructionOpCode op = inst->getOpCode();
            if (op == MirInstructionOpCode::ALLOC && inst->getOperandCount() >= 1)
            {
                MirOperand *dst = inst->getOperand(0);
                if (dst && dst->getType() == MirOperandType::Register)
                {
                    MirRegister *r = dst->get<MirRegister>();
                    if (r && r->isVirtual())
                    {
                        enqueueVReg(r, MemoryLocation::BaseKind::AllocaReg, r->getRegId());
                    }
                }
            }

            for (size_t i = 0; i < inst->getOperandCount(); ++i)
            {
                const MirOperand *opnd = inst->getOperand(i);
                if (!opnd)
                    continue;
                if (opnd->getType() == MirOperandType::Reference)
                {
                    if (const auto *ref = opnd->get<MirReference>(); ref && ref->isStackFrameObject())
                    {
                        processPointerUse(inst, i, MIRID_INVALID, MemoryLocation::BaseKind::StackObject, ref->getRefId());
                    }
                }
                else if (opnd->getType() == MirOperandType::Memory)
                {
                    if (const auto *mem = opnd->get<MirMemory>(); mem && mem->getBase() &&
                        mem->getBase()->getType() == MirOperandType::Reference)
                    {
                        if (const auto *ref = mem->getBase()->get<MirReference>(); ref && ref->isStackFrameObject())
                        {
                            processPointerUse(inst, i, MIRID_INVALID, MemoryLocation::BaseKind::StackObject, ref->getRefId());
                        }
                    }
                }
            }
        }
    }

    // Propagate tracked pointer bases through def-use chains.
    while (!worklist.empty())
    {
        const TrackedPtr cur = worklist.back();
        worklist.pop_back();

        if (!regInfo)
            continue;
        const auto *uses = regInfo->getUses(cur.regId);
        if (!uses)
            continue;

        for (const MirVRegUse &u : *uses)
        {
            processPointerUse(u.m_userInst, u.m_operandIndex, cur.regId, cur.kind, cur.baseId);
        }
    }

    return { .m_modifiedMir = false, .m_executed = true, .m_succeeded = true };
}

bool MirAliasAnalysisPass::isEscaped(MirId funcId, MemoryLocation::BaseKind kind, MirId baseId) const
{
    if (kind == MemoryLocation::BaseKind::StackObject)
    {
        auto it = m_escapedStackObjects.find(funcId);
        return it != m_escapedStackObjects.end() && it->second.find(baseId) != it->second.end();
    }
    if (kind == MemoryLocation::BaseKind::AllocaReg)
    {
        auto it = m_escapedAllocaRegs.find(funcId);
        return it != m_escapedAllocaRegs.end() && it->second.find(baseId) != it->second.end();
    }
    return true;
}

MemoryLocation MirAliasAnalysisPass::getLocation(const MirFunction *func,
                                                 const MirOperand *addrOp,
                                                 uint64_t sizeBytes) const
{
    std::unordered_set<MirId> visitedRegs;
    return traceAddress(func, addrOp, sizeBytes, 0, visitedRegs);
}

MemoryLocation MirAliasAnalysisPass::traceAddress(const MirFunction *func,
                                                  const MirOperand *op,
                                                  uint64_t sizeBytes,
                                                  int depth,
                                                  std::unordered_set<MirId> &visitedRegs) const
{
    MemoryLocation unknown;
    unknown.m_sizeBytes = sizeBytes;

    if (!func || !op || depth >= MaxTraceDepth)
    {
        return unknown;
    }

    if (op->getType() == MirOperandType::Reference)
    {
        const auto *ref = op->get<MirReference>();
        if (!ref)
            return unknown;

        if (ref->isStackFrameObject())
        {
            return { .m_kind = MemoryLocation::BaseKind::StackObject,
                     .m_baseId = ref->getRefId(),
                     .m_offset = static_cast<int64_t>(ref->getOffset()),
                     .m_offsetKnown = true,
                     .m_sizeBytes = sizeBytes };
        }
        if (ref->isGlobalVar())
        {
            return { .m_kind = MemoryLocation::BaseKind::GlobalVar,
                     .m_baseId = ref->getRefId(),
                     .m_offset = static_cast<int64_t>(ref->getOffset()),
                     .m_offsetKnown = true,
                     .m_sizeBytes = sizeBytes };
        }
        return unknown;
    }

    if (op->getType() == MirOperandType::Memory)
    {
        const auto *mem = op->get<MirMemory>();
        if (!mem || !mem->getBase())
            return unknown;

        MemoryLocation loc = traceAddress(func, mem->getBase(), sizeBytes, depth + 1, visitedRegs);
        if (loc.m_kind == MemoryLocation::BaseKind::Unknown)
            return unknown;

        if (mem->getIndex() != nullptr)
        {
            loc.m_offsetKnown = false;
            return loc;
        }

        if (loc.m_offsetKnown && mem->getDisplacement())
        {
            const size_t ptrBits = m_ctx->getTargetTransformInfo()->getPointerBitWidth();
            int64_t newOffset = 0;
            const int64_t disp = signExtendFlexOffset(mem->getDisplacement()->getValue(), ptrBits);
            if (addOffsetChecked(loc.m_offset, disp, newOffset, ptrBits))
            {
                loc.m_offset = newOffset;
            }
            else
            {
                loc.m_offsetKnown = false;
            }
        }
        return loc;
    }

    if (op->getType() == MirOperandType::Register)
    {
        const auto *reg = op->get<MirRegister>();
        if (!reg || !reg->isVirtual())
            return unknown;

        if (!visitedRegs.insert(reg->getRegId()).second)
            return unknown;

        MirFunctionRegisterInfo *regInfo = const_cast<MirFunction *>(func)->getRegisterInfo();
        MirInstruction *def = regInfo ? regInfo->getDef(reg->getRegId()) : nullptr;
        if (!def)
            return unknown;

        const MirInstructionOpCode opcode = def->getOpCode();
        if (opcode == MirInstructionOpCode::ALLOC)
        {
            return { .m_kind = MemoryLocation::BaseKind::AllocaReg,
                     .m_baseId = reg->getRegId(),
                     .m_offset = 0,
                     .m_offsetKnown = true,
                     .m_sizeBytes = sizeBytes };
        }

        if ((opcode == MirInstructionOpCode::MOV || opcode == MirInstructionOpCode::MOV_ADDR ||
             opcode == MirInstructionOpCode::BITCAST) &&
            def->getOperandCount() >= 2)
        {
            return traceAddress(func, def->getOperand(1), sizeBytes, depth + 1, visitedRegs);
        }

        if ((opcode == MirInstructionOpCode::ADD || opcode == MirInstructionOpCode::SUB) &&
            def->getOperandCount() >= 3)
        {
            const MirOperand *lhs = def->getOperand(1);
            const MirOperand *rhs = def->getOperand(2);
            const MirOperand *baseOp = nullptr;
            const MirInteger *immOp = nullptr;

            if (rhs && rhs->getType() == MirOperandType::Integer)
            {
                baseOp = lhs;
                immOp = rhs->get<MirInteger>();
            }
            else if (opcode == MirInstructionOpCode::ADD && lhs && lhs->getType() == MirOperandType::Integer)
            {
                baseOp = rhs;
                immOp = lhs->get<MirInteger>();
            }

            if (baseOp && immOp)
            {
                MemoryLocation loc = traceAddress(func, baseOp, sizeBytes, depth + 1, visitedRegs);
                if (loc.m_kind != MemoryLocation::BaseKind::Unknown && loc.m_offsetKnown)
                {
                    const size_t ptrBits = m_ctx->getTargetTransformInfo()->getPointerBitWidth();
                    int64_t newOffset = 0;
                    const int64_t delta = signExtendFlexOffset(immOp->getValue(), ptrBits);
                    const bool ok = (opcode == MirInstructionOpCode::ADD)
                            ? addOffsetChecked(loc.m_offset, delta, newOffset, ptrBits)
                            : subOffsetChecked(loc.m_offset, delta, newOffset, ptrBits);
                    if (ok)
                    {
                        loc.m_offset = newOffset;
                    }
                    else
                    {
                        loc.m_offsetKnown = false;
                    }
                }
                return loc;
            }
        }
    }

    return unknown;
}

AliasResult MirAliasAnalysisPass::alias(const MirFunction *func,
                                        const MemoryLocation &a,
                                        const MemoryLocation &b) const
{
    if (a.m_kind != MemoryLocation::BaseKind::Unknown && b.m_kind != MemoryLocation::BaseKind::Unknown)
    {
        if (a.m_kind != b.m_kind || a.m_baseId != b.m_baseId)
        {
            return AliasResult::NoAlias;
        }

        if (a.m_offsetKnown && b.m_offsetKnown && a.m_sizeBytes > 0 && b.m_sizeBytes > 0)
        {
            if (a.m_offset == b.m_offset && a.m_sizeBytes == b.m_sizeBytes)
            {
                return AliasResult::MustAlias;
            }

            const size_t ptrBits = m_ctx->getTargetTransformInfo()->getPointerBitWidth();
            int64_t aEnd = 0;
            int64_t bEnd = 0;
            if (a.m_sizeBytes <= static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) &&
                b.m_sizeBytes <= static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) &&
                addOffsetChecked(a.m_offset, static_cast<int64_t>(a.m_sizeBytes), aEnd, ptrBits) &&
                addOffsetChecked(b.m_offset, static_cast<int64_t>(b.m_sizeBytes), bEnd, ptrBits))
            {
                if (aEnd <= b.m_offset || bEnd <= a.m_offset)
                {
                    return AliasResult::NoAlias;
                }
            }
        }

        return AliasResult::MayAlias;
    }

    if (func)
    {
        const MirId funcId = func->getId();
        if (a.m_kind == MemoryLocation::BaseKind::Unknown &&
            (b.m_kind == MemoryLocation::BaseKind::StackObject || b.m_kind == MemoryLocation::BaseKind::AllocaReg) &&
            !isEscaped(funcId, b.m_kind, b.m_baseId))
        {
            return AliasResult::NoAlias;
        }
        if (b.m_kind == MemoryLocation::BaseKind::Unknown &&
            (a.m_kind == MemoryLocation::BaseKind::StackObject || a.m_kind == MemoryLocation::BaseKind::AllocaReg) &&
            !isEscaped(funcId, a.m_kind, a.m_baseId))
        {
            return AliasResult::NoAlias;
        }
    }

    return AliasResult::MayAlias;
}

ModRefInfo MirAliasAnalysisPass::getModRefInfo(const MirFunction *func,
                                               const MirInstruction *inst,
                                               const MemoryLocation &loc) const
{
    if (!func || !inst)
        return ModRefInfo::ModRef;

    const MirInstructionOpCode op = inst->getOpCode();

    if (op == MirInstructionOpCode::CALL)
    {
        if ((loc.m_kind == MemoryLocation::BaseKind::StackObject ||
             loc.m_kind == MemoryLocation::BaseKind::AllocaReg) &&
            !isEscaped(func->getId(), loc.m_kind, loc.m_baseId))
        {
            return ModRefInfo::NoModRef;
        }
        return ModRefInfo::ModRef;
    }

    if ((op == MirInstructionOpCode::STORE || op == MirInstructionOpCode::VSTORE) && inst->getOperandCount() >= 2)
    {
        const uint64_t sz = inst->getOperand(1) ? typeSizeBytes(inst->getOperand(1)->getMirType()) : 0;
        const MemoryLocation storeLoc = getLocation(func, inst->getOperand(0), sz);
        return alias(func, storeLoc, loc) == AliasResult::NoAlias ? ModRefInfo::NoModRef : ModRefInfo::Mod;
    }

    if ((op == MirInstructionOpCode::LOAD || op == MirInstructionOpCode::VLOAD) && inst->getOperandCount() >= 2)
    {
        const uint64_t sz = inst->getOperand(0) ? typeSizeBytes(inst->getOperand(0)->getMirType()) : 0;
        const MemoryLocation loadLoc = getLocation(func, inst->getOperand(1), sz);
        return alias(func, loadLoc, loc) == AliasResult::NoAlias ? ModRefInfo::NoModRef : ModRefInfo::Ref;
    }

    if (op == MirInstructionOpCode::SYSCALL || op == MirInstructionOpCode::THROW ||
        op == MirInstructionOpCode::TARGET_INST)
    {
        return ModRefInfo::ModRef;
    }

    MirInstructionFlags flags = inst->getFlags();
    if (inst->getTargetDesc())
    {
        flags = flags | inst->getTargetDesc()->getTargetFlags();
    }

    const bool readsMem = flags & MirInstructionFlags::ReadsMemory;
    const bool writesMem = flags & MirInstructionFlags::WritesMemory;
    if (!readsMem && !writesMem && !(flags & MirInstructionFlags::IsCall))
    {
        return ModRefInfo::NoModRef;
    }

    if (readsMem && writesMem)
        return ModRefInfo::ModRef;
    if (writesMem)
        return ModRefInfo::Mod;
    if (readsMem)
        return ModRefInfo::Ref;
    return ModRefInfo::ModRef;
}
