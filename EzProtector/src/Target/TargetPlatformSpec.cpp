#include "Target/TargetPlatformSpec.h"
#include <algorithm>
#include <cctype>

namespace EzProtector
{

namespace
{

std::string toLowerCopy(std::string_view sv)
{
    std::string out(sv);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

} // namespace

TargetPlatformSpec TargetPlatformSpec::fromTriple(std::string_view triple)
{
    if (triple.empty())
    {
        return detectHost();
    }

    TargetPlatformSpec spec;
    spec.rawTriple = std::string(triple);
    const std::string lower = toLowerCopy(triple);

    if (lower.find("x86_64") != std::string::npos || lower.find("amd64") != std::string::npos ||
        lower.find("x64") != std::string::npos)
    {
        spec.arch = TargetArch::X86_64;
    }
    else if (lower.find("riscv64") != std::string::npos || lower.find("rv64") != std::string::npos)
    {
        spec.arch = TargetArch::RiscV64;
    }
    else if (lower.find("aarch64") != std::string::npos || lower.find("arm64") != std::string::npos)
    {
        spec.arch = TargetArch::Arm64;
    }

    if (lower.find("windows") != std::string::npos || lower.find("win32") != std::string::npos ||
        lower.find("msvc") != std::string::npos || lower.find("mingw") != std::string::npos ||
        lower.find("coff") != std::string::npos)
    {
        spec.os = TargetOs::Windows;
        spec.format = BinaryFormat::CoffPe;
        if (spec.arch == TargetArch::Unknown)
        {
            spec.arch = TargetArch::X86_64;
        }
    }
    else if (lower.find("linux") != std::string::npos || lower.find("gnu") != std::string::npos ||
             lower.find("musl") != std::string::npos || lower.find("elf") != std::string::npos)
    {
        spec.os = TargetOs::Linux;
        spec.format = BinaryFormat::Elf64;
        if (spec.arch == TargetArch::Unknown)
        {
            spec.arch = TargetArch::X86_64;
        }
    }

    return spec;
}

TargetPlatformSpec TargetPlatformSpec::detectHost()
{
    TargetPlatformSpec spec;

#if defined(__x86_64__) || defined(_M_X64)
    spec.arch = TargetArch::X86_64;
#elif defined(__riscv) && (__riscv_xlen == 64)
    spec.arch = TargetArch::RiscV64;
#elif defined(__aarch64__) || defined(_M_ARM64)
    spec.arch = TargetArch::Arm64;
#else
    spec.arch = TargetArch::Unknown;
#endif

#if defined(_WIN32)
    spec.os = TargetOs::Windows;
    spec.format = BinaryFormat::CoffPe;
#elif defined(__linux__)
    spec.os = TargetOs::Linux;
    spec.format = BinaryFormat::Elf64;
#else
    spec.os = TargetOs::Unknown;
    spec.format = BinaryFormat::Unknown;
#endif

    spec.rawTriple = spec.toTripleString();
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
