#include "Pipeline/ProtectionPassRegistry.h"
#include "Integrity/IntegrityEngine.h"
#include "Integrity/SectionEncryptionPass.h"
#include "Mir/BiOpaquePredicatePass.h"
#include "Mir/ConstantEncryptionPass.h"
#include "Mir/ControlFlowFlatteningPass.h"
#include "Mir/HotLoopExclusionPass.h"
#include "Mir/InstructionMutationPass.h"
#include "Mir/MbaSubstitutionPass.h"
#include "Mir/ObfuscationPlannerPass.h"
#include "Mir/StringEncryptionPass.h"
#include "Mir/SvpAntiDsePass.h"
#include "Target/AntiDisassemblyPass.h"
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
    registerPass("mir.hot_loop_analyzer", []() { return std::make_unique<HotLoopExclusionPass>(); });
    registerPass("mir.obfuscation.planner", []() { return std::make_unique<ObfuscationPlannerPass>(); });
    registerPass("mir.string_encrypt", []() { return std::make_unique<StringEncryptionPass>(); });
    registerPass("mir.const_encrypt", []() { return std::make_unique<ConstantEncryptionPass>(); });
    registerPass("mir.mba", []() { return std::make_unique<MbaSubstitutionPass>(); });
    registerPass("mir.opaque", []() { return std::make_unique<BiOpaquePredicatePass>(); });
    registerPass("mir.svp", []() { return std::make_unique<SvpAntiDsePass>(); });
    registerPass("mir.cff", []() { return std::make_unique<ControlFlowFlatteningPass>(); });
    registerPass("mir.inst_mutate", []() { return std::make_unique<InstructionMutationPass>(); });
    registerPass("virtualizer.planner", []() { return std::make_unique<VirtualizationPlannerPass>(); });
    registerPass("section.anti_disasm", []() { return std::make_unique<AntiDisassemblyPass>(); });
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
