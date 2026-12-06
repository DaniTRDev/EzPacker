#ifndef EZPROTECTOR_TARGET_IPLATFORM_BACKEND_H
#define EZPROTECTOR_TARGET_IPLATFORM_BACKEND_H

#include "EzProtectorCommon.h"
#include "Target/TargetPlatformSpec.h"
#include "TargetTriple.h"

namespace EzProtector
{

struct ProtectionPolicy;

/**
 * OS-specific memory hardening plan derived from ProtectionPolicy (REQ-MEM-01..05).
 */
struct MemoryHardeningPlan
{
    bool useVehOrSignalPageCrypto{ false };
    bool useImageSelfRemap{ false };
    bool useZeroResidentTraps{ false };
    bool useDeadFunctionTraps{ false };
    bool stripHeadersAndSymbols{ false };
    bool cetShadowStackCompatible{ true };
    bool acgWxCompliant{ true };
    std::string_view trapSectionName;
};

/**
 * OS-specific import protection and syscall provenance plan (REQ-IMP-01..03).
 */
struct ImportHardeningPlan
{
    bool eliminateIatOrPlt{ false };
    bool useInVmApiDispatch{ false };
    bool scanApiPrologues{ false };
    bool crossCheckNtdllText{ false };
    bool enableSyscallProvenance{ false };
    bool useIndirectSyscalls{ false };
    bool preferStaticMuslLink{ false };
};

/**
 * Describes OS/loader capabilities and binary section conventions for a target platform.
 */
struct PlatformCapabilities
{
    uint32_t pageSize{ 4096 };
    bool supportsMemoryProtectionToggle{ false };
    bool supportsInitConstructors{ false };
    bool supportsAntiDebugProbes{ false };
    bool supportsImportHashing{ false };
    bool supportsSectionEncryption{ false };
    std::string_view codeSectionName;
    std::string_view rodataSectionName;
    std::string_view initHookSectionName;
    std::string_view protectedVaultSectionName;
    std::string_view memoryProtectApiName;
};

/**
 * Metadata describing an OS-specific anti-debug or anti-tamper probe.
 */
struct AntiDebugCheckDesc
{
    std::string_view id;
    std::string_view name;
    std::string_view mechanism;
    bool requiresKernelCall{ false };
    uint8_t stealthScore{ 5 }; ///< 1 (trivial) .. 10 (high stealth).
};

/**
 * Abstract target-OS backend decoupling protection passes from PE/COFF vs ELF64
 * loader conventions and Windows vs Linux runtime protection primitives.
 */
class EZPROTECTOR_API IPlatformBackend
{
  public:
    virtual ~IPlatformBackend() = default;

    /**
     * Returns the human-readable backend name (e.g. "Windows-PE/COFF", "Linux-ELF64").
     */
    virtual std::string_view getName() const noexcept = 0;

    /**
     * Returns the target operating system handled by this backend.
     */
    virtual TargetOs getOs() const noexcept = 0;

    /**
     * Returns the binary container format handled by this backend.
     */
    virtual BinaryFormat getBinaryFormat() const noexcept = 0;

    /**
     * Returns platform section names, page granularity, and memory protection capabilities.
     */
    virtual PlatformCapabilities getCapabilities() const noexcept = 0;

    /**
     * Lists available OS-specific anti-debug probes for this platform.
     */
    virtual std::vector<AntiDebugCheckDesc> getAvailableAntiDebugChecks() const = 0;

    /**
     * Returns a formatted summary of the platform protection strategy.
     */
    virtual std::string describeStrategy() const = 0;

    /**
     * Derives the OS-specific memory hardening plan for the given policy.
     */
    virtual MemoryHardeningPlan getMemoryHardeningPlan(const ProtectionPolicy &policy) const noexcept = 0;

    /**
     * Derives the OS-specific import protection & syscall provenance plan.
     */
    virtual ImportHardeningPlan getImportHardeningPlan(const ProtectionPolicy &policy) const noexcept = 0;

    /**
     * Returns the runtime source files required for the given target triple.
     */
    virtual std::vector<std::string> getRuntimeSources(const EzCore::TargetTriple &triple) const
    {
        (void)triple;
        return {};
    }

    /**
     * Returns linker hardening flags (e.g., /CETCOMPAT, -static, -Wl,-z,relro,-z,now).
     */
    virtual std::vector<std::string> getLinkerHardeningFlags(const ProtectionPolicy &policy) const = 0;
};

} // namespace EzProtector

#endif // EZPROTECTOR_TARGET_IPLATFORM_BACKEND_H
