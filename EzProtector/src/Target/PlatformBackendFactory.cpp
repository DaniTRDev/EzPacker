#include "Target/PlatformBackendFactory.h"
#include "Target/LinuxPlatformBackend.h"
#include "Target/WindowsPlatformBackend.h"
#include <unordered_map>

namespace EzProtector
{

namespace
{

std::unordered_map<std::string, PlatformBackendFactory::BackendFactory> &getRegistry()
{
    static std::unordered_map<std::string, PlatformBackendFactory::BackendFactory> registry;
    return registry;
}

} // namespace

void PlatformBackendFactory::registerBackend(std::string_view osName, BackendFactory factory)
{
    getRegistry()[std::string(osName)] = std::move(factory);
}

std::unique_ptr<IPlatformBackend> PlatformBackendFactory::create(const TargetPlatformSpec &spec)
{
    const char *osKey = nullptr;
    switch (spec.os)
    {
    case TargetOs::Windows:
        osKey = "windows";
        break;
    case TargetOs::Linux:
        osKey = "linux";
        break;
    case TargetOs::Unknown:
        return nullptr;
    }

    auto &reg = getRegistry();
    if (auto it = reg.find(osKey); it != reg.end() && it->second)
    {
        return it->second();
    }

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

std::unique_ptr<IPlatformBackend> PlatformBackendFactory::create(const EzCore::TargetTriple &triple)
{
    auto &reg = getRegistry();
    if (auto it = reg.find(triple.getSys()); it != reg.end() && it->second)
    {
        return it->second();
    }
    if (triple.isWindows())
    {
        return std::make_unique<WindowsPlatformBackend>();
    }
    if (triple.isLinux() || triple.isElf())
    {
        return std::make_unique<LinuxPlatformBackend>();
    }
    return nullptr;
}

} // namespace EzProtector
