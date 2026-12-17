#ifndef EZPROTECTOR_TARGET_WINDOWS_PLATFORM_BACKEND_H
#define EZPROTECTOR_TARGET_WINDOWS_PLATFORM_BACKEND_H

#include "Target/IPlatformBackend.h"

namespace EzProtector
{

/**
 * Windows PE/COFF protection backend (VirtualProtect, .CRT$XCU constructors, PEB/NT probes).
 * Compiles on both Windows and Linux hosts for cross-target protection planning.
 */
class EZPROTECTOR_API WindowsPlatformBackend final : public IPlatformBackend
{
  public:
    std::string_view getName() const noexcept override { return "Windows-PE/COFF"; }
    TargetOs getOs() const noexcept override { return TargetOs::Windows; }
    BinaryFormat getBinaryFormat() const noexcept override { return BinaryFormat::CoffPe; }
    PlatformCapabilities getCapabilities() const noexcept override;
    std::vector<AntiDebugCheckDesc> getAvailableAntiDebugChecks() const override;
    std::string describeStrategy() const override;
    MemoryHardeningPlan getMemoryHardeningPlan(const ProtectionPolicy &policy) const noexcept override;
    ImportHardeningPlan getImportHardeningPlan(const ProtectionPolicy &policy) const noexcept override;
    std::vector<std::string> getLinkerHardeningFlags(const ProtectionPolicy &policy) const override;
};

} // namespace EzProtector

#endif // EZPROTECTOR_TARGET_WINDOWS_PLATFORM_BACKEND_H
