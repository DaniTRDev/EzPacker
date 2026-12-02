#ifndef EZPROTECTOR_PIPELINE_PROTECTION_PASS_REGISTRY_H
#define EZPROTECTOR_PIPELINE_PROTECTION_PASS_REGISTRY_H

#include "EzProtectorCommon.h"
#include "Pipeline/IProtectionPass.h"

namespace EzProtector
{

/**
 * Registry of named IProtectionPass factories for modular pipeline construction.
 */
class EZPROTECTOR_API ProtectionPassRegistry
{
  public:
    using PassFactory = std::function<std::unique_ptr<IProtectionPass>()>;

    /**
     * Registers a pass factory under its pass ID. Overwrites any existing factory with the same ID.
     */
    void registerPass(std::string id, PassFactory factory);

    /**
     * Registers all built-in EzProtector passes.
     */
    void registerBuiltinPasses();

    /**
     * Instantiates a pass by ID, or returns nullptr if not registered.
     */
    std::unique_ptr<IProtectionPass> createPass(std::string_view id) const;

    /**
     * Instantiates all registered passes in registration order.
     */
    std::vector<std::unique_ptr<IProtectionPass>> createAllPasses() const;

    /**
     * Returns all registered pass IDs.
     */
    const std::vector<std::string> &listPassIds() const noexcept { return m_order; }

  private:
    std::vector<std::string> m_order;
    std::unordered_map<std::string, PassFactory> m_factories;
};

} // namespace EzProtector

#endif // EZPROTECTOR_PIPELINE_PROTECTION_PASS_REGISTRY_H
