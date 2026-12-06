#ifndef EZPROTECTOR_TARGET_ITARGET_SECURITY_HOOKS_H
#define EZPROTECTOR_TARGET_ITARGET_SECURITY_HOOKS_H

#include "EzProtectorCommon.h"
#include <cstdint>
#include <span>
#include <vector>

namespace EzProtector
{

/**
 * ISA-specific binary security verification and trap-padding hooks supplied by the host/target
 * so EzProtector passes never hardcode target instruction encodings.
 */
class EZPROTECTOR_API ITargetSecurityHooks
{
  public:
    virtual ~ITargetSecurityHooks() = default;

    virtual bool verifyNoRopOrShadowStackViolation(std::span<const uint8_t> bytes) const noexcept
    {
        (void)bytes;
        return true;
    }

    virtual std::vector<uint8_t> getTrapOpcodeBytes() const { return {}; }
};

} // namespace EzProtector

#endif // EZPROTECTOR_TARGET_ITARGET_SECURITY_HOOKS_H
