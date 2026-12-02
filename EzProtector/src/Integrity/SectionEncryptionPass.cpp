#include "Integrity/SectionEncryptionPass.h"
#include "CodeSection.h"
#include "Core/DeterministicRng.h"
#include "Integrity/IntegrityEngine.h"
#include <sstream>

namespace EzProtector
{

void SectionEncryptionPass::applyKeystream(std::span<uint8_t> data, uint64_t keySeed) noexcept
{
    DeterministicRng rng(keySeed);
    for (uint8_t &b : data)
    {
        b ^= static_cast<uint8_t>(rng.nextU64() & 0xFFU);
    }
}

ProtectionPassResult SectionEncryptionPass::runOnSections(std::span<CodeSection *> sections, ProtectionContext &ctx)
{
    ProtectionPassResult result;
    result.executed = true;
    result.succeeded = true;

    const auto &cfg = ctx.getPolicy().integrity;
    DeterministicRng passRng = ctx.getRng().deriveSubRng(getId());

    size_t encryptedCount = 0;
    for (CodeSection *sec : sections)
    {
        if (!sec)
        {
            continue;
        }
        const bool isCode = IntegrityEngine::isCodeSection(*sec);
        const bool isRodata = IntegrityEngine::isReadOnlyDataSection(*sec);
        if (!((isCode && cfg.protectTextSection) || (isRodata && cfg.protectRodataSection)))
        {
            continue;
        }

        auto mutableData = sec->getMutableData();
        if (mutableData.empty())
        {
            continue;
        }

        const uint64_t keySeed = passRng.nextU64();
        const uint64_t plaintextDigest = IntegrityEngine::computeDigest(cfg.algorithm, mutableData);
        applyKeystream(mutableData, keySeed);
        const uint64_t ciphertextDigest = IntegrityEngine::computeDigest(cfg.algorithm, mutableData);

        ctx.getEncryptedSections().push_back({ std::string(sec->getName()),
                                               sec->getType(),
                                               keySeed,
                                               static_cast<uint64_t>(mutableData.size()),
                                               plaintextDigest,
                                               ciphertextDigest });
        ++encryptedCount;
    }

    result.modified = (encryptedCount > 0);
    std::ostringstream oss;
    oss << "encrypted " << encryptedCount << " section(s)";
    result.summary = oss.str();
    return result;
}

} // namespace EzProtector
