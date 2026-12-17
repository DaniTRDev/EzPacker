#include "Pipeline/ProtectionPhase.h"

namespace EzProtector
{

std::string_view toString(ProtectionPhase phase) noexcept
{
    switch (phase)
    {
    case ProtectionPhase::PreSsaMir:
        return "PreSsaMir";
    case ProtectionPhase::PostSsaMir:
        return "PostSsaMir";
    case ProtectionPhase::PreLoweringMir:
        return "PreLoweringMir";
    case ProtectionPhase::PostEmitSection:
        return "PostEmitSection";
    case ProtectionPhase::PostLinkBinary:
        return "PostLinkBinary";
    }
    return "Unknown";
}

} // namespace EzProtector
