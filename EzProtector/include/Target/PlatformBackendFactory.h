#ifndef EZPROTECTOR_TARGET_PLATFORM_BACKEND_FACTORY_H
#define EZPROTECTOR_TARGET_PLATFORM_BACKEND_FACTORY_H

#include "Target/IPlatformBackend.h"

namespace EzProtector
{

/**
 * Factory creating the appropriate IPlatformBackend for a TargetPlatformSpec.
 */
class EZPROTECTOR_API PlatformBackendFactory
{
  public:
    /**
     * Instantiates a platform backend for the given target specification.
     * Returns nullptr if the target OS is unsupported.
     */
    static std::unique_ptr<IPlatformBackend> create(const TargetPlatformSpec &spec);
};

} // namespace EzProtector

#endif // EZPROTECTOR_TARGET_PLATFORM_BACKEND_FACTORY_H
