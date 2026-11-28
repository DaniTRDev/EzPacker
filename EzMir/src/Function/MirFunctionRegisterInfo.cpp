#include "Function/MirFunctionRegisterInfo.h"
#include "Operand/MirOperands.h"
#include <memory>

/**
 * Creates the register bookkeeping map using the supplied arena for its entries.
 */
MirFunctionRegisterInfo::MirFunctionRegisterInfo(std::pmr::memory_resource *alloc) :
    m_vregs(alloc), m_registers(alloc)
{
}

/**
 * Returns true when the register has exactly one recorded use.
 */
bool MirFunctionRegisterInfo::hasOneUse(MirId regId) const { return getUseCount(regId) == 1; }

/**
 * Returns the instruction that defines the register, or nullptr if unknown/never defined.
 */
class MirInstruction *MirFunctionRegisterInfo::getDef(MirId regId) const
{
    auto it = m_vregs.find(regId);
    if (it == m_vregs.end())
        return nullptr;

    return it->second.m_defInst;
}

/**
 * Returns how many use sites reference the register; 0 for unknown registers.
 */
size_t MirFunctionRegisterInfo::getUseCount(MirId regId) const
{
    auto it = m_vregs.find(regId);
    if (it == m_vregs.end())
        return 0;

    return it->second.m_uses.size();
}

/**
 * Clears the recorded defining instruction for the register if it is tracked.
 */
void MirFunctionRegisterInfo::clearDef(MirId regId, class MirInstruction *inst)
{
    auto it = m_vregs.find(regId);
    if (it == m_vregs.end())
        return;

    if (inst == nullptr || it->second.m_defInst == inst)
    {
        it->second.m_defInst = nullptr;
    }
}

/**
 * Records the instruction that defines the register, lazily creating its bookkeeping entry.
 */
void MirFunctionRegisterInfo::recordDef(MirId regId, class MirInstruction *inst)
{
    auto it = m_vregs.find(regId);
    if (it == m_vregs.end())
    {
        it = m_vregs.emplace(regId, MirVRegData(m_vregs.get_allocator().resource())).first;
    }

    it->second.m_defInst = inst;
}

/**
 * Appends a use site (user instruction and operand index), lazily creating the register entry.
 */
void MirFunctionRegisterInfo::recordUse(MirId regId, class MirInstruction *inst, size_t opIndex)
{
    auto it = m_vregs.find(regId);
    if (it == m_vregs.end())
    {
        it = m_vregs.emplace(regId, MirVRegData(m_vregs.get_allocator().resource())).first;
    }

    it->second.m_uses.push_back({ inst, opIndex });
}

/**
 * Erases every recorded use whose user instruction is the given instruction.
 */
void MirFunctionRegisterInfo::removeUse(MirId regId, const class MirInstruction *inst)
{
    auto it = m_vregs.find(regId);
    if (it == m_vregs.end())
        return;

    auto &uses = it->second.m_uses;
    std::erase_if(uses, [inst](const MirVRegUse &u) { return u.m_userInst == inst; });
}

/**
 * Drops all register def/use information, typically before re-running an analysis.
 */
void MirFunctionRegisterInfo::reset() { m_vregs.clear(); }

/**
 * Returns a pointer to the register's use list, or nullptr when the register is unknown.
 */
const std::pmr::vector<MirVRegUse> *MirFunctionRegisterInfo::getUses(MirId regId) const
{
    auto it = m_vregs.find(regId);
    if (it == m_vregs.end())
        return nullptr;

    return &it->second.m_uses;
}

void MirFunctionRegisterInfo::registerVReg(MirRegister *reg)
{
    if (!reg || !reg->isVirtual())
        return;

    m_registers.emplace(reg->getRegId(), reg);
}

MirRegister *MirFunctionRegisterInfo::getRegister(MirId regId) const
{
    auto it = m_registers.find(regId);
    if (it == m_registers.end())
        return nullptr;

    return it->second;
}

void MirFunctionRegisterInfo::rebindArena(std::pmr::memory_resource *arena)
{
    if (!arena || m_vregs.get_allocator().resource() == arena)
        return;

    std::pmr::unordered_map<MirId, MirVRegData> newVregs(arena);
    newVregs.reserve(m_vregs.size());
    for (const auto &[id, data] : m_vregs)
    {
        MirVRegData copied(arena);
        copied.m_defInst = data.m_defInst;
        copied.m_uses.assign(data.m_uses.begin(), data.m_uses.end());
        newVregs.emplace(id, std::move(copied));
    }
    std::destroy_at(&m_vregs);
    std::construct_at(&m_vregs, std::move(newVregs), arena);

    std::pmr::unordered_map<MirId, MirRegister *> newRegs(arena);
    newRegs.reserve(m_registers.size());
    newRegs.insert(m_registers.begin(), m_registers.end());
    std::destroy_at(&m_registers);
    std::construct_at(&m_registers, std::move(newRegs), arena);
}