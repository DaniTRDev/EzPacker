#ifndef EZPROTECTOR_INTEGRITY_SECTION_ENCRYPTION_PASS_H
#define EZPROTECTOR_INTEGRITY_SECTION_ENCRYPTION_PASS_H

#include "EzProtectorCommon.h"
#include "Pipeline/IProtectionPass.h"

namespace EzProtector
{

/**
 * Post-emission pass that encrypts finalized code and read-only data sections
 * in-place using a deterministic stream cipher, classifying sections strictly
 * via SectionType and SectionFlags.
 */
class EZPROTECTOR_API SectionEncryptionPass final : public IProtectionPass
{
  public:
    std::string_view getId() const noexcept override { return "section.encrypt"; }
    std::string_view getName() const noexcept override { return "Section Stream Encryption"; }
    ProtectionPhase getPhase() const noexcept override { return ProtectionPhase::PostEmitSection; }
    std::vector<std::string_view> getDependencies() const override { return { "integrity.manifest" }; }
    bool isEnabled(const ProtectionPolicy &policy) const noexcept override
    {
        return policy.integrity.enabled && policy.integrity.enableSectionEncryption;
    }

    /**
     * Symmetric XOR keystream transform used for both encryption and runtime decryption.
     */
    static void applyKeystream(std::span<uint8_t> data, uint64_t keySeed) noexcept;

    ProtectionPassResult runOnSections(std::span<CodeSection *> sections, ProtectionContext &ctx) override;
};

} // namespace EzProtector

#endif // EZPROTECTOR_INTEGRITY_SECTION_ENCRYPTION_PASS_H
