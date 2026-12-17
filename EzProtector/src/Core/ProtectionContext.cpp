#include "Core/ProtectionContext.h"
#include "Target/PlatformBackendFactory.h"

namespace EzProtector
{

ProtectionContext::ProtectionContext(TargetPlatformSpec target,
                                     ProtectionPolicy policy,
                                     DiagnosticCollector *diagCollector,
                                     std::pmr::memory_resource *arena)
    : m_target(std::move(target)),
      m_policy(std::move(policy)),
      m_rng(m_policy.virtualization.useHardwareCsprngSeed ? DeterministicRng::generateOsEntropySeed() : m_policy.seed),
      m_platformBackend(PlatformBackendFactory::create(m_target)),
      m_diagCollector(diagCollector),
      m_arena(arena ? arena : std::pmr::get_default_resource())
{
}

const FunctionProtectionTag *ProtectionContext::findFunctionTag(std::string_view name) const noexcept
{
    for (const auto &tag : m_functionTags)
    {
        if (tag.functionName == name)
        {
            return &tag;
        }
    }
    return nullptr;
}

} // namespace EzProtector
