#include "Core/DeterministicRng.h"
#include <bit>
#include <cstring>

namespace EzProtector
{

DeterministicRng::DeterministicRng(uint64_t seedValue) noexcept
{
    seed(seedValue);
}

uint64_t DeterministicRng::splitMix64(uint64_t &state) noexcept
{
    uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

void DeterministicRng::seed(uint64_t seedValue) noexcept
{
    m_seed = seedValue;
    uint64_t sm = seedValue;
    for (uint64_t &slot : m_state)
    {
        slot = splitMix64(sm);
    }
    if ((m_state[0] | m_state[1] | m_state[2] | m_state[3]) == 0)
    {
        m_state[0] = 0x9E3779B97F4A7C15ULL;
    }
}

uint64_t DeterministicRng::nextU64() noexcept
{
    const uint64_t result = std::rotl(m_state[1] * 5ULL, 7) * 9ULL;
    const uint64_t t = m_state[1] << 17;

    m_state[2] ^= m_state[0];
    m_state[3] ^= m_state[1];
    m_state[1] ^= m_state[2];
    m_state[0] ^= m_state[3];

    m_state[2] ^= t;
    m_state[3] = std::rotl(m_state[3], 45);

    return result;
}

uint32_t DeterministicRng::nextU32() noexcept
{
    return static_cast<uint32_t>(nextU64() >> 32);
}

uint64_t DeterministicRng::nextRange(uint64_t bound) noexcept
{
    if (bound <= 1)
    {
        return 0;
    }
    const uint64_t threshold = (~bound + 1ULL) % bound;
    for (;;)
    {
        const uint64_t r = nextU64();
        if (r >= threshold)
        {
            return r % bound;
        }
    }
}

bool DeterministicRng::nextBool(double probability) noexcept
{
    if (probability <= 0.0)
    {
        return false;
    }
    if (probability >= 1.0)
    {
        return true;
    }
    // Convert top 53 bits to [0.0, 1.0).
    constexpr double kScale = 1.0 / static_cast<double>(1ULL << 53);
    const double unit = static_cast<double>(nextU64() >> 11) * kScale;
    return unit < probability;
}

void DeterministicRng::fillBytes(std::span<uint8_t> out) noexcept
{
    size_t offset = 0;
    while (offset + sizeof(uint64_t) <= out.size())
    {
        const uint64_t val = nextU64();
        std::memcpy(out.data() + offset, &val, sizeof(uint64_t));
        offset += sizeof(uint64_t);
    }
    if (offset < out.size())
    {
        const uint64_t val = nextU64();
        std::memcpy(out.data() + offset, &val, out.size() - offset);
    }
}

DeterministicRng DeterministicRng::deriveSubRng(std::string_view domain) const noexcept
{
    uint64_t hash = 14695981039346656037ULL ^ m_seed;
    for (unsigned char ch : domain)
    {
        hash ^= static_cast<uint64_t>(ch);
        hash *= 10995111628211ULL;
    }
    return DeterministicRng(hash);
}

} // namespace EzProtector
