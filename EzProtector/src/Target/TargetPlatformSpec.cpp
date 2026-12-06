#include "Target/TargetPlatformSpec.h"
#include "TargetTriple.h"

namespace EzProtector
{

TargetPlatformSpec TargetPlatformSpec::fromTriple(std::string_view triple)
{
    if (triple.empty())
    {
        return detectHost();
    }

    const EzCore::TargetTriple parsed = EzCore::TargetTriple::parse(triple);
    TargetPlatformSpec spec;
    spec.rawTriple = std::string(triple);

    if (parsed.isX86_64())
    {
        spec.arch = TargetArch::X86_64;
    }
    else if (parsed.isRiscV64())
    {
        spec.arch = TargetArch::RiscV64;
    }
    else if (parsed.isAArch64())
    {
        spec.arch = TargetArch::Arm64;
    }

    if (parsed.isWindows())
    {
        spec.os = TargetOs::Windows;
        spec.format = BinaryFormat::CoffPe;
    }
    else if (parsed.isLinux() || parsed.isElf())
    {
        spec.os = TargetOs::Linux;
        spec.format = BinaryFormat::Elf64;
    }

    return spec;
}

TargetPlatformSpec TargetPlatformSpec::detectHost()
{
    const EzCore::TargetTriple host = EzCore::TargetTriple::getHostTriple();
    TargetPlatformSpec spec;

    if (host.isX86_64())
    {
        spec.arch = TargetArch::X86_64;
    }
    else if (host.isRiscV64())
    {
        spec.arch = TargetArch::RiscV64;
    }
    else if (host.isAArch64())
    {
        spec.arch = TargetArch::Arm64;
    }

    if (host.isWindows())
    {
        spec.os = TargetOs::Windows;
        spec.format = BinaryFormat::CoffPe;
    }
    else if (host.isLinux())
    {
        spec.os = TargetOs::Linux;
        spec.format = BinaryFormat::Elf64;
    }

    spec.rawTriple = host.toString();
    return spec;
}

bool TargetPlatformSpec::isSupported() const noexcept
{
    return (arch == TargetArch::X86_64 || arch == TargetArch::RiscV64) &&
           (os == TargetOs::Windows || os == TargetOs::Linux) &&
           (format == BinaryFormat::CoffPe || format == BinaryFormat::Elf64);
}

std::string TargetPlatformSpec::toTripleString() const
{
    std::string archStr = "unknown";
    switch (arch)
    {
    case TargetArch::X86_64:
        archStr = "x86_64";
        break;
    case TargetArch::RiscV64:
        archStr = "riscv64";
        break;
    case TargetArch::Arm64:
        archStr = "aarch64";
        break;
    case TargetArch::Unknown:
        break;
    }

    switch (os)
    {
    case TargetOs::Windows:
        return archStr + "-pc-windows-msvc";
    case TargetOs::Linux:
        return archStr + "-unknown-linux-gnu";
    case TargetOs::Unknown:
        return archStr + "-unknown-unknown";
    }
    return archStr + "-unknown-unknown";
}

} // namespace EzProtector
