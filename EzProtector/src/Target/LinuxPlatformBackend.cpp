#include "Target/LinuxPlatformBackend.h"
#include "Core/ProtectionPolicy.h"
#include <sstream>

namespace EzProtector
{

PlatformCapabilities LinuxPlatformBackend::getCapabilities() const noexcept
{
    PlatformCapabilities caps;
    caps.pageSize = 4096;
    caps.supportsMemoryProtectionToggle = true;
    caps.supportsInitConstructors = true;
    caps.supportsAntiDebugProbes = true;
    caps.supportsImportHashing = true;
    caps.supportsSectionEncryption = true;
    caps.codeSectionName = ".text";
    caps.rodataSectionName = ".rodata";
    caps.initHookSectionName = ".init_array";
    caps.protectedVaultSectionName = ".ezprot";
    caps.memoryProtectApiName = "mprotect";
    return caps;
}

std::vector<AntiDebugCheckDesc> LinuxPlatformBackend::getAvailableAntiDebugChecks() const
{
    return {
        { "linux.proc.tracer_pid",
          "/proc/self/status TracerPid",
          "Parses TracerPid from /proc/self/status via direct openat/read syscalls",
          true,
          6 },
        { "linux.syscall.ptrace_traceme",
          "ptrace(PTRACE_TRACEME)",
          "Invokes raw SYS_ptrace(PTRACE_TRACEME) to detect attached ptrace tracers",
          true,
          5 },
        { "linux.env.ld_preload",
          "LD_PRELOAD / Auxiliary Vector Audit",
          "Inspects environment and auxv for injected preloaded shared objects",
          false,
          7 },
        { "linux.auxv.at_secure",
          "AT_SECURE & /proc/self/maps Integrity",
          "Verifies memory map permissions and unexpected anonymous RWX mappings",
          true,
          8 },
        { "linux.timing.monotonic",
          "CLOCK_MONOTONIC / RDTSC Window",
          "Detects ptrace single-stepping via monotonic clock delta thresholds",
          false,
          6 },
    };
}

std::string LinuxPlatformBackend::describeStrategy() const
{
    const auto caps = getCapabilities();
    std::ostringstream oss;
    oss << "Backend: " << getName() << " (format=ELF64, pageSize=" << caps.pageSize
        << ", memProtect=" << caps.memoryProtectApiName << ", initHook=" << caps.initHookSectionName
        << ", vault=" << caps.protectedVaultSectionName << ")";
    return oss.str();
}

MemoryHardeningPlan LinuxPlatformBackend::getMemoryHardeningPlan(const ProtectionPolicy &policy) const noexcept
{
    MemoryHardeningPlan plan{};
    plan.useVehOrSignalPageCrypto =
        !policy.memory.strictAcg && policy.memory.profile == MemoryProtectionProfile::OptInVehPageCrypto;
    plan.useImageSelfRemap = false;
    plan.useZeroResidentTraps = policy.memory.enableZeroResidentTraps;
    plan.useDeadFunctionTraps = policy.memory.enableDeadFunctionTraps;
    plan.stripHeadersAndSymbols = policy.memory.enableAntiDumpHygiene || policy.antiDebug.enableAntiDump;
    plan.cetShadowStackCompatible = policy.obfuscation.enforceCetCompatibility;
    plan.acgWxCompliant = policy.memory.strictAcg && !plan.useVehOrSignalPageCrypto;
    plan.trapSectionName = ".eztrap";
    return plan;
}

ImportHardeningPlan LinuxPlatformBackend::getImportHardeningPlan(const ProtectionPolicy &policy) const noexcept
{
    ImportHardeningPlan plan{};
    plan.eliminateIatOrPlt = policy.imports.enableIatElimination || policy.antiDebug.enableImportHiding;
    plan.useInVmApiDispatch = policy.imports.enableInVmApiDispatch;
    plan.scanApiPrologues = policy.imports.enablePrologueScan;
    plan.crossCheckNtdllText = false;
    plan.enableSyscallProvenance = false;
    plan.useIndirectSyscalls = policy.imports.enableIndirectSyscalls;
    plan.preferStaticMuslLink = plan.eliminateIatOrPlt;
    return plan;
}

std::vector<std::string> LinuxPlatformBackend::getLinkerHardeningFlags(const ProtectionPolicy &policy) const
{
    std::vector<std::string> flags{ "-Wl,-z,relro,-z,now", "-Wl,-z,noexecstack" };
    if (policy.imports.enableIatElimination || policy.antiDebug.enableImportHiding)
    {
        flags.emplace_back("-static");
    }
    if (policy.memory.enableAntiDumpHygiene || policy.antiDebug.enableAntiDump)
    {
        flags.emplace_back("-s");
    }
    return flags;
}

} // namespace EzProtector
