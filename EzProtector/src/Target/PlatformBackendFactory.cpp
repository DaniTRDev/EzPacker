#include "Target/PlatformBackendFactory.h"
#include "Target/LinuxPlatformBackend.h"
#include "Target/WindowsPlatformBackend.h"

namespace EzProtector
{

std::unique_ptr<IPlatformBackend> PlatformBackendFactory::create(const TargetPlatformSpec &spec)
{
    switch (spec.os)
    {
    case TargetOs::Windows:
        return std::make_unique<WindowsPlatformBackend>();
    case TargetOs::Linux:
        return std::make_unique<LinuxPlatformBackend>();
    case TargetOs::Unknown:
        return nullptr;
    }
    return nullptr;
}

} // namespace EzProtector
