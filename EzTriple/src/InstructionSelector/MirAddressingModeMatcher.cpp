#include "InstructionSelector/MirAddressingModeMatcher.h"
#include "InstructionSelector/MirInstructionSelector.h"
#include "Operand/MirOperands.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionSet.h"
#include "Function/MirFunction.h"
#include "Function/MirFunctionRegisterInfo.h"
#include "Builder/MirBuilderContext.h"
#include "Block/MirBlock.h"
#include "Type/MirType.h"
#include <array>
#include <cstddef>
#include <limits>
#include <memory_resource>

namespace
{

bool is64BitReg(const MirRegister *reg)
{
    return reg && reg->getMirType() && reg->getMirType()->getTotalSizeInBits() == 64;
}

bool isValidIndexReg(const MirRegister *reg)
{
    if (!is64BitReg(reg))
        return false;
    // x86-64 SIB encoding cannot use RSP (regId 4) as an index register.
    if (reg->isPhysical() && reg->getRegId() == 4)
        return false;
    return true;
}

bool tryAccumulateSimm32(int64_t baseDisp, int64_t delta, int64_t &outDisp)
{
    if (delta > 0 && baseDisp > std::numeric_limits<int64_t>::max() - delta)
        return false;
    if (delta < 0 && baseDisp < std::numeric_limits<int64_t>::min() - delta)
        return false;
    const int64_t sum = baseDisp + delta;
    if (sum < std::numeric_limits<int32_t>::min() || sum > std::numeric_limits<int32_t>::max())
        return false;
    outDisp = sum;
    return true;
}

bool tryExtractScaledIndex(MirInstruction *def, MirRegister *&outIndex, uint8_t &outScale)
{
    if (!def)
        return false;

    const auto op = def->getOpCode();
    if (op == MirInstructionOpCode::SHL && def->getOperandCount() >= 3)
    {
        auto *shlSrc = def->getOpAs<MirRegister>(1);
        auto *shlAmt = def->getOpAs<MirInteger>(2);
        if (shlSrc && shlAmt && isValidIndexReg(shlSrc))
        {
            const int64_t shift = shlAmt->getValue().getI64();
            if (shift >= 0 && shift <= 3)
            {
                outIndex = shlSrc;
                outScale = static_cast<uint8_t>(1 << shift);
                return true;
            }
        }
    }
    else if ((op == MirInstructionOpCode::MUL || op == MirInstructionOpCode::IMUL) && def->getOperandCount() >= 3)
    {
        auto *reg1 = def->getOpAs<MirRegister>(1);
        auto *imm1 = def->getOpAs<MirInteger>(1);
        auto *reg2 = def->getOpAs<MirRegister>(2);
        auto *imm2 = def->getOpAs<MirInteger>(2);

        MirRegister *idxReg = nullptr;
        int64_t scaleVal = 0;
        if (reg1 && imm2)
        {
            idxReg = reg1;
            scaleVal = imm2->getValue().getI64();
        }
        else if (imm1 && reg2)
        {
            idxReg = reg2;
            scaleVal = imm1->getValue().getI64();
        }

        if (idxReg && isValidIndexReg(idxReg) &&
            (scaleVal == 1 || scaleVal == 2 || scaleVal == 4 || scaleVal == 8))
        {
            outIndex = idxReg;
            outScale = static_cast<uint8_t>(scaleVal);
            return true;
        }
    }
    return false;
}

bool isBaseDispAddOrSub(MirInstruction *def)
{
    if (!def || def->getOperandCount() < 3)
        return false;
    const auto op = def->getOpCode();
    if (op == MirInstructionOpCode::ADD)
    {
        return (def->getOpAs<MirRegister>(1) && def->getOpAs<MirInteger>(2)) ||
               (def->getOpAs<MirInteger>(1) && def->getOpAs<MirRegister>(2));
    }
    if (op == MirInstructionOpCode::SUB)
    {
        return def->getOpAs<MirRegister>(1) && def->getOpAs<MirInteger>(2);
    }
    return false;
}

} // namespace

/// Stores the selector used to query register uses and definitions during folding.
X86AddressingModeMatcher::X86AddressingModeMatcher(MirInstructionSelector *selector) : m_selector(selector) {}

/**
 * Returns true when def is an unselected, single-use computation that can safely be folded into
 * an addressing mode without crossing a memory-writing or side-effecting instruction.
 */
bool X86AddressingModeMatcher::canFold(MirInstruction *def) const
{
    if (!def)
        return false;
    if (def->isSelected() || def->getTargetDesc() != nullptr || def->isErased())
        return false;
    if (m_currentInst && def->getOwner() != m_currentInst->getOwner())
        return false;

    // Check single-use on the definition's destination register
    if (def->getOperandCount() > 0)
    {
        if (auto *dstReg = def->getOpAs<MirRegister>(0))
        {
            bool hasOne = false;
            if (m_selector && m_selector->hasOneUse(dstReg))
            {
                hasOne = true;
            }
            else if (def->getOwner() && def->getOwner()->getOwner())
            {
                auto *func = def->getOwner()->getOwner();
                if (func->getRegisterInfo() && func->getRegisterInfo()->hasOneUse(dstReg->getRegId()))
                {
                    hasOne = true;
                }
            }
            if (!hasOne)
            {
                return false;
            }
        }
    }

    // Reject folding if def reads any physical register or any virtual register that is
    // redefined between def and m_currentInst.
    std::array<std::byte, 512> stackBuf;
    std::pmr::monotonic_buffer_resource stackRes(stackBuf.data(), stackBuf.size());
    std::pmr::vector<MirRegisterRef> uses(&stackRes);
    def->getUsedRegisters(uses);
    for (const auto &u : uses)
    {
        if (u.isPhysical())
            return false;
    }

    if (m_currentInst && def->getOwner() == m_currentInst->getOwner() && !uses.empty())
    {
        std::pmr::vector<MirRegisterRef> interDefs(&stackRes);
        bool seenDef = false;
        bool reachedCurrent = false;
        for (MirInstruction *inst : def->getOwner()->getInstructions())
        {
            if (inst == def)
            {
                seenDef = true;
                continue;
            }
            if (!seenDef)
                continue;
            if (inst == m_currentInst)
            {
                reachedCurrent = true;
                break;
            }
            inst->getDefinedRegisters(interDefs);
            for (const auto &d : interDefs)
            {
                if (!d.isVirtual())
                    continue;
                for (const auto &u : uses)
                {
                    if (u == d)
                        return false;
                }
            }
        }
        if (!reachedCurrent)
            return false;
    }

    // Pure ALU address computations (ADD, SUB, SHL, MUL, IMUL) do not read memory and
    // therefore cannot alias intervening stores.
    const auto op = def->getOpCode();
    const bool isPureAlu = (op == MirInstructionOpCode::ADD || op == MirInstructionOpCode::SUB ||
                            op == MirInstructionOpCode::SHL || op == MirInstructionOpCode::MUL ||
                            op == MirInstructionOpCode::IMUL);
    if (!isPureAlu && m_selector && m_currentInst)
    {
        if (!m_selector->noInterveningStore(def, m_currentInst))
        {
            return false;
        }
    }

    return true;
}

/**
 * Resolves the defining instruction for a virtual register, trying the selector, the supplied
 * context instruction, the current instruction and finally every function in the module.
 */
MirInstruction *
X86AddressingModeMatcher::getDef(MirBuilderContext *ctx, MirRegister *reg, MirInstruction *contextInst) const
{
    if (!reg || !reg->isVirtual())
        return nullptr;

    if (m_selector)
    {
        if (auto *def = m_selector->getDefiningInstruction(ctx, reg))
            return def;
    }

    if (contextInst && contextInst->getOwner() && contextInst->getOwner()->getOwner())
    {
        auto *func = contextInst->getOwner()->getOwner();
        if (func && func->getRegisterInfo())
            return func->getRegisterInfo()->getDef(reg->getRegId());
    }

    if (m_currentInst && m_currentInst->getOwner() && m_currentInst->getOwner()->getOwner())
    {
        auto *func = m_currentInst->getOwner()->getOwner();
        if (func && func->getRegisterInfo())
            return func->getRegisterInfo()->getDef(reg->getRegId());
    }

    (void)ctx;
    return nullptr;
}

/**
 * Recursively folds ADD/SHL address computations feeding reg into mode, accumulating the
 * displacement and recording each folded definition. Depth is capped to keep matching bounded.
 */
bool X86AddressingModeMatcher::matchSubtree(MirBuilderContext *ctx,
                                            MirRegister *reg,
                                            MatchedAddressingMode &mode,
                                            size_t depth)
{
    if (!reg || !is64BitReg(reg) || depth > 8)
        return false;

    MirInstruction *def = getDef(ctx, reg, nullptr);

    if (!def || !canFold(def))
        return false;

    const auto op = def->getOpCode();
    if (op == MirInstructionOpCode::ADD && def->getOperandCount() >= 3)
    {
        auto *src1Reg = def->getOpAs<MirRegister>(1);
        auto *src1Imm = def->getOpAs<MirInteger>(1);
        auto *src2Reg = def->getOpAs<MirRegister>(2);
        auto *src2Imm = def->getOpAs<MirInteger>(2);

        // Case 1: ADD reg, imm
        if (src1Reg && src2Imm && is64BitReg(src1Reg))
        {
            int64_t newDisp = 0;
            if (!tryAccumulateSimm32(mode.m_disp, src2Imm->getValue().getI64(), newDisp))
                return false;
            mode.m_disp = newDisp;
            mode.m_base = src1Reg;
            mode.m_foldedInstructions.push_back(def);
            matchSubtree(ctx, src1Reg, mode, depth + 1);
            return true;
        }
        // Case 2: ADD imm, reg
        if (src1Imm && src2Reg && is64BitReg(src2Reg))
        {
            int64_t newDisp = 0;
            if (!tryAccumulateSimm32(mode.m_disp, src1Imm->getValue().getI64(), newDisp))
                return false;
            mode.m_disp = newDisp;
            mode.m_base = src2Reg;
            mode.m_foldedInstructions.push_back(def);
            matchSubtree(ctx, src2Reg, mode, depth + 1);
            return true;
        }
        // Case 3: ADD reg1, reg2
        if (src1Reg && src2Reg && mode.m_index == nullptr)
        {
            MirRegister *scaledIdx = nullptr;
            uint8_t scale = 1;

            // Check if src2 is defined by SHL or MUL/IMUL
            MirInstruction *def2 = getDef(ctx, src2Reg, def);
            if (def2 && canFold(def2) && tryExtractScaledIndex(def2, scaledIdx, scale) && is64BitReg(src1Reg))
            {
                mode.m_base = src1Reg;
                mode.m_index = scaledIdx;
                mode.m_scale = scale;
                mode.m_foldedInstructions.push_back(def2);
                mode.m_foldedInstructions.push_back(def);
                matchSubtree(ctx, src1Reg, mode, depth + 1);
                return true;
            }

            // Commutative check: if src1 is defined by SHL or MUL/IMUL
            MirInstruction *def1 = getDef(ctx, src1Reg, def);
            if (def1 && canFold(def1) && tryExtractScaledIndex(def1, scaledIdx, scale) && is64BitReg(src2Reg))
            {
                mode.m_base = src2Reg;
                mode.m_index = scaledIdx;
                mode.m_scale = scale;
                mode.m_foldedInstructions.push_back(def1);
                mode.m_foldedInstructions.push_back(def);
                matchSubtree(ctx, src2Reg, mode, depth + 1);
                return true;
            }

            // Neither is scaled: prefer placing an ADD/SUB-disp tree in base so it continues folding.
            const bool preferSrc2AsBase =
                    !(def1 && canFold(def1) && isBaseDispAddOrSub(def1)) &&
                    (def2 && canFold(def2) && isBaseDispAddOrSub(def2));

            MirRegister *chosenBase = preferSrc2AsBase ? src2Reg : src1Reg;
            MirRegister *chosenIndex = preferSrc2AsBase ? src1Reg : src2Reg;

            if (!isValidIndexReg(chosenIndex) && isValidIndexReg(chosenBase))
            {
                std::swap(chosenBase, chosenIndex);
            }

            if (is64BitReg(chosenBase) && isValidIndexReg(chosenIndex))
            {
                mode.m_base = chosenBase;
                mode.m_index = chosenIndex;
                mode.m_scale = 1;
                mode.m_foldedInstructions.push_back(def);
                matchSubtree(ctx, chosenBase, mode, depth + 1);
                return true;
            }
        }
    }
    else if (op == MirInstructionOpCode::SUB && def->getOperandCount() >= 3)
    {
        auto *src1Reg = def->getOpAs<MirRegister>(1);
        auto *src2Imm = def->getOpAs<MirInteger>(2);
        if (src1Reg && src2Imm && is64BitReg(src1Reg))
        {
            const int64_t subVal = src2Imm->getValue().getI64();
            if (subVal == std::numeric_limits<int64_t>::min())
                return false;
            int64_t newDisp = 0;
            if (!tryAccumulateSimm32(mode.m_disp, -subVal, newDisp))
                return false;
            mode.m_disp = newDisp;
            mode.m_base = src1Reg;
            mode.m_foldedInstructions.push_back(def);
            matchSubtree(ctx, src1Reg, mode, depth + 1);
            return true;
        }
    }
    else if ((op == MirInstructionOpCode::SHL || op == MirInstructionOpCode::MUL ||
              op == MirInstructionOpCode::IMUL) &&
             mode.m_index == nullptr)
    {
        MirRegister *scaledIdx = nullptr;
        uint8_t scale = 1;
        if (tryExtractScaledIndex(def, scaledIdx, scale))
        {
            mode.m_index = scaledIdx;
            mode.m_scale = scale;
            if (mode.m_base == reg)
            {
                mode.m_base = nullptr;
            }
            mode.m_foldedInstructions.push_back(def);
            return true;
        }
    }

    return false;
}

/**
 * Entry point: resets outMode and fills it from an existing memory operand, or decomposes a
 * register/pointer computation tree, or treats a bare immediate as a displacement.
 */
bool X86AddressingModeMatcher::matchAddress(MirBuilderContext *ctx, MirOperand *addrOp, MatchedAddressingMode &outMode)
{
    if (!addrOp)
        return false;

    outMode.m_base = nullptr;
    outMode.m_index = nullptr;
    outMode.m_scale = 1;
    outMode.m_disp = 0;
    outMode.m_foldedInstructions.clear();

    auto finalizeMode = [&]()
    {
        if (outMode.m_base == nullptr && outMode.m_index != nullptr && outMode.m_scale == 1)
        {
            outMode.m_base = outMode.m_index;
            outMode.m_index = nullptr;
            outMode.m_scale = 1;
        }
    };

    if (auto *mem = addrOp->get<MirMemory>())
    {
        const int64_t initDisp = mem->getDisplacement() ? mem->getDisplacement()->getValue().getI64() : 0;
        if (initDisp < std::numeric_limits<int32_t>::min() || initDisp > std::numeric_limits<int32_t>::max())
            return false;

        outMode.m_base = mem->getBase();
        outMode.m_index = mem->getIndex();
        outMode.m_scale = mem->getScale();
        outMode.m_disp = initDisp;

        if (outMode.m_base && !is64BitReg(outMode.m_base))
            return false;
        if (outMode.m_index && !isValidIndexReg(outMode.m_index))
            return false;

        if (outMode.m_base && outMode.m_index == nullptr)
        {
            matchSubtree(ctx, outMode.m_base, outMode, 0);
        }
        finalizeMode();
        return true;
    }

    if (auto *reg = addrOp->get<MirRegister>())
    {
        if (!is64BitReg(reg))
            return false;
        outMode.m_base = reg;
        matchSubtree(ctx, reg, outMode, 0);
        finalizeMode();
        return true;
    }

    if (auto *imm = addrOp->get<MirInteger>())
    {
        const int64_t val = imm->getValue().getI64();
        if (val < std::numeric_limits<int32_t>::min() || val > std::numeric_limits<int32_t>::max())
            return false;
        outMode.m_disp = val;
        return true;
    }

    return false;
}
