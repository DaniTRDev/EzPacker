#include "Virtualizer/VmOpcodeTable.h"
#include <numeric>

namespace EzProtector
{

VmOpcodeTable VmOpcodeTable::generate(DeterministicRng &rng, bool randomize)
{
    VmOpcodeTable table;
    table.m_rollingKeySeed = rng.nextU64();

    std::array<uint8_t, 256> pool{};
    std::iota(pool.begin(), pool.end(), static_cast<uint8_t>(0));

    if (randomize)
    {
        for (size_t i = 255; i > 0; --i)
        {
            const size_t j = static_cast<size_t>(rng.nextRange(i + 1));
            std::swap(pool[i], pool[j]);
        }
    }

    for (size_t i = 0; i < kOpCount; ++i)
    {
        const uint8_t encoded = pool[i];
        table.m_encodeMap[i] = encoded;
        table.m_decodeMap[encoded] = static_cast<VmCanonicalOp>(i);
    }

    return table;
}

uint8_t VmOpcodeTable::encode(VmCanonicalOp op) const noexcept
{
    const size_t idx = static_cast<size_t>(op);
    if (idx >= kOpCount)
    {
        return m_encodeMap[static_cast<size_t>(VmCanonicalOp::Trap)];
    }
    return m_encodeMap[idx];
}

std::optional<VmCanonicalOp> VmOpcodeTable::decode(uint8_t byteOpcode) const noexcept
{
    return m_decodeMap[byteOpcode];
}

void VmOpcodeTable::exportDecodeTable(std::array<uint8_t, 256> &out) const noexcept
{
    for (size_t i = 0; i < 256; ++i)
    {
        out[i] = m_decodeMap[i] ? static_cast<uint8_t>(*m_decodeMap[i]) : 0xFFU;
    }
}

} // namespace EzProtector
