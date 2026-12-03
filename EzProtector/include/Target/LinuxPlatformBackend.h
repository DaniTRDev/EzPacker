#ifndef EZPROTECTOR_TARGET_LINUX_PLATFORM_BACKEND_H
#define EZPROTECTOR_TARGET_LINUX_PLATFORM_BACKEND_H

#include "Target/IPlatformBackend.h"

namespace EzProtector
{

/**
 * Linux ELF64 protection backend (mprotect, .init_array constructors, procfs/ptrace probes).
 * Compiles on both Linux and Windows hosts for cross-target protection planning.
 */
class EZPROTECTOR_API LinuxPlatformBackend final : public IPlatformBackend
{
  public:
    std::string_view getName() const noexcept override { return "Linux-ELF64"; }
    TargetOs getOs() const noexcept override { return TargetOs::Linux; }
    BinaryFormat getBinaryFormat() const noexcept override { return BinaryFormat::Elf64; }
    PlatformCapabilities getCapabilities() const noexcept override;
    std::vector<AntiDebugCheckDesc> getAvailableAntiDebugChecks() const override;
    std::string describeStrategy() const override;
    MemoryHardeningPlan getMemoryHardeningPlan(const ProtectionPolicy &policy) const noexcept override;
    ImportHardeningPlan getImportHardeningPlan(const ProtectionPolicy &policy) const noexcept override;
    std::vector<std::string> getLinkerHardeningFlags(const ProtectionPolicy &policy) const override;
};

} // namespace EzProtector

#endif // EZPROTECTOR_TARGET_LINUX_PLATFORM_BACKEND_H
