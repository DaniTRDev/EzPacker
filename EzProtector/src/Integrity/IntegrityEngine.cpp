#include "Integrity/IntegrityEngine.h"
#include "CodeSection.h"
#include <sstream>

namespace EzProtector
{

uint32_t IntegrityEngine::computeCrc32c(std::span<const uint8_t> data) noexcept
{
    uint32_t crc = 0xFFFFFFFFU;
    for (uint8_t byte : data)
    {
        crc ^= static_cast<uint32_t>(byte);
        for (int bit = 0; bit < 8; ++bit)
        {
            const uint32_t mask = static_cast<uint32_t>(-static_cast<int32_t>(crc & 1U));
            crc = (crc >> 1) ^ (0x82F63B78U & mask);
        }
    }
    return ~crc;
}

uint64_t IntegrityEngine::computeFnv1a64(std::span<const uint8_t> data) noexcept
{
    uint64_t hash = 14695981039346656037ULL;
    for (uint8_t byte : data)
    {
        hash ^= static_cast<uint64_t>(byte);
        hash *= 10995111628211ULL;
    }
    return hash;
}

uint64_t IntegrityEngine::computeDigest(ChecksumAlgorithm algo, std::span<const uint8_t> data) noexcept
{
    switch (algo)
    {
    case ChecksumAlgorithm::Crc32c:
        return static_cast<uint64_t>(computeCrc32c(data));
    case ChecksumAlgorithm::Fnv1a64:
        return computeFnv1a64(data);
    }
    return 0;
}

ProtectionPassResult IntegrityManifestPass::runOnSections(std::span<CodeSection *> sections, ProtectionContext &ctx)
{
    ProtectionPassResult result;
    result.executed = true;
    result.succeeded = true;

    const auto &cfg = ctx.getPolicy().integrity;
    const auto *backend = ctx.getPlatformBackend();
    const std::string_view codeSecName = backend ? backend->getCapabilities().codeSectionName : ".text";
    const std::string_view rodataSecName = backend ? backend->getCapabilities().rodataSectionName : ".rodata";

    size_t hashedCount = 0;
    for (CodeSection *sec : sections)
    {
        if (!sec)
        {
            continue;
        }
        const std::string_view name = sec->getName();
        const bool isCode = (name == codeSecName || name == ".text");
        const bool isRodata = (name == rodataSecName || name == ".rodata" || name == ".rdata");

        if ((isCode && cfg.protectTextSection) || (isRodata && cfg.protectRodataSection))
        {
            const auto data = sec->getData();
            const uint64_t digest = IntegrityEngine::computeDigest(cfg.algorithm, data);
            ctx.getIntegrityManifest().push_back({ std::string(name),
                                                   0,
                                                   static_cast<uint64_t>(data.size()),
                                                   cfg.algorithm,
                                                   digest,
                                                   cfg.tamperAction });
            ++hashedCount;
        }
    }

    std::ostringstream oss;
    oss << "hashed " << hashedCount << " section(s)";
    result.summary = oss.str();
    return result;
}

} // namespace EzProtector
