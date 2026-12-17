#ifndef EZPROTECTOR_CORE_DETERMINISTIC_RNG_H
#define EZPROTECTOR_CORE_DETERMINISTIC_RNG_H

#include "EzProtectorCommon.h"
#include <array>

namespace EzProtector
{

/**
 * Deterministic 256-bit pseudo-random number generator (Xoshiro256** seeded via SplitMix64).
 * Supports domain-separated child RNG derivation so per-function and per-pass transforms
 * remain reproducible regardless of parallel scheduling order.
 */
class EZPROTECTOR_API DeterministicRng
{
  public:
    /**
     * Constructs a generator seeded with the given 64-bit value.
     */
    explicit DeterministicRng(uint64_t seed = 0xE2707EC7ULL) noexcept;

    /**
     * Re-seeds the generator state via SplitMix64 expansion.
     */
    void seed(uint64_t seedValue) noexcept;

    /**
     * Returns the initial 64-bit seed used to initialize this instance.
     */
    uint64_t getSeed() const noexcept { return m_seed; }

    /**
     * Generates a uniformly distributed 64-bit unsigned integer.
     */
    uint64_t nextU64() noexcept;

    /**
     * Generates a uniformly distributed 32-bit unsigned integer.
     */
    uint32_t nextU32() noexcept;

    /**
     * Generates an unbiased 64-bit integer in [0, bound). Returns 0 if bound <= 1.
     */
    uint64_t nextRange(uint64_t bound) noexcept;

    /**
     * Returns true with the given probability in [0.0, 1.0].
     */
    bool nextBool(double probability) noexcept;

    /**
     * Fills the target byte span with deterministic pseudo-random bytes.
     */
    void fillBytes(std::span<uint8_t> out) noexcept;

    /**
     * Generates a 64-bit seed from OS CSPRNG entropy (BCryptGenRandom on Windows,
     * /dev/urandom / getrandom on Linux), falling back to std::random_device.
     */
    static uint64_t generateOsEntropySeed() noexcept;

    /**
     * Derives an independent, deterministic child RNG for a named domain (e.g. function name or pass ID)
     * using FNV-1a 64-bit mixing with the current seed.
     */
    DeterministicRng deriveSubRng(std::string_view domain) const noexcept;

  private:
    static uint64_t splitMix64(uint64_t &state) noexcept;

    uint64_t m_seed{ 0 };
    std::array<uint64_t, 4> m_state{};
};

} // namespace EzProtector

#endif // EZPROTECTOR_CORE_DETERMINISTIC_RNG_H
