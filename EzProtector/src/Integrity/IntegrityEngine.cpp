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
        hash *= 0x100000001b3ULL;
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

bool IntegrityEngine::isCodeSection(const CodeSection &sec) noexcept
{
    return sec.getType() == SectionType::Text || sec.getFlags().m_executable;
}

bool IntegrityEngine::isReadOnlyDataSection(const CodeSection &sec) noexcept
{
    if (sec.getFlags().m_writable || sec.getFlags().m_executable)
    {
        return false;
    }
    switch (sec.getType())
    {
    case SectionType::ReadOnly:
    case SectionType::ReadOnlyWithRel:
    case SectionType::CString:
    case SectionType::Const4:
    case SectionType::Const8:
    case SectionType::Const16AndBigger:
        return true;
    default:
        return false;
    }
}

bool IntegrityEngine::verifyManifest(std::span<CodeSection *> sections,
                                     const std::vector<IntegrityRegionRecord> &manifest,
                                     std::string &mismatchOut)
{
    mismatchOut.clear();
    for (const auto &rec : manifest)
    {
        const CodeSection *matched = nullptr;
        for (const CodeSection *sec : sections)
        {
            if (sec && sec->getType() == rec.sectionType && sec->getName() == rec.sectionName)
            {
                matched = sec;
                break;
            }
        }
        if (!matched)
        {
            mismatchOut = "Missing section '" + rec.sectionName + "' in manifest verification";
            return false;
        }
        const auto data = matched->getData();
        const uint64_t actualDigest = computeDigest(rec.algorithm, data);
        if (actualDigest != rec.expectedDigest || data.size() != rec.size)
        {
            mismatchOut = "Integrity mismatch in section '" + rec.sectionName + "'";
            return false;
        }
    }
    return true;
}

ProtectionPassResult IntegrityManifestPass::runOnSections(std::span<CodeSection *> sections, ProtectionContext &ctx)
{
    ProtectionPassResult result;
    result.executed = true;
    result.succeeded = true;

    const auto &cfg = ctx.getPolicy().integrity;

    size_t hashedCount = 0;
    for (CodeSection *sec : sections)
    {
        if (!sec)
        {
            continue;
        }
        const bool isCode = IntegrityEngine::isCodeSection(*sec);
        const bool isRodata = IntegrityEngine::isReadOnlyDataSection(*sec);

        if ((isCode && cfg.protectTextSection) || (isRodata && cfg.protectRodataSection))
        {
            const auto data = sec->getData();
            const uint64_t digest = IntegrityEngine::computeDigest(cfg.algorithm, data);
            ctx.getIntegrityManifest().push_back({ std::string(sec->getName()),
                                                   sec->getType(),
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
