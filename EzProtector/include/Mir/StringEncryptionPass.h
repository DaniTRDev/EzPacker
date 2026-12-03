#ifndef EZPROTECTOR_MIR_STRING_ENCRYPTION_PASS_H
#define EZPROTECTOR_MIR_STRING_ENCRYPTION_PASS_H

#include "EzProtectorCommon.h"
#include "Pipeline/IProtectionPass.h"

namespace EzProtector
{

/**
 * Post-SSA MIR pass that independently encrypts constant string literals using
 * distinct per-string seeds and polymorphic stream ciphers (REQ-OBF-06),
 * recording EncryptedStringRecord metadata for ephemeral stack decryption & zero-wipe.
 */
class EZPROTECTOR_API StringEncryptionPass final : public IProtectionPass
{
  public:
    std::string_view getId() const noexcept override { return "mir.string_encrypt"; }
    std::string_view getName() const noexcept override { return "Per-String Polymorphic Encryption"; }
    ProtectionPhase getPhase() const noexcept override { return ProtectionPhase::PostSsaMir; }
    std::vector<std::string_view> getDependencies() const override { return { "mir.obfuscation.planner" }; }
    bool isEnabled(const ProtectionPolicy &policy) const noexcept override
    {
        return policy.obfuscation.enableStringEncryption;
    }

    ProtectionPassResult runOnMir(MirBuilderContext &mir, ProtectionContext &ctx) override;
};

} // namespace EzProtector

#endif // EZPROTECTOR_MIR_STRING_ENCRYPTION_PASS_H
