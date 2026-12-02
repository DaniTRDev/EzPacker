#include "Target/WindowsPlatformBackend.h"
#include <sstream>

namespace EzProtector
{

PlatformCapabilities WindowsPlatformBackend::getCapabilities() const noexcept
{
    PlatformCapabilities caps;
    caps.pageSize = 4096;
    caps.supportsMemoryProtectionToggle = true;
    caps.supportsInitConstructors = true;
    caps.supportsAntiDebugProbes = true;
    caps.supportsImportHashing = true;
    caps.supportsSectionEncryption = true;
    caps.codeSectionName = ".text";
    caps.rodataSectionName = ".rdata";
    caps.initHookSectionName = ".CRT$XCU";
    caps.protectedVaultSectionName = ".ezprot";
    caps.memoryProtectApiName = "VirtualProtect";
    return caps;
}

std::vector<AntiDebugCheckDesc> WindowsPlatformBackend::getAvailableAntiDebugChecks() const
{
    return {
        { "win.peb.being_debugged",
          "PEB BeingDebugged Flag",
          "Reads gs:[0x60]+0x02 (x64 PEB.BeingDebugged) without API calls",
          false,
          4 },
        { "win.peb.nt_global_flag",
          "PEB NtGlobalFlag",
          "Checks PEB+0xBC for FLG_HEAP_* debugger creation flags",
          false,
          6 },
        { "win.nt.debug_port",
          "NtQueryInformationProcess(ProcessDebugPort)",
          "Direct syscall/ntdll query for kernel-maintained DebugPort",
          true,
          8 },
        { "win.hw_breakpoints",
          "Hardware Breakpoint Context Scan",
          "Inspects DR0-DR3 debug registers via GetThreadContext/NtGetContextThread",
          true,
          7 },
        { "win.timing.rdtsc",
          "RDTSC/QPC Execution Window",
          "Detects single-stepping via monotonic cycle delta thresholds",
          false,
          6 },
    };
}

std::string WindowsPlatformBackend::describeStrategy() const
{
    const auto caps = getCapabilities();
    std::ostringstream oss;
    oss << "Backend: " << getName() << " (format=COFF/PE, pageSize=" << caps.pageSize
        << ", memProtect=" << caps.memoryProtectApiName << ", initHook=" << caps.initHookSectionName
        << ", vault=" << caps.protectedVaultSectionName << ")";
    return oss.str();
}

} // namespace EzProtector
