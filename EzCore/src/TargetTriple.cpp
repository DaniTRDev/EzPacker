#include "TargetTriple.h"
#include <algorithm>
#include <cctype>
#include <format>
#include <vector>

namespace EzCore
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

std::string_view detectHostArch() noexcept
{
#if defined(__x86_64__) || defined(_M_X64)
    return "x86_64";
#elif defined(__riscv) && (__riscv_xlen == 64)
    return "riscv64";
#elif defined(__aarch64__) || defined(_M_ARM64)
    return "aarch64";
#else
    return "unknown";
#endif
}

} // namespace

TargetTriple::TargetTriple(std::string_view arch, std::string_view vendor, std::string_view sys, std::string_view abi) :
    m_arch(toLowerCopy(arch)), m_vendor(toLowerCopy(vendor)), m_sys(toLowerCopy(sys)), m_abi(toLowerCopy(abi))
{
}

TargetTriple TargetTriple::parse(std::string_view tripleStr)
{
    if (tripleStr.empty())
    {
        return getHostTriple();
    }

    std::vector<std::string> parts;
    std::string current;
    for (char c : tripleStr)
    {
        if (c == '-')
        {
            if (!current.empty())
            {
                parts.push_back(toLowerCopy(current));
                current.clear();
            }
        }
        else
        {
            current += c;
        }
    }
    if (!current.empty())
    {
        parts.push_back(toLowerCopy(current));
    }

    // Single alias overrides
    if (parts.size() == 1)
    {
        if (parts[0] == "x86_64" || parts[0] == "amd64" || parts[0] == "x64")
        {
            return getHostTriple();
        }
        if (parts[0] == "riscv64" || parts[0] == "riscv" || parts[0] == "rv64")
        {
            return TargetTriple(parts[0], "unknown", "linux", "gnu");
        }
        if (parts[0] == "windows" || parts[0] == "win32")
        {
            return TargetTriple(detectHostArch(), "pc", "windows", "msvc");
        }
        if (parts[0] == "linux")
        {
            return TargetTriple(detectHostArch(), "unknown", "linux", "gnu");
        }
        return TargetTriple(parts[0], "unknown", "none", "elf");
    }

    // Two components are interpreted as <arch>-<os/format> shorthand.
    if (parts.size() == 2)
    {
        const std::string &p0 = parts[0];
        const std::string &p1 = parts[1];

        if (p1 == "elf")
            return TargetTriple(p0, "unknown", "none", "elf");
        if (p1 == "coff")
            return TargetTriple(p0, "pc", "windows", "coff");
        if (p1 == "linux")
            return TargetTriple(p0, "unknown", "linux", "gnu");
        if (p1 == "windows" || p1 == "win32")
            return TargetTriple(p0, "pc", "windows", "msvc");

        return TargetTriple(p0, "unknown", p1, "none");
    }

    // Three components collapse to <arch>-<vendor>-<os/format>; otherwise vendor-abi are assumed.
    if (parts.size() == 3)
    {
        const std::string &p0 = parts[0];
        const std::string &p1 = parts[1];
        const std::string &p2 = parts[2];

        if (p1 == "linux" || p1 == "windows" || p1 == "none")
        {
            return TargetTriple(p0, "unknown", p1, p2);
        }
        if (p2 == "elf")
        {
            return TargetTriple(p0, p1, "none", "elf");
        }
        return TargetTriple(p0, p1, p2, "none");
    }

    return TargetTriple(parts[0], parts[1], parts[2], parts[3]);
}

TargetTriple TargetTriple::getHostTriple()
{
    const std::string_view arch = detectHostArch();
#if defined(_WIN32) || defined(_WIN64)
    return TargetTriple(arch, "pc", "windows", "msvc");
#elif defined(__APPLE__)
    return TargetTriple(arch, "apple", "darwin", "macho");
#else
    return TargetTriple(arch, "unknown", "linux", "gnu");
#endif
}

std::string TargetTriple::toString() const { return std::format("{}-{}-{}-{}", m_arch, m_vendor, m_sys, m_abi); }

bool TargetTriple::isX86_64() const noexcept { return m_arch == "x86_64" || m_arch == "amd64" || m_arch == "x64"; }

bool TargetTriple::isRiscV() const noexcept
{
    return m_arch == "riscv" || m_arch == "riscv64" || m_arch == "riscv32" || m_arch == "rv64gc" || m_arch == "rv64";
}

bool TargetTriple::isRiscV64() const noexcept
{
    return m_arch == "riscv64" || m_arch == "rv64gc" || m_arch == "rv64" || (m_arch == "riscv");
}

bool TargetTriple::isAArch64() const noexcept { return m_arch == "aarch64" || m_arch == "arm64"; }

bool TargetTriple::isWindows() const noexcept
{
    return m_sys == "windows" || m_sys == "win32" || m_abi == "msvc" || m_abi == "coff" || m_abi == "mingw";
}

bool TargetTriple::isLinux() const noexcept { return m_sys == "linux"; }

bool TargetTriple::isElf() const noexcept
{
    // Fall back to ELF for any target that is neither Windows nor explicitly Mach-O.
    return m_abi == "elf" || m_abi == "gnu" || m_sys == "linux" || (!isWindows() && m_abi != "macho");
}

bool TargetTriple::isCoff() const noexcept { return isWindows(); }

bool TargetTriple::operator==(const TargetTriple &other) const noexcept
{
    return m_arch == other.m_arch && m_vendor == other.m_vendor && m_sys == other.m_sys && m_abi == other.m_abi;
}

bool TargetTriple::operator!=(const TargetTriple &other) const noexcept { return !(*this == other); }

} // namespace EzCore
