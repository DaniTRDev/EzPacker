#ifndef EZPROTECTOR_TARGET_PLATFORM_BACKEND_FACTORY_H
#define EZPROTECTOR_TARGET_PLATFORM_BACKEND_FACTORY_H

#include "Target/IPlatformBackend.h"
#include "TargetTriple.h"
#include <functional>
#include <string_view>

namespace EzProtector
{

/**
 * Factory creating the appropriate IPlatformBackend for a TargetPlatformSpec.
 */
class EZPROTECTOR_API PlatformBackendFactory
{
  public:
    using BackendFactory = std::function<std::unique_ptr<IPlatformBackend>()>;

    /**
     * Registers a custom platform backend factory for the given OS name (e.g. "windows", "linux").
     */
    static void registerBackend(std::string_view osName, BackendFactory factory);

    /**
     * Instantiates a platform backend for the given target specification.
     * Returns nullptr if the target OS is unsupported.
     */
    static std::unique_ptr<IPlatformBackend> create(const TargetPlatformSpec &spec);

    /**
     * Instantiates a platform backend for the given canonical TargetTriple.
     */
    static std::unique_ptr<IPlatformBackend> create(const EzCore::TargetTriple &triple);
};

} // namespace EzProtector

#endif // EZPROTECTOR_TARGET_PLATFORM_BACKEND_FACTORY_H
