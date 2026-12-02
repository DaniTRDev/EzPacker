#include "Virtualizer/VmBytecodeEngine.h"
#include "Block/MirBlock.h"
#include "Core/DeterministicRng.h"
#include "Function/MirFunction.h"
#include "Instruction/MirInstruction.h"
#include "Instruction/MirInstructionSet.h"
#include "Integrity/IntegrityEngine.h"
#include "Operand/MirOperands.h"
#include <cstring>

namespace EzProtector
{

namespace
{

void appendU16(std::vector<uint8_t> &buf, uint16_t val)
{
    buf.push_back(static_cast<uint8_t>(val & 0xFFU));
    buf.push_back(static_cast<uint8_t>((val >> 8) & 0xFFU));
}

void appendU64(std::vector<uint8_t> &buf, uint64_t val)
{
    for (int i = 0; i < 8; ++i)
    {
        buf.push_back(static_cast<uint8_t>((val >> (i * 8)) & 0xFFU));
    }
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

} // namespace

std::optional<VmBytecodeModule> VmBytecodeCompiler::compile(const MirFunction &fn,
                                                              const VmOpcodeTable &table,
                                                              std::string &errorOut)
{
    errorOut.clear();
    if (fn.isDeclaration() || fn.getBlocks().size() != 1)
    {
        errorOut = "VmBytecodeCompiler currently supports single-block MIR functions";
        return std::nullopt;
    }

    VmBytecodeModule mod;
    mod.functionName = std::string(fn.getName());
    mod.rollingKeySeed = table.getRollingKeySeed();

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

    std::vector<uint8_t> raw;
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
            raw.push_back(table.encode(VmCanonicalOp::PushImm));
            appendU64(raw, imm->getValue().getU64());
            return true;
        }
        return false;
    };

    const MirBlock *entry = fn.getBlocks().front();
    for (auto it = entry->getInstructions().begin(); it != entry->getInstructions().end(); ++it)
    {
        const MirInstruction *inst = *it;
        if (!inst)
        {
            continue;
        }
        const auto op = inst->getOpCode();

        if (op == MirInstructionOpCode::RET)
        {
            if (inst->getOperandCount() >= 1)
            {
                if (!emitValue(inst->getConstOperand(0)))
                {
                    errorOut = "Unsupported RET operand in VmBytecodeCompiler";
                    return std::nullopt;
                }
            }
            else
            {
                raw.push_back(table.encode(VmCanonicalOp::PushImm));
                appendU64(raw, 0);
            }
            raw.push_back(table.encode(VmCanonicalOp::Ret));
            break;
        }

        if (op == MirInstructionOpCode::MOV && inst->getOperandCount() == 2)
        {
            const auto *dst = inst->getConstOperand(0)->get<MirRegister>();
            if (!dst || !emitValue(inst->getConstOperand(1)))
            {
                errorOut = "Unsupported MOV operands in VmBytecodeCompiler";
                return std::nullopt;
            }
            raw.push_back(table.encode(VmCanonicalOp::StoreLocal));
            appendU16(raw, getOrAssignSlot(dst));
            continue;
        }

        if (op == MirInstructionOpCode::NOT && inst->getOperandCount() == 2)
        {
            const auto *dst = inst->getConstOperand(0)->get<MirRegister>();
            if (!dst || !emitValue(inst->getConstOperand(1)))
            {
                errorOut = "Unsupported NOT operands in VmBytecodeCompiler";
                return std::nullopt;
            }
            raw.push_back(table.encode(VmCanonicalOp::Not));
            raw.push_back(table.encode(VmCanonicalOp::StoreLocal));
            appendU16(raw, getOrAssignSlot(dst));
            continue;
        }

        if (inst->getOperandCount() == 3)
        {
            std::optional<VmCanonicalOp> vmOp;
            switch (op)
            {
            case MirInstructionOpCode::ADD:
                vmOp = VmCanonicalOp::Add;
                break;
            case MirInstructionOpCode::SUB:
                vmOp = VmCanonicalOp::Sub;
                break;
            case MirInstructionOpCode::XOR:
                vmOp = VmCanonicalOp::Xor;
                break;
            case MirInstructionOpCode::AND:
                vmOp = VmCanonicalOp::And;
                break;
            case MirInstructionOpCode::OR:
                vmOp = VmCanonicalOp::Or;
                break;
            case MirInstructionOpCode::SHL:
                vmOp = VmCanonicalOp::Shl;
                break;
            default:
                break;
            }
            if (vmOp)
            {
                const auto *dst = inst->getConstOperand(0)->get<MirRegister>();
                if (!dst || !emitValue(inst->getConstOperand(1)) || !emitValue(inst->getConstOperand(2)))
                {
                    errorOut = "Unsupported binary operands in VmBytecodeCompiler";
                    return std::nullopt;
                }
                raw.push_back(table.encode(*vmOp));
                raw.push_back(table.encode(VmCanonicalOp::StoreLocal));
                appendU16(raw, getOrAssignSlot(dst));
                continue;
            }
        }

        errorOut = std::string("Unsupported MIR opcode in VmBytecodeCompiler: ") + inst->getOpCodeName();
        return std::nullopt;
    }

    mod.localSlotCount = static_cast<uint32_t>(regToSlot.size());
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
    errorOut.clear();
    resultOut = 0;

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

    std::vector<uint64_t> locals(mod.localSlotCount, 0);
    for (uint32_t i = 0; i < mod.paramCount; ++i)
    {
        locals[i] = args[i];
    }

    std::vector<uint64_t> stack;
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

        case VmCanonicalOp::PushImm:
        {
            uint64_t imm = 0;
            if (!readU64(code, pc, imm))
            {
                errorOut = "Truncated PushImm";
                return false;
            }
            stack.push_back(imm);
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

        case VmCanonicalOp::Not:
        {
            if (stack.empty())
            {
                errorOut = "Stack underflow on Not";
                return false;
            }
            stack.back() = ~stack.back();
            break;
        }

        case VmCanonicalOp::Add:
        case VmCanonicalOp::Sub:
        case VmCanonicalOp::Xor:
        case VmCanonicalOp::And:
        case VmCanonicalOp::Or:
        case VmCanonicalOp::Shl:
        {
            if (stack.size() < 2)
            {
                errorOut = "Stack underflow on binary op";
                return false;
            }
            const uint64_t rhs = stack.back();
            stack.pop_back();
            const uint64_t lhs = stack.back();
            stack.pop_back();

            uint64_t res = 0;
            if (*opOpt == VmCanonicalOp::Add)
                res = lhs + rhs;
            else if (*opOpt == VmCanonicalOp::Sub)
                res = lhs - rhs;
            else if (*opOpt == VmCanonicalOp::Xor)
                res = lhs ^ rhs;
            else if (*opOpt == VmCanonicalOp::And)
                res = lhs & rhs;
            else if (*opOpt == VmCanonicalOp::Or)
                res = lhs | rhs;
            else if (*opOpt == VmCanonicalOp::Shl)
                res = lhs << (rhs & 63U);
            stack.push_back(res);
            break;
        }

        case VmCanonicalOp::Ret:
        {
            if (stack.empty())
            {
                errorOut = "Stack underflow on Ret";
                return false;
            }
            resultOut = stack.back();
            return true;
        }

        default:
            errorOut = "Unsupported VM opcode in interpreter";
            return false;
        }
    }

    errorOut = "VM bytecode terminated without Ret";
    return false;
}

} // namespace EzProtector
