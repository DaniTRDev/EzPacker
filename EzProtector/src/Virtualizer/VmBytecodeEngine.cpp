#include "Virtualizer/VmBytecodeEngine.h"
#include "Block/MirBlock.h"
#include "Builder/MirBuilderContext.h"
#include "Core/DeterministicRng.h"
#include "Function/MirFunction.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionSet.h"
#include "Integrity/IntegrityEngine.h"
#include "Operand/MirOperands.h"
#include "Type/MirType.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace EzProtector
{

namespace
{

void appendU8(std::vector<uint8_t> &buf, uint8_t val)
{
    buf.push_back(val);
}

void appendU16(std::vector<uint8_t> &buf, uint16_t val)
{
    buf.push_back(static_cast<uint8_t>(val & 0xFFU));
    buf.push_back(static_cast<uint8_t>((val >> 8) & 0xFFU));
}

void appendU32(std::vector<uint8_t> &buf, uint32_t val)
{
    for (int i = 0; i < 4; ++i)
    {
        buf.push_back(static_cast<uint8_t>((val >> (i * 8)) & 0xFFU));
    }
}

void appendU64(std::vector<uint8_t> &buf, uint64_t val)
{
    for (int i = 0; i < 8; ++i)
    {
        buf.push_back(static_cast<uint8_t>((val >> (i * 8)) & 0xFFU));
    }
}

void patchU32(std::vector<uint8_t> &buf, size_t offset, uint32_t val)
{
    for (int i = 0; i < 4; ++i)
    {
        buf[offset + i] = static_cast<uint8_t>((val >> (i * 8)) & 0xFFU);
    }
}

bool readU8(std::span<const uint8_t> buf, size_t &pc, uint8_t &out)
{
    if (pc >= buf.size())
    {
        return false;
    }
    out = buf[pc++];
    return true;
}

bool readU16(std::span<const uint8_t> buf, size_t &pc, uint16_t &out)
{
    if (pc + 2 > buf.size())
    {
        return false;
    }
    out = static_cast<uint16_t>(buf[pc]) | (static_cast<uint16_t>(buf[pc + 1]) << 8);
    pc += 2;
    return true;
}

bool readU32(std::span<const uint8_t> buf, size_t &pc, uint32_t &out)
{
    if (pc + 4 > buf.size())
    {
        return false;
    }
    out = 0;
    for (int i = 0; i < 4; ++i)
    {
        out |= (static_cast<uint32_t>(buf[pc + i]) << (i * 8));
    }
    pc += 4;
    return true;
}

bool readU64(std::span<const uint8_t> buf, size_t &pc, uint64_t &out)
{
    if (pc + 8 > buf.size())
    {
        return false;
    }
    out = 0;
    for (int i = 0; i < 8; ++i)
    {
        out |= (static_cast<uint64_t>(buf[pc + i]) << (i * 8));
    }
    pc += 8;
    return true;
}

void applyRollingKeystream(std::span<uint8_t> data, uint64_t seed)
{
    DeterministicRng rng(seed);
    for (uint8_t &b : data)
    {
        b ^= static_cast<uint8_t>(rng.nextU64() & 0xFFU);
    }
}

uint64_t maskForBits(uint64_t val, uint16_t bits) noexcept
{
    if (bits >= 64)
    {
        return val;
    }
    if (bits == 0)
    {
        return 0;
    }
    return val & ((1ULL << bits) - 1ULL);
}

int64_t signExtend(uint64_t val, uint16_t bits) noexcept
{
    if (bits == 0 || bits >= 64)
    {
        return static_cast<int64_t>(val);
    }
    const uint64_t signBit = 1ULL << (bits - 1);
    val = maskForBits(val, bits);
    if (val & signBit)
    {
        val |= ~((1ULL << bits) - 1ULL);
    }
    return static_cast<int64_t>(val);
}

uint16_t getTypeBitWidth(const MirType *ty) noexcept
{
    if (!ty)
    {
        return 64;
    }
    const size_t bits = ty->getTotalSizeInBits();
    return bits == 0 ? 64 : static_cast<uint16_t>(bits);
}

bool isFloatType(const MirType *ty) noexcept
{
    return ty && ty->getKind() == MirTypeKind::FloatingPoint;
}

struct JumpPatch
{
    size_t patchOffset;
    MirId targetBlockId;
};

struct TryFrame
{
    uint32_t catchPc{ 0 };
    size_t stackDepth{ 0 };
};

std::string formatVmDebugSuffix(const VmBytecodeModule &mod, uint32_t vmPc)
{
    if (const auto m = mod.lookupDebugMapping(vmPc))
    {
        return " [debug: block=" + m->blockName + ", inst#" + std::to_string(m->mirInstIndex) + " (" +
               m->mirOpcodeName + ") at vmPc=" + std::to_string(vmPc) + "]";
    }
    return "";
}

} // namespace

std::optional<VmDebugMapping> VmBytecodeModule::lookupDebugMapping(uint32_t vmPc) const
{
    if (debugMappings.empty())
    {
        return std::nullopt;
    }
    const VmDebugMapping *best = nullptr;
    for (const auto &m : debugMappings)
    {
        if (m.vmPc <= vmPc)
        {
            best = &m;
        }
        else
        {
            break;
        }
    }
    return best ? std::optional<VmDebugMapping>(*best) : std::nullopt;
}

std::optional<VmBytecodeModule> VmBytecodeCompiler::compile(const MirFunction &fn,
                                                              const VmOpcodeTable &table,
                                                              std::string &errorOut)
{
    return compile(fn, table, VmCompileOptions{}, errorOut, nullptr);
}

std::optional<VmBytecodeModule> VmBytecodeCompiler::compile(const MirFunction &fn,
                                                              const VmOpcodeTable &table,
                                                              const VmCompileOptions &options,
                                                              std::string &errorOut,
                                                              const MirBuilderContext *mirCtx)
{
    errorOut.clear();
    if (fn.isDeclaration() || fn.getBlocks().empty())
    {
        errorOut = "VmBytecodeCompiler cannot compile an empty/declaration function";
        return std::nullopt;
    }

    VmBytecodeModule mod;
    mod.functionName = std::string(fn.getName());
    mod.rollingKeySeed = table.getRollingKeySeed();
    mod.hasObfuscatedBytecode =
            options.enableMba || options.enableConstantEncryption || options.enableOpaquePredicates;

    DeterministicRng rng(options.seed ^ table.getRollingKeySeed());

    std::unordered_map<const MirRegister *, uint16_t> regToSlot;
    auto getOrAssignSlot = [&](const MirRegister *reg) -> uint16_t {
        auto it = regToSlot.find(reg);
        if (it != regToSlot.end())
        {
            return it->second;
        }
        const uint16_t slot = static_cast<uint16_t>(regToSlot.size());
        regToSlot.emplace(reg, slot);
        return slot;
    };

    const auto &params = fn.getParameters();
    mod.paramCount = static_cast<uint32_t>(params.size());
    for (const MirRegister *param : params)
    {
        if (param)
        {
            getOrAssignSlot(param);
        }
    }

    // Reserve 4 scratch slots for bytecode-level MBA expansions: we'll place them after all user locals
    // by pre-scanning registers first.
    for (auto blkIt = fn.getBlocks().begin(); blkIt != fn.getBlocks().end(); ++blkIt)
    {
        const MirBlock *blk = *blkIt;
        if (!blk)
        {
            continue;
        }
        for (auto instIt = blk->getInstructions().begin(); instIt != blk->getInstructions().end(); ++instIt)
        {
            const MirInstruction *inst = *instIt;
            if (!inst)
            {
                continue;
            }
            for (size_t i = 0; i < inst->getOperandCount(); ++i)
            {
                if (const auto *op = inst->getConstOperand(i))
                {
                    if (const auto *reg = op->get<MirRegister>())
                    {
                        getOrAssignSlot(reg);
                    }
                    else if (const auto *mem = op->get<MirMemory>())
                    {
                        if (mem->getBase())
                        {
                            getOrAssignSlot(mem->getBase());
                        }
                        if (mem->getIndex())
                        {
                            getOrAssignSlot(mem->getIndex());
                        }
                    }
                }
            }
        }
    }

    const uint16_t scratchA = static_cast<uint16_t>(regToSlot.size());
    const uint16_t scratchB = static_cast<uint16_t>(scratchA + 1);
    mod.localSlotCount = static_cast<uint32_t>(regToSlot.size() + 2);

    std::unordered_map<std::string, uint16_t> symbolToId;
    auto internSymbol = [&](std::string_view name) -> uint16_t {
        std::string key(name);
        auto it = symbolToId.find(key);
        if (it != symbolToId.end())
        {
            return it->second;
        }
        const uint16_t idx = static_cast<uint16_t>(mod.symbolTable.size());
        mod.symbolTable.push_back(key);
        symbolToId.emplace(std::move(key), idx);
        return idx;
    };

    std::vector<uint8_t> raw;
    std::unordered_map<MirId, uint32_t> blockStartPc;
    std::vector<JumpPatch> jumpPatches;

    auto emitPushImm = [&](uint64_t val, uint16_t bits, bool isFlt) {
        if (options.enableConstantEncryption && !isFlt && (bits == 32 || bits == 64) && val != 0)
        {
            const uint64_t maskBits = (bits == 64) ? ~0ULL : 0xFFFFFFFFULL;
            uint64_t k = rng.nextU64() & maskBits;
            if (k == 0)
            {
                k = 0x5A5A5A5AULL & maskBits;
            }
            if (rng.nextRange(2) == 0)
            {
                raw.push_back(table.encode(VmCanonicalOp::PushImm));
                appendU64(raw, (val ^ k) & maskBits);
                raw.push_back(table.encode(VmCanonicalOp::PushImm));
                appendU64(raw, k);
                raw.push_back(table.encode(VmCanonicalOp::Xor));
            }
            else
            {
                raw.push_back(table.encode(VmCanonicalOp::PushImm));
                appendU64(raw, (val - k) & maskBits);
                raw.push_back(table.encode(VmCanonicalOp::PushImm));
                appendU64(raw, k);
                raw.push_back(table.encode(VmCanonicalOp::Add));
            }
            ++mod.encryptedConstants;
            return;
        }
        raw.push_back(table.encode(VmCanonicalOp::PushImm));
        appendU64(raw, val);
    };

    auto emitOpaquePredicate = [&]() {
        if (!options.enableOpaquePredicates)
        {
            return;
        }
        // r * (r + 1) & 1 == 0 is always true for any integer r.
        const uint64_t r = rng.nextU32() | 1ULL;
        raw.push_back(table.encode(VmCanonicalOp::PushImm));
        appendU64(raw, r);
        raw.push_back(table.encode(VmCanonicalOp::Dup));
        raw.push_back(table.encode(VmCanonicalOp::PushImm));
        appendU64(raw, 1ULL);
        raw.push_back(table.encode(VmCanonicalOp::Add));
        raw.push_back(table.encode(VmCanonicalOp::Mul));
        raw.push_back(table.encode(VmCanonicalOp::PushImm));
        appendU64(raw, 1ULL);
        raw.push_back(table.encode(VmCanonicalOp::And));
        raw.push_back(table.encode(VmCanonicalOp::JumpIfZero));
        const size_t patchOff = raw.size();
        appendU32(raw, 0);
        raw.push_back(table.encode(VmCanonicalOp::Trap));
        patchU32(raw, patchOff, static_cast<uint32_t>(raw.size()));
        ++mod.opaquePredicates;
    };

    auto emitHandlerNoise = [&]() {
        if (options.enableHandlerMutation && rng.nextRange(4) == 0)
        {
            raw.push_back(table.encode(VmCanonicalOp::Nop));
        }
    };

    auto emitObfuscatedBinary = [&](VmCanonicalOp op) {
        if (options.enableMba &&
            (op == VmCanonicalOp::Add || op == VmCanonicalOp::Sub || op == VmCanonicalOp::Xor ||
             op == VmCanonicalOp::And || op == VmCanonicalOp::Or))
        {
            // Stack has [..., a, b] -> pop into scratchB, scratchA
            raw.push_back(table.encode(VmCanonicalOp::StoreLocal));
            appendU16(raw, scratchB);
            raw.push_back(table.encode(VmCanonicalOp::StoreLocal));
            appendU16(raw, scratchA);

            auto loadA = [&]() {
                raw.push_back(table.encode(VmCanonicalOp::LoadLocal));
                appendU16(raw, scratchA);
            };
            auto loadB = [&]() {
                raw.push_back(table.encode(VmCanonicalOp::LoadLocal));
                appendU16(raw, scratchB);
            };

            if (op == VmCanonicalOp::Add)
            {
                // (a ^ b) + ((a & b) << 1)
                loadA();
                loadB();
                raw.push_back(table.encode(VmCanonicalOp::Xor));
                loadA();
                loadB();
                raw.push_back(table.encode(VmCanonicalOp::And));
                raw.push_back(table.encode(VmCanonicalOp::PushImm));
                appendU64(raw, 1ULL);
                raw.push_back(table.encode(VmCanonicalOp::Shl));
                raw.push_back(table.encode(VmCanonicalOp::Add));
            }
            else if (op == VmCanonicalOp::Sub)
            {
                // (a ^ b) - (((~a) & b) << 1)
                loadA();
                loadB();
                raw.push_back(table.encode(VmCanonicalOp::Xor));
                loadA();
                raw.push_back(table.encode(VmCanonicalOp::Not));
                loadB();
                raw.push_back(table.encode(VmCanonicalOp::And));
                raw.push_back(table.encode(VmCanonicalOp::PushImm));
                appendU64(raw, 1ULL);
                raw.push_back(table.encode(VmCanonicalOp::Shl));
                raw.push_back(table.encode(VmCanonicalOp::Sub));
            }
            else if (op == VmCanonicalOp::Xor)
            {
                // (a | b) - (a & b)
                loadA();
                loadB();
                raw.push_back(table.encode(VmCanonicalOp::Or));
                loadA();
                loadB();
                raw.push_back(table.encode(VmCanonicalOp::And));
                raw.push_back(table.encode(VmCanonicalOp::Sub));
            }
            else if (op == VmCanonicalOp::And)
            {
                // (a + b) - (a | b)
                loadA();
                loadB();
                raw.push_back(table.encode(VmCanonicalOp::Add));
                loadA();
                loadB();
                raw.push_back(table.encode(VmCanonicalOp::Or));
                raw.push_back(table.encode(VmCanonicalOp::Sub));
            }
            else if (op == VmCanonicalOp::Or)
            {
                // (a ^ b) + (a & b)
                loadA();
                loadB();
                raw.push_back(table.encode(VmCanonicalOp::Xor));
                loadA();
                loadB();
                raw.push_back(table.encode(VmCanonicalOp::And));
                raw.push_back(table.encode(VmCanonicalOp::Add));
            }

            ++mod.mbaExpansions;
            return;
        }
        raw.push_back(table.encode(op));
    };

    auto emitValue = [&](const MirOperand *op) -> bool {
        if (!op)
        {
            return false;
        }
        if (const auto *reg = op->get<MirRegister>())
        {
            raw.push_back(table.encode(VmCanonicalOp::LoadLocal));
            appendU16(raw, getOrAssignSlot(reg));
            return true;
        }
        if (const auto *imm = op->get<MirInteger>())
        {
            emitPushImm(imm->getValue().getU64(), getTypeBitWidth(imm->getMirType()), false);
            return true;
        }
        if (const auto *flt = op->get<MirFloat>())
        {
            emitPushImm(flt->getValue().bitcastToFlexInt().getU64(), getTypeBitWidth(flt->getMirType()), true);
            return true;
        }
        if (const auto *mem = op->get<MirMemory>())
        {
            if (mem->getBase())
            {
                raw.push_back(table.encode(VmCanonicalOp::LoadLocal));
                appendU16(raw, getOrAssignSlot(mem->getBase()));
            }
            else
            {
                emitPushImm(0, 64, false);
            }
            if (mem->getIndex())
            {
                raw.push_back(table.encode(VmCanonicalOp::LoadLocal));
                appendU16(raw, getOrAssignSlot(mem->getIndex()));
                emitPushImm(static_cast<uint64_t>(mem->getScale()), 64, false);
                raw.push_back(table.encode(VmCanonicalOp::Mul));
                raw.push_back(table.encode(VmCanonicalOp::Add));
            }
            if (mem->getDisplacement())
            {
                emitPushImm(mem->getDisplacement()->getValue().getU64(), 64, false);
                raw.push_back(table.encode(VmCanonicalOp::Add));
            }
            return true;
        }
        if (const auto *ref = op->get<MirReference>())
        {
            emitPushImm(static_cast<uint64_t>(ref->getRefId()), 64, false);
            return true;
        }
        return false;
    };

    auto emitStoreReg = [&](const MirRegister *dst) {
        raw.push_back(table.encode(VmCanonicalOp::StoreLocal));
        appendU16(raw, getOrAssignSlot(dst));
    };

    for (auto blkIt = fn.getBlocks().begin(); blkIt != fn.getBlocks().end(); ++blkIt)
    {
        const MirBlock *blk = *blkIt;
        if (!blk)
        {
            continue;
        }
        blockStartPc[blk->getId()] = static_cast<uint32_t>(raw.size());
        emitOpaquePredicate();

        uint32_t mirInstIdx = 0;
        for (auto instIt = blk->getInstructions().begin(); instIt != blk->getInstructions().end(); ++instIt, ++mirInstIdx)
        {
            const MirInstruction *inst = *instIt;
            if (!inst)
            {
                continue;
            }
            if (options.enableDebugInfo)
            {
                mod.debugMappings.push_back({ static_cast<uint32_t>(raw.size()),
                                              static_cast<uint32_t>(blk->getId()),
                                              std::string(blk->getName()),
                                              mirInstIdx,
                                              inst->getOpCodeName() });
            }
            emitHandlerNoise();
            const auto op = inst->getOpCode();

            switch (op)
            {
            case MirInstructionOpCode::NOP:
                raw.push_back(table.encode(VmCanonicalOp::Nop));
                break;

            case MirInstructionOpCode::HALT:
                raw.push_back(table.encode(VmCanonicalOp::Halt));
                break;

            case MirInstructionOpCode::RET:
                if (inst->getOperandCount() >= 1)
                {
                    if (!emitValue(inst->getConstOperand(0)))
                    {
                        errorOut = "Unsupported RET operand";
                        return std::nullopt;
                    }
                }
                else
                {
                    emitPushImm(0, 64, false);
                }
                raw.push_back(table.encode(VmCanonicalOp::Ret));
                break;

            case MirInstructionOpCode::MOV:
            case MirInstructionOpCode::MOV_ADDR:
            {
                if (inst->getOperandCount() < 2)
                {
                    errorOut = "Invalid MOV/MOV_ADDR operand count";
                    return std::nullopt;
                }
                const auto *dst = inst->getConstOperand(0)->get<MirRegister>();
                if (!dst || !emitValue(inst->getConstOperand(1)))
                {
                    errorOut = "Unsupported MOV/MOV_ADDR operands";
                    return std::nullopt;
                }
                emitStoreReg(dst);
                break;
            }

            case MirInstructionOpCode::PHI:
            {
                if (inst->getOperandCount() < 1)
                {
                    errorOut = "Invalid PHI operand count";
                    return std::nullopt;
                }
                const auto *dst = inst->getConstOperand(0)->get<MirRegister>();
                if (!dst)
                {
                    errorOut = "PHI destination must be a register";
                    return std::nullopt;
                }
                const auto &preds = blk->getPredecessors();
                const uint16_t incomingCount = static_cast<uint16_t>(inst->getOperandCount() - 1);
                raw.push_back(table.encode(VmCanonicalOp::PhiSelect));
                appendU16(raw, incomingCount);
                for (uint16_t i = 0; i < incomingCount; ++i)
                {
                    const MirId predId = (i < preds.size() && preds[i]) ? preds[i]->getId() : static_cast<MirId>(i);
                    const auto *inReg = inst->getConstOperand(i + 1) ? inst->getConstOperand(i + 1)->get<MirRegister>() : nullptr;
                    const uint16_t srcSlot = inReg ? getOrAssignSlot(inReg) : 0;
                    appendU32(raw, static_cast<uint32_t>(predId));
                    appendU16(raw, srcSlot);
                }
                emitStoreReg(dst);
                break;
            }

            case MirInstructionOpCode::SELECT:
            {
                if (inst->getOperandCount() != 4)
                {
                    errorOut = "Invalid SELECT operand count";
                    return std::nullopt;
                }
                const auto *dst = inst->getConstOperand(0)->get<MirRegister>();
                if (!dst || !emitValue(inst->getConstOperand(1)) || !emitValue(inst->getConstOperand(2)) ||
                    !emitValue(inst->getConstOperand(3)))
                {
                    errorOut = "Unsupported SELECT operands";
                    return std::nullopt;
                }
                raw.push_back(table.encode(VmCanonicalOp::Select));
                emitStoreReg(dst);
                break;
            }

            case MirInstructionOpCode::ALLOC:
            {
                if (inst->getOperandCount() < 1)
                {
                    errorOut = "Invalid ALLOC operand count";
                    return std::nullopt;
                }
                const auto *dst = inst->getConstOperand(0)->get<MirRegister>();
                if (!dst)
                {
                    errorOut = "ALLOC destination must be a register";
                    return std::nullopt;
                }
                const uint32_t allocBytes = 64;
                raw.push_back(table.encode(VmCanonicalOp::Alloc));
                appendU32(raw, allocBytes);
                emitStoreReg(dst);
                break;
            }

            case MirInstructionOpCode::DALLOC:
            {
                if (inst->getOperandCount() < 2)
                {
                    errorOut = "Invalid DALLOC operand count";
                    return std::nullopt;
                }
                const auto *dst = inst->getConstOperand(0)->get<MirRegister>();
                if (!dst || !emitValue(inst->getConstOperand(1)))
                {
                    errorOut = "Unsupported DALLOC operands";
                    return std::nullopt;
                }
                raw.push_back(table.encode(VmCanonicalOp::Dalloc));
                emitStoreReg(dst);
                break;
            }

            case MirInstructionOpCode::LOAD:
            case MirInstructionOpCode::VLOAD:
            {
                if (inst->getOperandCount() != 2)
                {
                    errorOut = "Invalid LOAD operand count";
                    return std::nullopt;
                }
                const auto *dst = inst->getConstOperand(0)->get<MirRegister>();
                if (!dst || !emitValue(inst->getConstOperand(1)))
                {
                    errorOut = "Unsupported LOAD operands";
                    return std::nullopt;
                }
                const uint16_t bits = getTypeBitWidth(dst->getMirType());
                raw.push_back(table.encode(op == MirInstructionOpCode::VLOAD ? VmCanonicalOp::Vload : VmCanonicalOp::Load));
                appendU16(raw, bits);
                emitStoreReg(dst);
                break;
            }

            case MirInstructionOpCode::STORE:
            case MirInstructionOpCode::VSTORE:
            {
                if (inst->getOperandCount() != 2)
                {
                    errorOut = "Invalid STORE operand count";
                    return std::nullopt;
                }
                if (!emitValue(inst->getConstOperand(0)) || !emitValue(inst->getConstOperand(1)))
                {
                    errorOut = "Unsupported STORE operands";
                    return std::nullopt;
                }
                const uint16_t bits = getTypeBitWidth(inst->getConstOperand(1)->getMirType());
                raw.push_back(table.encode(op == MirInstructionOpCode::VSTORE ? VmCanonicalOp::Vstore : VmCanonicalOp::Store));
                appendU16(raw, bits);
                break;
            }

            case MirInstructionOpCode::PUSH:
                if (inst->getOperandCount() != 1 || !emitValue(inst->getConstOperand(0)))
                {
                    errorOut = "Unsupported PUSH operand";
                    return std::nullopt;
                }
                raw.push_back(table.encode(VmCanonicalOp::PushMem));
                break;

            case MirInstructionOpCode::POP:
            {
                const auto *dst = inst->getOperandCount() == 1 ? inst->getConstOperand(0)->get<MirRegister>() : nullptr;
                if (!dst)
                {
                    errorOut = "Unsupported POP operand";
                    return std::nullopt;
                }
                raw.push_back(table.encode(VmCanonicalOp::PopMem));
                emitStoreReg(dst);
                break;
            }

            case MirInstructionOpCode::JMP:
            {
                if (inst->getOperandCount() != 1)
                {
                    errorOut = "Invalid JMP operand count";
                    return std::nullopt;
                }
                const auto *ref = inst->getConstOperand(0)->get<MirReference>();
                if (!ref || !ref->isBlock())
                {
                    errorOut = "JMP target must be a block reference";
                    return std::nullopt;
                }
                raw.push_back(table.encode(VmCanonicalOp::SetPrevBlock));
                appendU32(raw, static_cast<uint32_t>(blk->getId()));
                raw.push_back(table.encode(VmCanonicalOp::Jump));
                jumpPatches.push_back({ raw.size(), static_cast<MirId>(ref->getRefId()) });
                appendU32(raw, 0);
                break;
            }

            case MirInstructionOpCode::BR_COND:
            {
                if (inst->getOperandCount() != 3)
                {
                    errorOut = "Invalid BR_COND operand count";
                    return std::nullopt;
                }
                const auto *trueRef = inst->getConstOperand(1)->get<MirReference>();
                const auto *falseRef = inst->getConstOperand(2)->get<MirReference>();
                if (!trueRef || !falseRef || !emitValue(inst->getConstOperand(0)))
                {
                    errorOut = "Unsupported BR_COND operands";
                    return std::nullopt;
                }
                raw.push_back(table.encode(VmCanonicalOp::SetPrevBlock));
                appendU32(raw, static_cast<uint32_t>(blk->getId()));
                raw.push_back(table.encode(VmCanonicalOp::JumpIfNonZero));
                jumpPatches.push_back({ raw.size(), static_cast<MirId>(trueRef->getRefId()) });
                appendU32(raw, 0);
                raw.push_back(table.encode(VmCanonicalOp::Jump));
                jumpPatches.push_back({ raw.size(), static_cast<MirId>(falseRef->getRefId()) });
                appendU32(raw, 0);
                break;
            }

            case MirInstructionOpCode::CALL:
            {
                if (inst->getOperandCount() < 2)
                {
                    errorOut = "Invalid CALL operand count";
                    return std::nullopt;
                }
                const auto *dst = inst->getConstOperand(0)->get<MirRegister>();
                std::string targetName = "__unknown";
                if (const auto *sym = inst->getConstOperand(1)->get<MirRuntimeSymbol>())
                {
                    targetName = std::string(sym->getSymbolName());
                }
                else if (const auto *ref = inst->getConstOperand(1)->get<MirReference>())
                {
                    if (mirCtx && ref->isFunction())
                    {
                        if (const MirFunction *callee = mirCtx->getFuncById(static_cast<MirId>(ref->getRefId())))
                        {
                            targetName = std::string(callee->getName());
                        }
                    }
                }
                const uint16_t argCount = static_cast<uint16_t>(inst->getOperandCount() - 2);
                for (uint16_t i = 0; i < argCount; ++i)
                {
                    if (!emitValue(inst->getConstOperand(2 + i)))
                    {
                        errorOut = "Unsupported CALL argument";
                        return std::nullopt;
                    }
                }
                raw.push_back(table.encode(VmCanonicalOp::CallNative));
                appendU16(raw, internSymbol(targetName));
                appendU16(raw, argCount);
                if (dst)
                {
                    emitStoreReg(dst);
                }
                else
                {
                    raw.push_back(table.encode(VmCanonicalOp::Pop));
                }
                break;
            }

            case MirInstructionOpCode::TRY:
            {
                if (inst->getOperandCount() != 2)
                {
                    errorOut = "Invalid TRY operand count";
                    return std::nullopt;
                }
                const auto *bodyRef = inst->getConstOperand(0)->get<MirReference>();
                const auto *catchRef = inst->getConstOperand(1)->get<MirReference>();
                if (!bodyRef || !catchRef)
                {
                    errorOut = "TRY operands must be block references";
                    return std::nullopt;
                }
                raw.push_back(table.encode(VmCanonicalOp::SetPrevBlock));
                appendU32(raw, static_cast<uint32_t>(blk->getId()));
                raw.push_back(table.encode(VmCanonicalOp::TryEnter));
                jumpPatches.push_back({ raw.size(), static_cast<MirId>(catchRef->getRefId()) });
                appendU32(raw, 0);
                raw.push_back(table.encode(VmCanonicalOp::Jump));
                jumpPatches.push_back({ raw.size(), static_cast<MirId>(bodyRef->getRefId()) });
                appendU32(raw, 0);
                break;
            }

            case MirInstructionOpCode::CATCH:
            {
                const auto *dst = inst->getOperandCount() >= 1 ? inst->getConstOperand(0)->get<MirRegister>() : nullptr;
                const uint16_t filterCount =
                        inst->getOperandCount() > 1 ? static_cast<uint16_t>(inst->getOperandCount() - 1) : 0;
                raw.push_back(table.encode(VmCanonicalOp::CatchLand));
                appendU16(raw, filterCount);
                for (uint16_t fi = 0; fi < filterCount; ++fi)
                {
                    uint64_t rttiId = 0;
                    if (const auto *fOp = inst->getConstOperand(1 + fi))
                    {
                        if (const auto *imm = fOp->get<MirInteger>())
                        {
                            rttiId = imm->getValue().getU64();
                        }
                        else if (const auto *ref = fOp->get<MirReference>())
                        {
                            rttiId = static_cast<uint64_t>(ref->getRefId());
                        }
                    }
                    appendU64(raw, rttiId);
                }
                if (dst)
                {
                    emitStoreReg(dst);
                }
                else
                {
                    raw.push_back(table.encode(VmCanonicalOp::Pop));
                }
                break;
            }

            case MirInstructionOpCode::THROW:
            {
                if (inst->getOperandCount() < 1 || !emitValue(inst->getConstOperand(0)))
                {
                    errorOut = "Unsupported THROW operand";
                    return std::nullopt;
                }
                uint64_t rttiId = 0;
                if (inst->getOperandCount() >= 2)
                {
                    if (const auto *rOp = inst->getConstOperand(1))
                    {
                        if (const auto *imm = rOp->get<MirInteger>())
                        {
                            rttiId = imm->getValue().getU64();
                        }
                        else if (const auto *ref = rOp->get<MirReference>())
                        {
                            rttiId = static_cast<uint64_t>(ref->getRefId());
                        }
                    }
                }
                raw.push_back(table.encode(VmCanonicalOp::ThrowExc));
                appendU64(raw, rttiId);
                break;
            }

            case MirInstructionOpCode::SYSCALL:
                if (inst->getOperandCount() < 1 || !emitValue(inst->getConstOperand(0)))
                {
                    errorOut = "Unsupported SYSCALL operand";
                    return std::nullopt;
                }
                raw.push_back(table.encode(VmCanonicalOp::Syscall));
                break;

            case MirInstructionOpCode::NOT:
            case MirInstructionOpCode::VNEG:
            case MirInstructionOpCode::VNOT:
            case MirInstructionOpCode::VBROADCAST:
            case MirInstructionOpCode::TRUNC:
            case MirInstructionOpCode::ZEXT:
            case MirInstructionOpCode::SEXT:
            case MirInstructionOpCode::FPEXT:
            case MirInstructionOpCode::FPTRUNC:
            case MirInstructionOpCode::SITOFP:
            case MirInstructionOpCode::FPTOSI:
            case MirInstructionOpCode::BITCAST:
            {
                if (inst->getOperandCount() != 2)
                {
                    errorOut = "Invalid unary/cast operand count";
                    return std::nullopt;
                }
                const auto *dst = inst->getConstOperand(0)->get<MirRegister>();
                const auto *src = inst->getConstOperand(1);
                if (!dst || !emitValue(src))
                {
                    errorOut = "Unsupported unary/cast operands";
                    return std::nullopt;
                }
                VmCanonicalOp vmOp = VmCanonicalOp::Not;
                if (op == MirInstructionOpCode::VNEG) vmOp = VmCanonicalOp::Vneg;
                else if (op == MirInstructionOpCode::VNOT) vmOp = VmCanonicalOp::Vnot;
                else if (op == MirInstructionOpCode::VBROADCAST) vmOp = VmCanonicalOp::Vbroadcast;
                else if (op == MirInstructionOpCode::TRUNC) vmOp = VmCanonicalOp::Trunc;
                else if (op == MirInstructionOpCode::ZEXT) vmOp = VmCanonicalOp::Zext;
                else if (op == MirInstructionOpCode::SEXT) vmOp = VmCanonicalOp::Sext;
                else if (op == MirInstructionOpCode::FPEXT) vmOp = VmCanonicalOp::FpExt;
                else if (op == MirInstructionOpCode::FPTRUNC) vmOp = VmCanonicalOp::FpTrunc;
                else if (op == MirInstructionOpCode::SITOFP) vmOp = VmCanonicalOp::SiToFp;
                else if (op == MirInstructionOpCode::FPTOSI) vmOp = VmCanonicalOp::FpToSi;
                else if (op == MirInstructionOpCode::BITCAST) vmOp = VmCanonicalOp::Bitcast;

                raw.push_back(table.encode(vmOp));
                if (vmOp == VmCanonicalOp::Trunc || vmOp == VmCanonicalOp::Zext || vmOp == VmCanonicalOp::Sext ||
                    vmOp == VmCanonicalOp::FpExt || vmOp == VmCanonicalOp::FpTrunc || vmOp == VmCanonicalOp::SiToFp ||
                    vmOp == VmCanonicalOp::FpToSi || vmOp == VmCanonicalOp::Bitcast)
                {
                    appendU16(raw, getTypeBitWidth(src->getMirType()));
                    appendU16(raw, getTypeBitWidth(dst->getMirType()));
                    appendU8(raw, isFloatType(dst->getMirType()) ? 1 : 0);
                }
                emitStoreReg(dst);
                break;
            }

            default:
            {
                if (inst->getOperandCount() == 3)
                {
                    std::optional<VmCanonicalOp> vmOp;
                    switch (op)
                    {
                    case MirInstructionOpCode::ADD: vmOp = VmCanonicalOp::Add; break;
                    case MirInstructionOpCode::SUB: vmOp = VmCanonicalOp::Sub; break;
                    case MirInstructionOpCode::MUL: vmOp = VmCanonicalOp::Mul; break;
                    case MirInstructionOpCode::IMUL: vmOp = VmCanonicalOp::Imul; break;
                    case MirInstructionOpCode::DIV:
                    case MirInstructionOpCode::UDIV: vmOp = VmCanonicalOp::Div; break;
                    case MirInstructionOpCode::IDIV:
                    case MirInstructionOpCode::SDIV: vmOp = VmCanonicalOp::Idiv; break;
                    case MirInstructionOpCode::REM:
                        vmOp = inst->isSigned() ? VmCanonicalOp::Irem : VmCanonicalOp::Rem;
                        break;
                    case MirInstructionOpCode::UMULH: vmOp = VmCanonicalOp::Umulh; break;
                    case MirInstructionOpCode::SMULH: vmOp = VmCanonicalOp::Smulh; break;
                    case MirInstructionOpCode::FADD: vmOp = VmCanonicalOp::Fadd; break;
                    case MirInstructionOpCode::FSUB: vmOp = VmCanonicalOp::Fsub; break;
                    case MirInstructionOpCode::FMUL: vmOp = VmCanonicalOp::Fmul; break;
                    case MirInstructionOpCode::FDIV: vmOp = VmCanonicalOp::Fdiv; break;
                    case MirInstructionOpCode::AND: vmOp = VmCanonicalOp::And; break;
                    case MirInstructionOpCode::OR: vmOp = VmCanonicalOp::Or; break;
                    case MirInstructionOpCode::XOR: vmOp = VmCanonicalOp::Xor; break;
                    case MirInstructionOpCode::SHL: vmOp = VmCanonicalOp::Shl; break;
                    case MirInstructionOpCode::SHR: vmOp = VmCanonicalOp::Shr; break;
                    case MirInstructionOpCode::SAR: vmOp = VmCanonicalOp::Sar; break;
                    case MirInstructionOpCode::CMP_EQ: vmOp = VmCanonicalOp::CmpEq; break;
                    case MirInstructionOpCode::CMP_NE: vmOp = VmCanonicalOp::CmpNe; break;
                    case MirInstructionOpCode::CMP_SLT: vmOp = VmCanonicalOp::CmpSlt; break;
                    case MirInstructionOpCode::CMP_SLE: vmOp = VmCanonicalOp::CmpSle; break;
                    case MirInstructionOpCode::CMP_SGT: vmOp = VmCanonicalOp::CmpSgt; break;
                    case MirInstructionOpCode::CMP_SGE: vmOp = VmCanonicalOp::CmpSge; break;
                    case MirInstructionOpCode::CMP_ULT: vmOp = VmCanonicalOp::CmpUlt; break;
                    case MirInstructionOpCode::CMP_ULE: vmOp = VmCanonicalOp::CmpUle; break;
                    case MirInstructionOpCode::CMP_UGT: vmOp = VmCanonicalOp::CmpUgt; break;
                    case MirInstructionOpCode::CMP_UGE: vmOp = VmCanonicalOp::CmpUge; break;
                    case MirInstructionOpCode::FCMP: vmOp = VmCanonicalOp::Fcmp; break;
                    case MirInstructionOpCode::VADD: vmOp = VmCanonicalOp::Vadd; break;
                    case MirInstructionOpCode::VSUB: vmOp = VmCanonicalOp::Vsub; break;
                    case MirInstructionOpCode::VMUL: vmOp = VmCanonicalOp::Vmul; break;
                    case MirInstructionOpCode::VDIV: vmOp = VmCanonicalOp::Vdiv; break;
                    case MirInstructionOpCode::VAND: vmOp = VmCanonicalOp::Vand; break;
                    case MirInstructionOpCode::VOR: vmOp = VmCanonicalOp::Vor; break;
                    case MirInstructionOpCode::VXOR: vmOp = VmCanonicalOp::Vxor; break;
                    case MirInstructionOpCode::VANDN: vmOp = VmCanonicalOp::Vandn; break;
                    case MirInstructionOpCode::VMIN: vmOp = VmCanonicalOp::Vmin; break;
                    case MirInstructionOpCode::VMAX: vmOp = VmCanonicalOp::Vmax; break;
                    case MirInstructionOpCode::VHADD: vmOp = VmCanonicalOp::Vhadd; break;
                    case MirInstructionOpCode::VHSUB: vmOp = VmCanonicalOp::Vhsub; break;
                    case MirInstructionOpCode::VEXTRACT: vmOp = VmCanonicalOp::Vextract; break;
                    default: break;
                    }
                    if (vmOp)
                    {
                        const auto *dst = inst->getConstOperand(0)->get<MirRegister>();
                        if (!dst || !emitValue(inst->getConstOperand(1)) || !emitValue(inst->getConstOperand(2)))
                        {
                            errorOut = "Unsupported binary operands in VmBytecodeCompiler";
                            return std::nullopt;
                        }
                        emitObfuscatedBinary(*vmOp);
                        if (*vmOp == VmCanonicalOp::Fadd || *vmOp == VmCanonicalOp::Fsub ||
                            *vmOp == VmCanonicalOp::Fmul || *vmOp == VmCanonicalOp::Fdiv ||
                            *vmOp == VmCanonicalOp::Fcmp)
                        {
                            appendU16(raw, getTypeBitWidth(inst->getConstOperand(1)->getMirType()));
                        }
                        emitStoreReg(dst);
                        break;
                    }
                }
                if (op == MirInstructionOpCode::VINSERT && inst->getOperandCount() == 4)
                {
                    const auto *dst = inst->getConstOperand(0)->get<MirRegister>();
                    if (!dst || !emitValue(inst->getConstOperand(1)) || !emitValue(inst->getConstOperand(2)) ||
                        !emitValue(inst->getConstOperand(3)))
                    {
                        errorOut = "Unsupported VINSERT operands";
                        return std::nullopt;
                    }
                    raw.push_back(table.encode(VmCanonicalOp::Vinsert));
                    emitStoreReg(dst);
                    break;
                }
                errorOut = std::string("Unsupported MIR opcode in VmBytecodeCompiler: ") + inst->getOpCodeName();
                return std::nullopt;
            }
            }
        }
    }

    for (const auto &jp : jumpPatches)
    {
        auto it = blockStartPc.find(jp.targetBlockId);
        if (it == blockStartPc.end())
        {
            errorOut = "Unresolved branch target block ID";
            return std::nullopt;
        }
        patchU32(raw, jp.patchOffset, it->second);
    }

    mod.encryptedBytecode = std::move(raw);
    applyRollingKeystream(mod.encryptedBytecode, mod.rollingKeySeed);
    mod.bytecodeCrc32c = IntegrityEngine::computeCrc32c(mod.encryptedBytecode);
    return mod;
}

bool VmInterpreter::execute(const VmBytecodeModule &mod,
                            const VmOpcodeTable &table,
                            std::span<const uint64_t> args,
                            uint64_t &resultOut,
                            std::string &errorOut)
{
    std::vector<VmValue> vmArgs;
    vmArgs.reserve(args.size());
    for (uint64_t v : args)
    {
        vmArgs.push_back(VmValue::fromU64(v));
    }
    VmValue vmRes;
    if (!execute(mod, table, vmArgs, vmRes, errorOut, VmExecutionEnv{}))
    {
        return false;
    }
    resultOut = vmRes.asU64();
    return true;
}

bool VmInterpreter::execute(const VmBytecodeModule &mod,
                            const VmOpcodeTable &table,
                            std::span<const VmValue> args,
                            VmValue &resultOut,
                            std::string &errorOut,
                            const VmExecutionEnv &env)
{
    errorOut.clear();
    resultOut = VmValue{};

    if (IntegrityEngine::computeCrc32c(mod.encryptedBytecode) != mod.bytecodeCrc32c)
    {
        errorOut = "Bytecode integrity check failed";
        return false;
    }
    if (args.size() < mod.paramCount)
    {
        errorOut = "Insufficient arguments for VM function";
        return false;
    }

    std::vector<uint8_t> code = mod.encryptedBytecode;
    applyRollingKeystream(code, mod.rollingKeySeed);

    std::vector<VmValue> locals(mod.localSlotCount);
    for (uint32_t i = 0; i < mod.paramCount; ++i)
    {
        locals[i] = args[i];
    }

    std::vector<VmValue> stack;
    std::vector<VmValue> hwStack;
    std::vector<std::vector<uint8_t>> heapBuffers(1); // index 0 reserved for null
    std::vector<TryFrame> tryCatchStack;
    VmExceptionPayload pendingException;
    uint32_t prevBlockId = 0;
    size_t pc = 0;

    while (pc < code.size())
    {
        const auto opOpt = table.decode(code[pc++]);
        if (!opOpt)
        {
            errorOut = "Invalid VM opcode";
            return false;
        }

        switch (*opOpt)
        {
        case VmCanonicalOp::Nop:
            break;

        case VmCanonicalOp::Halt:
        case VmCanonicalOp::Trap:
            errorOut = "VM executed Trap/Halt";
            return false;

        case VmCanonicalOp::PushImm:
        {
            uint64_t imm = 0;
            if (!readU64(code, pc, imm))
            {
                errorOut = "Truncated PushImm";
                return false;
            }
            stack.push_back(VmValue::fromU64(imm));
            break;
        }

        case VmCanonicalOp::LoadLocal:
        {
            uint16_t slot = 0;
            if (!readU16(code, pc, slot) || slot >= locals.size())
            {
                errorOut = "Invalid LoadLocal slot";
                return false;
            }
            stack.push_back(locals[slot]);
            break;
        }

        case VmCanonicalOp::StoreLocal:
        {
            uint16_t slot = 0;
            if (!readU16(code, pc, slot) || slot >= locals.size() || stack.empty())
            {
                errorOut = "Invalid StoreLocal";
                return false;
            }
            locals[slot] = stack.back();
            stack.pop_back();
            break;
        }

        case VmCanonicalOp::Dup:
            if (stack.empty())
            {
                errorOut = "Stack underflow on Dup";
                return false;
            }
            stack.push_back(stack.back());
            break;

        case VmCanonicalOp::Pop:
            if (stack.empty())
            {
                errorOut = "Stack underflow on Pop";
                return false;
            }
            stack.pop_back();
            break;

        case VmCanonicalOp::SetPrevBlock:
            if (!readU32(code, pc, prevBlockId))
            {
                errorOut = "Truncated SetPrevBlock";
                return false;
            }
            break;

        case VmCanonicalOp::PhiSelect:
        {
            uint16_t count = 0;
            if (!readU16(code, pc, count))
            {
                errorOut = "Truncated PhiSelect";
                return false;
            }
            VmValue chosen;
            bool found = false;
            for (uint16_t i = 0; i < count; ++i)
            {
                uint32_t predId = 0;
                uint16_t srcSlot = 0;
                if (!readU32(code, pc, predId) || !readU16(code, pc, srcSlot))
                {
                    errorOut = "Truncated PhiSelect entry";
                    return false;
                }
                if (!found && predId == prevBlockId && srcSlot < locals.size())
                {
                    chosen = locals[srcSlot];
                    found = true;
                }
            }
            stack.push_back(chosen);
            break;
        }

        case VmCanonicalOp::Select:
        {
            if (stack.size() < 3)
            {
                errorOut = "Stack underflow on Select";
                return false;
            }
            VmValue fVal = stack.back(); stack.pop_back();
            VmValue tVal = stack.back(); stack.pop_back();
            VmValue cond = stack.back(); stack.pop_back();
            stack.push_back(cond.asU64() != 0 ? tVal : fVal);
            break;
        }

        case VmCanonicalOp::Alloc:
        {
            uint32_t bytes = 0;
            if (!readU32(code, pc, bytes))
            {
                errorOut = "Truncated Alloc";
                return false;
            }
            const uint32_t idx = static_cast<uint32_t>(heapBuffers.size());
            heapBuffers.emplace_back(bytes, 0);
            stack.push_back(VmValue::fromU64(static_cast<uint64_t>(idx) << 32));
            break;
        }

        case VmCanonicalOp::Dalloc:
            if (stack.empty())
            {
                errorOut = "Stack underflow on Dalloc";
                return false;
            }
            stack.pop_back();
            stack.push_back(VmValue::fromU64(0));
            break;

        case VmCanonicalOp::Load:
        case VmCanonicalOp::Vload:
        {
            uint16_t bits = 0;
            if (!readU16(code, pc, bits) || stack.empty())
            {
                errorOut = "Invalid Load";
                return false;
            }
            const uint64_t addr = stack.back().asU64();
            stack.pop_back();
            const uint32_t bufIdx = static_cast<uint32_t>(addr >> 32);
            const uint32_t off = static_cast<uint32_t>(addr & 0xFFFFFFFFULL);
            const size_t nbytes = std::max<size_t>(1, bits / 8);
            if (bufIdx == 0 || bufIdx >= heapBuffers.size() || off + nbytes > heapBuffers[bufIdx].size())
            {
                errorOut = "VM memory read out of bounds";
                return false;
            }
            VmValue val;
            val.bitWidth = bits;
            std::memcpy(val.lanes.data(), heapBuffers[bufIdx].data() + off, std::min<size_t>(nbytes, 32));
            stack.push_back(val);
            break;
        }

        case VmCanonicalOp::Store:
        case VmCanonicalOp::Vstore:
        {
            uint16_t bits = 0;
            if (!readU16(code, pc, bits) || stack.size() < 2)
            {
                errorOut = "Invalid Store";
                return false;
            }
            const VmValue val = stack.back(); stack.pop_back();
            const uint64_t addr = stack.back().asU64(); stack.pop_back();
            const uint32_t bufIdx = static_cast<uint32_t>(addr >> 32);
            const uint32_t off = static_cast<uint32_t>(addr & 0xFFFFFFFFULL);
            const size_t nbytes = std::max<size_t>(1, bits / 8);
            if (bufIdx == 0 || bufIdx >= heapBuffers.size() || off + nbytes > heapBuffers[bufIdx].size())
            {
                errorOut = "VM memory write out of bounds";
                return false;
            }
            std::memcpy(heapBuffers[bufIdx].data() + off, val.lanes.data(), std::min<size_t>(nbytes, 32));
            break;
        }

        case VmCanonicalOp::PushMem:
            if (stack.empty())
            {
                errorOut = "Stack underflow on PushMem";
                return false;
            }
            hwStack.push_back(stack.back());
            stack.pop_back();
            break;

        case VmCanonicalOp::PopMem:
            if (hwStack.empty())
            {
                errorOut = "Hardware stack underflow on PopMem";
                return false;
            }
            stack.push_back(hwStack.back());
            hwStack.pop_back();
            break;

        case VmCanonicalOp::Jump:
        {
            uint32_t target = 0;
            if (!readU32(code, pc, target) || target > code.size())
            {
                errorOut = "Invalid Jump target";
                return false;
            }
            pc = target;
            break;
        }

        case VmCanonicalOp::JumpIfZero:
        case VmCanonicalOp::JumpIfNonZero:
        {
            uint32_t target = 0;
            if (!readU32(code, pc, target) || stack.empty())
            {
                errorOut = "Invalid conditional jump";
                return false;
            }
            const uint64_t cond = stack.back().asU64();
            stack.pop_back();
            const bool take = (*opOpt == VmCanonicalOp::JumpIfZero) ? (cond == 0) : (cond != 0);
            if (take)
            {
                pc = target;
            }
            break;
        }

        case VmCanonicalOp::CallNative:
        {
            uint16_t symId = 0;
            uint16_t argCount = 0;
            if (!readU16(code, pc, symId) || !readU16(code, pc, argCount) || stack.size() < argCount)
            {
                errorOut = "Invalid CallNative";
                return false;
            }
            std::vector<VmValue> callArgs(argCount);
            for (int i = static_cast<int>(argCount) - 1; i >= 0; --i)
            {
                callArgs[i] = stack.back();
                stack.pop_back();
            }
            VmValue callRes;
            if (symId < mod.symbolTable.size())
            {
                auto it = env.hostFunctions.find(mod.symbolTable[symId]);
                if (it != env.hostFunctions.end())
                {
                    callRes = it->second(callArgs);
                }
            }
            stack.push_back(callRes);
            break;
        }

        case VmCanonicalOp::TryEnter:
        {
            uint32_t catchPc = 0;
            if (!readU32(code, pc, catchPc))
            {
                errorOut = "Truncated TryEnter" + formatVmDebugSuffix(mod, static_cast<uint32_t>(pc));
                return false;
            }
            tryCatchStack.push_back({ catchPc, stack.size() });
            break;
        }

        case VmCanonicalOp::TryLeave:
            if (!tryCatchStack.empty())
            {
                tryCatchStack.pop_back();
            }
            break;

        case VmCanonicalOp::CatchLand:
        {
            uint16_t filterCount = 0;
            if (!readU16(code, pc, filterCount))
            {
                errorOut = "Truncated CatchLand" + formatVmDebugSuffix(mod, static_cast<uint32_t>(pc));
                return false;
            }
            bool matched = (filterCount == 0);
            for (uint16_t fi = 0; fi < filterCount; ++fi)
            {
                uint64_t filterId = 0;
                if (!readU64(code, pc, filterId))
                {
                    errorOut = "Truncated CatchLand filter";
                    return false;
                }
                if (filterId == 0 || filterId == pendingException.rttiTypeId)
                {
                    matched = true;
                }
            }
            if (!matched)
            {
                if (tryCatchStack.empty())
                {
                    if (env.uncaughtExceptionHandler)
                    {
                        env.uncaughtExceptionHandler(pendingException);
                    }
                    errorOut = "Uncaught VM exception (RTTI mismatch)" +
                               formatVmDebugSuffix(mod, pendingException.throwPc);
                    return false;
                }
                const TryFrame frame = tryCatchStack.back();
                tryCatchStack.pop_back();
                stack.resize(frame.stackDepth);
                pc = frame.catchPc;
                break;
            }
            stack.push_back(pendingException.payload);
            break;
        }

        case VmCanonicalOp::ThrowExc:
        {
            const uint32_t throwPc = static_cast<uint32_t>(pc - 1);
            uint64_t rttiId = 0;
            if (!readU64(code, pc, rttiId) || stack.empty())
            {
                errorOut = "Invalid ThrowExc" + formatVmDebugSuffix(mod, throwPc);
                return false;
            }
            pendingException = { stack.back(), rttiId, throwPc };
            stack.pop_back();
            if (tryCatchStack.empty())
            {
                if (env.uncaughtExceptionHandler)
                {
                    env.uncaughtExceptionHandler(pendingException);
                }
                errorOut = "Uncaught VM exception" + formatVmDebugSuffix(mod, throwPc);
                return false;
            }
            const TryFrame frame = tryCatchStack.back();
            tryCatchStack.pop_back();
            stack.resize(frame.stackDepth);
            pc = frame.catchPc;
            break;
        }

        case VmCanonicalOp::Syscall:
            if (stack.empty())
            {
                errorOut = "Stack underflow on Syscall";
                return false;
            }
            if (env.syscallHandler)
            {
                stack.back() = env.syscallHandler(stack.back());
            }
            break;

        case VmCanonicalOp::Not:
            if (stack.empty()) { errorOut = "Stack underflow on Not"; return false; }
            stack.back().lanes[0] = ~stack.back().lanes[0];
            break;

        case VmCanonicalOp::Vneg:
            if (stack.empty()) { errorOut = "Stack underflow on Vneg"; return false; }
            for (auto &lane : stack.back().lanes) { lane = static_cast<uint64_t>(-static_cast<int64_t>(lane)); }
            break;

        case VmCanonicalOp::Vnot:
            if (stack.empty()) { errorOut = "Stack underflow on Vnot"; return false; }
            for (auto &lane : stack.back().lanes) { lane = ~lane; }
            break;

        case VmCanonicalOp::Vbroadcast:
            if (stack.empty()) { errorOut = "Stack underflow on Vbroadcast"; return false; }
            for (size_t i = 1; i < 4; ++i) { stack.back().lanes[i] = stack.back().lanes[0]; }
            stack.back().laneCount = 4;
            break;

        case VmCanonicalOp::Trunc:
        case VmCanonicalOp::Zext:
        case VmCanonicalOp::Sext:
        case VmCanonicalOp::FpExt:
        case VmCanonicalOp::FpTrunc:
        case VmCanonicalOp::SiToFp:
        case VmCanonicalOp::FpToSi:
        case VmCanonicalOp::Bitcast:
        {
            uint16_t srcBits = 0, dstBits = 0;
            uint8_t dstFloat = 0;
            if (!readU16(code, pc, srcBits) || !readU16(code, pc, dstBits) || !readU8(code, pc, dstFloat) || stack.empty())
            {
                errorOut = "Invalid cast instruction";
                return false;
            }
            VmValue v = stack.back();
            if (*opOpt == VmCanonicalOp::Trunc || *opOpt == VmCanonicalOp::Zext)
            {
                v = VmValue::fromU64(maskForBits(v.asU64(), dstBits), dstBits);
            }
            else if (*opOpt == VmCanonicalOp::Sext)
            {
                v = VmValue::fromU64(maskForBits(static_cast<uint64_t>(signExtend(v.asU64(), srcBits)), dstBits), dstBits);
            }
            else if (*opOpt == VmCanonicalOp::FpExt)
            {
                v = VmValue::fromF64(static_cast<double>(v.asF32()));
            }
            else if (*opOpt == VmCanonicalOp::FpTrunc)
            {
                v = VmValue::fromF32(static_cast<float>(v.asF64()));
            }
            else if (*opOpt == VmCanonicalOp::SiToFp)
            {
                const int64_t sv = signExtend(v.asU64(), srcBits);
                v = (dstBits == 32) ? VmValue::fromF32(static_cast<float>(sv)) : VmValue::fromF64(static_cast<double>(sv));
            }
            else if (*opOpt == VmCanonicalOp::FpToSi)
            {
                const double dv = (srcBits == 32) ? static_cast<double>(v.asF32()) : v.asF64();
                v = VmValue::fromU64(maskForBits(static_cast<uint64_t>(static_cast<int64_t>(dv)), dstBits), dstBits);
            }
            else if (*opOpt == VmCanonicalOp::Bitcast)
            {
                v.bitWidth = dstBits;
                v.isFloat = (dstFloat != 0);
            }
            stack.back() = v;
            break;
        }

        case VmCanonicalOp::Fadd:
        case VmCanonicalOp::Fsub:
        case VmCanonicalOp::Fmul:
        case VmCanonicalOp::Fdiv:
        case VmCanonicalOp::Fcmp:
        {
            uint16_t bits = 64;
            if (!readU16(code, pc, bits) || stack.size() < 2)
            {
                errorOut = "Invalid FP instruction";
                return false;
            }
            const VmValue rhs = stack.back(); stack.pop_back();
            const VmValue lhs = stack.back(); stack.pop_back();
            if (bits == 32)
            {
                const float a = lhs.asF32(), b = rhs.asF32();
                if (*opOpt == VmCanonicalOp::Fcmp)
                {
                    stack.push_back(VmValue::fromU64(a == b ? 1ULL : 0ULL, 1));
                }
                else
                {
                    float r = 0.0f;
                    if (*opOpt == VmCanonicalOp::Fadd) r = a + b;
                    else if (*opOpt == VmCanonicalOp::Fsub) r = a - b;
                    else if (*opOpt == VmCanonicalOp::Fmul) r = a * b;
                    else if (*opOpt == VmCanonicalOp::Fdiv) r = a / b;
                    stack.push_back(VmValue::fromF32(r));
                }
            }
            else
            {
                const double a = lhs.asF64(), b = rhs.asF64();
                if (*opOpt == VmCanonicalOp::Fcmp)
                {
                    stack.push_back(VmValue::fromU64(a == b ? 1ULL : 0ULL, 1));
                }
                else
                {
                    double r = 0.0;
                    if (*opOpt == VmCanonicalOp::Fadd) r = a + b;
                    else if (*opOpt == VmCanonicalOp::Fsub) r = a - b;
                    else if (*opOpt == VmCanonicalOp::Fmul) r = a * b;
                    else if (*opOpt == VmCanonicalOp::Fdiv) r = a / b;
                    stack.push_back(VmValue::fromF64(r));
                }
            }
            break;
        }

        case VmCanonicalOp::Vadd:
        case VmCanonicalOp::Vsub:
        case VmCanonicalOp::Vmul:
        case VmCanonicalOp::Vdiv:
        case VmCanonicalOp::Vand:
        case VmCanonicalOp::Vor:
        case VmCanonicalOp::Vxor:
        case VmCanonicalOp::Vandn:
        case VmCanonicalOp::Vmin:
        case VmCanonicalOp::Vmax:
        {
            if (stack.size() < 2) { errorOut = "Stack underflow on SIMD binary op"; return false; }
            const VmValue rhs = stack.back(); stack.pop_back();
            VmValue lhs = stack.back(); stack.pop_back();
            for (size_t i = 0; i < 4; ++i)
            {
                const uint64_t a = lhs.lanes[i], b = rhs.lanes[i];
                if (*opOpt == VmCanonicalOp::Vadd) lhs.lanes[i] = a + b;
                else if (*opOpt == VmCanonicalOp::Vsub) lhs.lanes[i] = a - b;
                else if (*opOpt == VmCanonicalOp::Vmul) lhs.lanes[i] = a * b;
                else if (*opOpt == VmCanonicalOp::Vdiv) lhs.lanes[i] = (b != 0) ? (a / b) : 0;
                else if (*opOpt == VmCanonicalOp::Vand) lhs.lanes[i] = a & b;
                else if (*opOpt == VmCanonicalOp::Vor) lhs.lanes[i] = a | b;
                else if (*opOpt == VmCanonicalOp::Vxor) lhs.lanes[i] = a ^ b;
                else if (*opOpt == VmCanonicalOp::Vandn) lhs.lanes[i] = (~a) & b;
                else if (*opOpt == VmCanonicalOp::Vmin) lhs.lanes[i] = std::min(a, b);
                else if (*opOpt == VmCanonicalOp::Vmax) lhs.lanes[i] = std::max(a, b);
            }
            stack.push_back(lhs);
            break;
        }

        case VmCanonicalOp::Vextract:
        {
            if (stack.size() < 2) { errorOut = "Stack underflow on Vextract"; return false; }
            const uint64_t idx = stack.back().asU64() & 3ULL;
            stack.pop_back();
            const VmValue vec = stack.back();
            stack.pop_back();
            stack.push_back(VmValue::fromU64(vec.lanes[idx]));
            break;
        }

        case VmCanonicalOp::Vinsert:
        {
            if (stack.size() < 3) { errorOut = "Stack underflow on Vinsert"; return false; }
            const uint64_t idx = stack.back().asU64() & 3ULL;
            stack.pop_back();
            const uint64_t val = stack.back().asU64();
            stack.pop_back();
            VmValue vec = stack.back();
            stack.pop_back();
            vec.lanes[idx] = val;
            stack.push_back(vec);
            break;
        }

        case VmCanonicalOp::Ret:
            if (stack.empty())
            {
                errorOut = "Stack underflow on Ret";
                return false;
            }
            resultOut = stack.back();
            return true;

        default:
        {
            if (stack.size() < 2)
            {
                errorOut = "Stack underflow on binary op";
                return false;
            }
            const uint64_t rhs = stack.back().asU64();
            stack.pop_back();
            const uint64_t lhs = stack.back().asU64();
            stack.pop_back();

            uint64_t res = 0;
            switch (*opOpt)
            {
            case VmCanonicalOp::Add: res = lhs + rhs; break;
            case VmCanonicalOp::Sub: res = lhs - rhs; break;
            case VmCanonicalOp::Mul:
            case VmCanonicalOp::Imul: res = lhs * rhs; break;
            case VmCanonicalOp::Div: res = (rhs != 0) ? (lhs / rhs) : 0; break;
            case VmCanonicalOp::Idiv: res = (rhs != 0) ? static_cast<uint64_t>(static_cast<int64_t>(lhs) / static_cast<int64_t>(rhs)) : 0; break;
            case VmCanonicalOp::Rem: res = (rhs != 0) ? (lhs % rhs) : 0; break;
            case VmCanonicalOp::Irem: res = (rhs != 0) ? static_cast<uint64_t>(static_cast<int64_t>(lhs) % static_cast<int64_t>(rhs)) : 0; break;
            case VmCanonicalOp::And: res = lhs & rhs; break;
            case VmCanonicalOp::Or: res = lhs | rhs; break;
            case VmCanonicalOp::Xor: res = lhs ^ rhs; break;
            case VmCanonicalOp::Shl: res = lhs << (rhs & 63U); break;
            case VmCanonicalOp::Shr: res = lhs >> (rhs & 63U); break;
            case VmCanonicalOp::Sar: res = static_cast<uint64_t>(static_cast<int64_t>(lhs) >> (rhs & 63U)); break;
            case VmCanonicalOp::CmpEq: res = (lhs == rhs) ? 1ULL : 0ULL; break;
            case VmCanonicalOp::CmpNe: res = (lhs != rhs) ? 1ULL : 0ULL; break;
            case VmCanonicalOp::CmpSlt: res = (static_cast<int64_t>(lhs) < static_cast<int64_t>(rhs)) ? 1ULL : 0ULL; break;
            case VmCanonicalOp::CmpSle: res = (static_cast<int64_t>(lhs) <= static_cast<int64_t>(rhs)) ? 1ULL : 0ULL; break;
            case VmCanonicalOp::CmpSgt: res = (static_cast<int64_t>(lhs) > static_cast<int64_t>(rhs)) ? 1ULL : 0ULL; break;
            case VmCanonicalOp::CmpSge: res = (static_cast<int64_t>(lhs) >= static_cast<int64_t>(rhs)) ? 1ULL : 0ULL; break;
            case VmCanonicalOp::CmpUlt: res = (lhs < rhs) ? 1ULL : 0ULL; break;
            case VmCanonicalOp::CmpUle: res = (lhs <= rhs) ? 1ULL : 0ULL; break;
            case VmCanonicalOp::CmpUgt: res = (lhs > rhs) ? 1ULL : 0ULL; break;
            case VmCanonicalOp::CmpUge: res = (lhs >= rhs) ? 1ULL : 0ULL; break;
            default:
                errorOut = "Unsupported VM opcode in interpreter";
                return false;
            }
            stack.push_back(VmValue::fromU64(res));
            break;
        }
        }
    }

    errorOut = "VM bytecode terminated without Ret";
    return false;
}

} // namespace EzProtector
