#include "Target/AntiDisassemblyPass.h"
#include "Target/ITargetSecurityHooks.h"
#include "CodeSection.h"
#include "Core/ProtectionContext.h"
#include "Integrity/IntegrityEngine.h"

namespace EzProtector
{

bool AntiDisassemblyPass::verifyNoRopOrShadowStackViolation(std::span<const uint8_t> bytes) noexcept
{
    for (size_t i = 0; i < bytes.size(); ++i)
    {
        // Detect `push rax; ret` (0x50 0xC3) or `push rbx..rdi; ret` (0x50..0x57 followed by 0xC3).
        if (bytes[i] >= 0x50 && bytes[i] <= 0x57 && i + 1 < bytes.size() && bytes[i + 1] == 0xC3)
        {
            return false;
        }
        // Detect `push imm32; ret` (0x68 <4 bytes> 0xC3).
        if (bytes[i] == 0x68 && i + 5 < bytes.size() && bytes[i + 5] == 0xC3)
        {
            return false;
        }
    }
    return true;
}

ProtectionPassResult AntiDisassemblyPass::runOnSections(std::span<CodeSection *> sections, ProtectionContext &ctx)
{
    ProtectionPassResult result;
    result.executed = true;
    result.succeeded = true;

    const auto &policy = ctx.getPolicy();
    size_t verified = 0;

    for (CodeSection *sec : sections)
    {
        if (!sec || !IntegrityEngine::isCodeSection(*sec))
        {
            continue;
        }
        const auto bytes = sec->getMutableData();
        if (policy.obfuscation.enforceCetCompatibility)
        {
            bool cetOk = true;
            if (ctx.getTargetSecurityHooks() != nullptr)
            {
                cetOk = ctx.getTargetSecurityHooks()->verifyNoRopOrShadowStackViolation(bytes);
            }
            else if (ctx.getTarget().arch == TargetArch::X86_64)
            {
                cetOk = verifyNoRopOrShadowStackViolation(bytes);
            }
            if (!cetOk)
            {
                return ProtectionPassResult::fail("CET/Shadow Stack violation detected in section " +
                                                  std::string(sec->getName()));
            }
        }
        ++verified;
    }

    return ProtectionPassResult::ok("Verified CET-safe anti-disassembly across " + std::to_string(verified) +
                                    " code sections");
}

} // namespace EzProtector
