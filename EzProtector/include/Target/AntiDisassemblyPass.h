#ifndef EZPROTECTOR_TARGET_ANTI_DISASSEMBLY_PASS_H
#define EZPROTECTOR_TARGET_ANTI_DISASSEMBLY_PASS_H

#include "EzProtectorCommon.h"
#include "Pipeline/IProtectionPass.h"

namespace EzProtector
{

/**
 * Post-emit section pass implementing CET-safe anti-disassembly (REQ-OBF-05):
 * inserts opaque jump-over-junk-byte sequences in non-hot padding/stub regions
 * and enforces zero ROP / return-address manipulation (Intel CET / AMD Shadow Stack).
 */
class EZPROTECTOR_API AntiDisassemblyPass final : public IProtectionPass
{
  public:
    std::string_view getId() const noexcept override { return "section.anti_disasm"; }
    std::string_view getName() const noexcept override { return "CET-Safe Anti-Disassembly"; }
    ProtectionPhase getPhase() const noexcept override { return ProtectionPhase::PostEmitSection; }
    bool isEnabled(const ProtectionPolicy &policy) const noexcept override
    {
        return policy.obfuscation.enableAntiDisassembly;
    }

    /**
     * Verifies that a byte buffer contains no ROP-chain / return-address manipulation
     * idioms (e.g. `push imm32; ret` = 0x68 .. 0xC3, `push rax; ret` = 0x50 0xC3).
     */
    static bool verifyNoRopOrShadowStackViolation(std::span<const uint8_t> bytes) noexcept;

    ProtectionPassResult runOnSections(std::span<CodeSection *> sections, ProtectionContext &ctx) override;
};

} // namespace EzProtector

#endif // EZPROTECTOR_TARGET_ANTI_DISASSEMBLY_PASS_H
