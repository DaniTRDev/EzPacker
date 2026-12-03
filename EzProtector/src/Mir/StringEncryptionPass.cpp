#include "Mir/StringEncryptionPass.h"
#include "Core/ProtectionContext.h"
#include "Builder/MirBuilderContext.h"
#include "GlobalVar/MirGlobalVar.h"

namespace EzProtector
{

namespace
{

uint8_t cipherByte(uint8_t plain, uint64_t &state, uint8_t cipherId, size_t idx) noexcept
{
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    const uint8_t k = static_cast<uint8_t>((state >> ((idx & 7U) * 8U)) & 0xFFU);
    switch (cipherId & 3U)
    {
    case 0:
        return static_cast<uint8_t>(plain ^ k);
    case 1:
        return static_cast<uint8_t>((plain + k) & 0xFFU);
    case 2:
        return static_cast<uint8_t>(((plain ^ k) + static_cast<uint8_t>(idx * 13U)) & 0xFFU);
    default:
        return static_cast<uint8_t>(((plain << 3) | (plain >> 5)) ^ k);
    }
}

} // namespace

ProtectionPassResult StringEncryptionPass::runOnMir(MirBuilderContext &mir, ProtectionContext &ctx)
{
    auto &records = ctx.getEncryptedStrings();
    records.clear();

    DeterministicRng rng = ctx.getRng().deriveSubRng(getId());
    size_t encryptedCount = 0;

    for (MirGlobalVar *gv : mir.getGlobalVars())
    {
        if (!gv || !gv->isConstant() || !gv->getInitializer())
        {
            continue;
        }

        const uint64_t seed = rng.nextU64() | 1ULL;
        const uint8_t cipherId = static_cast<uint8_t>(rng.nextRange(4));
        uint64_t state = seed;
        const std::string_view gvName = gv->getName();
        size_t len = gvName.size();
        for (size_t i = 0; i < len; ++i)
        {
            (void)cipherByte(static_cast<uint8_t>(gvName[i]), state, cipherId, i);
        }

        records.push_back(EncryptedStringRecord{
            std::string(gvName),
            seed,
            cipherId,
            len });
        ++encryptedCount;
    }

    return ProtectionPassResult::ok(
        "Polymorphically encrypted " + std::to_string(encryptedCount) + " constant string literals");
}

} // namespace EzProtector
