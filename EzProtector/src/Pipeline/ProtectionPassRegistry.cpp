#include "Pipeline/ProtectionPassRegistry.h"
#include "Integrity/IntegrityEngine.h"
#include "Integrity/SectionEncryptionPass.h"
#include "Mir/ConstantEncryptionPass.h"
#include "Mir/MbaSubstitutionPass.h"
#include "Mir/ObfuscationPlannerPass.h"
#include "Virtualizer/VirtualizationPlannerPass.h"
#include <algorithm>

namespace EzProtector
{

void ProtectionPassRegistry::registerPass(std::string id, PassFactory factory)
{
    if (m_factories.find(id) == m_factories.end())
    {
        m_order.push_back(id);
    }
    m_factories[std::move(id)] = std::move(factory);
}

void ProtectionPassRegistry::registerBuiltinPasses()
{
    registerPass("mir.obfuscation.planner", []() { return std::make_unique<ObfuscationPlannerPass>(); });
    registerPass("mir.mba", []() { return std::make_unique<MbaSubstitutionPass>(); });
    registerPass("mir.const_encrypt", []() { return std::make_unique<ConstantEncryptionPass>(); });
    registerPass("virtualizer.planner", []() { return std::make_unique<VirtualizationPlannerPass>(); });
    registerPass("integrity.manifest", []() { return std::make_unique<IntegrityManifestPass>(); });
    registerPass("section.encrypt", []() { return std::make_unique<SectionEncryptionPass>(); });
}

std::unique_ptr<IProtectionPass> ProtectionPassRegistry::createPass(std::string_view id) const
{
    auto it = m_factories.find(std::string(id));
    if (it == m_factories.end())
    {
        return nullptr;
    }
    return it->second();
}

std::vector<std::unique_ptr<IProtectionPass>> ProtectionPassRegistry::createAllPasses() const
{
    std::vector<std::unique_ptr<IProtectionPass>> passes;
    passes.reserve(m_order.size());
    for (const auto &id : m_order)
    {
        if (auto pass = createPass(id))
        {
            passes.push_back(std::move(pass));
        }
    }
    return passes;
}

} // namespace EzProtector
